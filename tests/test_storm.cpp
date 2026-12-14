// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Storm (hdSt) renders of "memtex:" textures, offscreen through UsdImagingGL.
// Needs a GPU (CTest label "gpu"). The second argument picks Storm's graphics
// API: "opengl" (default, with a hidden OpenGL context) or "vulkan" (HgiVulkan,
// no window); a Vulkan Hgi that cannot be created exits with kSkipExitCode.
//
// - UsdUVTexture: the in-memory texture renders exactly like the same pixels
//   in a PNG file, for sourceColorSpace auto, raw and sRGB;
// - mips: Storm uses the host's mip levels (a minified quad shows the
//   provided level 1+ colour, not an average of level 0), and the levels
//   memtex generates when the host gives only level 0;
// - updates: a new version authored as its versioned URI shows the new
//   pixels; what Storm shows for the unversioned URI after a publish (it
//   caches by asset path) is reported, not checked;
// - MaterialX image nodes authored in USD (image, tiledimage, glTF image;
//   color3/color4/float/vector3; srgb_texture/lin_rec709/raw) render like
//   the file, and a colour space change shows;
// - .mtlx documents referenced from a .usda (through USD's MaterialX file
//   format plugin) render like the file, also with an overridden fileprefix;
// - an update through a MaterialX image node;
// - a UsdLux DomeLight whose lat-long HDR is a memtex: texture (float RGB,
//   constant and two-colour) lights and fills the background like the file;
// - UDIM: a mesh over two tiles published as memtex:/name.1001.png and
//   .1002.png, referenced as memtex:/name.<UDIM>.png, renders like files.

#include "common.h"
#include "shading_cases.h"

#include "memtex/usd/asset.h"

#include <OpenImageIO/imageio.h>

#include <pxr/base/gf/frustum.h>
#include <pxr/base/gf/rect2i.h>
#include <pxr/imaging/cameraUtil/framing.h>
#include <pxr/base/gf/half.h>
#include <pxr/base/tf/diagnosticMgr.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/imaging/garch/glApi.h>
#include <pxr/imaging/glf/simpleLight.h>
#include <pxr/imaging/glf/simpleMaterial.h>
#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hd/driver.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>
#include <pxr/imaging/hdSt/textureUtils.h>
#include <pxr/imaging/hdx/tokens.h>
#include <pxr/imaging/hgi/texture.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/shader.h>
#include <pxr/usdImaging/usdImagingGL/engine.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <pxr/imaging/garch/glDebugWindow.h>
#endif

#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace memtex;

namespace {

constexpr int kSize = 64;
// CTest's SKIP_RETURN_CODE for this test.
constexpr int kSkipExitCode = 5;

// The Hgi shared by all engines in Vulkan mode (empty for OpenGL: each engine
// creates the platform default).
HgiUniquePtr g_hgi;

// ---------------------------------------------------------------- GL context

#ifdef _WIN32
// A hidden window with a default OpenGL context, current on this thread.
class GLContext {
public:
    bool create()
    {
        WNDCLASSA wc{};
        wc.lpfnWndProc = DefWindowProcA;
        wc.hInstance = GetModuleHandleA(nullptr);
        wc.lpszClassName = "memtex_storm_test";
        RegisterClassA(&wc);
        m_window = CreateWindowExA(0, wc.lpszClassName, "memtex", WS_OVERLAPPEDWINDOW, 0, 0, kSize, kSize, nullptr,
                                   nullptr, wc.hInstance, nullptr);
        if (!m_window) return false;
        m_dc = GetDC(m_window);
        PIXELFORMATDESCRIPTOR pfd{};
        pfd.nSize = sizeof(pfd);
        pfd.nVersion = 1;
        pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.iPixelType = PFD_TYPE_RGBA;
        pfd.cColorBits = 32;
        pfd.cDepthBits = 24;
        pfd.cStencilBits = 8;
        const int format = ChoosePixelFormat(m_dc, &pfd);
        if (!format || !SetPixelFormat(m_dc, format, &pfd)) return false;
        m_rc = wglCreateContext(m_dc);
        return m_rc && wglMakeCurrent(m_dc, m_rc);
    }
    ~GLContext()
    {
        wglMakeCurrent(nullptr, nullptr);
        if (m_rc) wglDeleteContext(m_rc);
        if (m_dc) ReleaseDC(m_window, m_dc);
        if (m_window) DestroyWindow(m_window);
    }

private:
    HWND m_window = nullptr;
    HDC m_dc = nullptr;
    HGLRC m_rc = nullptr;
};
#else
class GLContext {
public:
    bool create()
    {
        m_window.Init();
        return true;
    }

private:
    GarchGLDebugWindow m_window{"memtex", kSize, kSize};
};
#endif

// ---------------------------------------------------------------- rendering

// Counts Storm's shader compilation failures: a failed program draws nothing
// or a fallback, which must not pass for a texture result.
class ShaderFailures final : public TfDiagnosticMgr::Delegate {
public:
    ShaderFailures() { TfDiagnosticMgr::GetInstance().AddDelegate(this); }
    ~ShaderFailures() override { TfDiagnosticMgr::GetInstance().RemoveDelegate(this); }
    void IssueError(TfError const &) override {}
    void IssueFatalError(TfCallContext const &, std::string const &) override {}
    void IssueStatus(TfStatus const &) override {}
    void IssueWarning(TfWarning const &w) override
    {
        if (TfStringContains(w.GetCommentary(), "Failed to compile shader")) ++count;
    }
    std::atomic<int> count{0};
};
ShaderFailures *g_shaderFailures = nullptr;

struct Image {
    int width = 0, height = 0;
    std::vector<float> rgba; // bottom row first, as read back from GL

    // Pixel (x, y) counted from the top-left corner.
    const float *at(int x, int y) const { return &rgba[(static_cast<size_t>(height - 1 - y) * width + x) * 4]; }
    bool operator==(Image const &o) const { return width == o.width && height == o.height && rgba == o.rgba; }
};

float MaxDifference(Image const &a, Image const &b)
{
    float d = 0;
    for (size_t i = 0; i < a.rgba.size() && i < b.rgba.size(); ++i) d = std::max(d, std::fabs(a.rgba[i] - b.rgba[i]));
    return d;
}

bool Lit(Image const &img)
{
    for (size_t i = 0; i < img.rgba.size(); i += 4)
        if (img.rgba[i] + img.rgba[i + 1] + img.rgba[i + 2] > 0.05f) return true;
    return false;
}

class Renderer {
public:
    // sceneLights: no simple lights from the host, so the stage's own lights
    // (a DomeLight) are the only ones.
    explicit Renderer(UsdStageRefPtr stage, bool sceneLights = false)
        : m_stage(std::move(stage)), m_engine(Params())
    {
        m_engine.SetRendererPlugin(TfToken("HdStormRendererPlugin"));
        m_engine.SetEnablePresentation(false);
        m_engine.SetRendererAov(HdAovTokens->color);
        m_engine.SetFraming(CameraUtilFraming(GfRect2i(GfVec2i(0), kSize, kSize)));
        m_engine.SetRenderBufferSize(GfVec2i(kSize, kSize));
        GfFrustum frustum;
        frustum.SetProjectionType(GfFrustum::Orthographic);
        frustum.SetWindow(GfRange2d(GfVec2d(-1, -1), GfVec2d(1, 1)));
        frustum.SetNearFar(GfRange1d(1, 10));
        frustum.SetPosition(GfVec3d(0, 0, 5));
        m_engine.SetCameraState(frustum.ComputeViewMatrix(), frustum.ComputeProjectionMatrix());
        // A camera light and the default dome light, as usdview sets them up
        // (Storm's MaterialX shaders expect a dome light). The test surfaces
        // have no diffuse or specular response, so only their emission shows.
        GlfSimpleLight light(GfVec4f(0, 0, 5, 1));
        light.SetTransform(frustum.ComputeViewInverse());
        light.SetAmbient(GfVec4f(0));
        GlfSimpleLight dome;
        dome.SetIsDomeLight(true);
        GlfSimpleMaterial material;
        material.SetAmbient(GfVec4f(0));
        if (!sceneLights) m_engine.SetLightingState({light, dome}, material, GfVec4f(0, 0, 0, 1));
        m_params.clearColor = GfVec4f(0, 0, 0, 1);
        m_params.colorCorrectionMode = HdxColorCorrectionTokens->disabled;
    }

    Image render()
    {
        const int failuresBefore = g_shaderFailures ? g_shaderFailures->count.load() : 0;
        for (int i = 0; i < 20; ++i) {
            m_engine.Render(m_stage->GetPseudoRoot(), m_params);
            if (m_engine.IsConverged()) break;
        }
        Image img;
        if (g_shaderFailures && g_shaderFailures->count.load() != failuresBefore) {
            std::fprintf(stderr, "Storm failed to compile a shader for this stage\n");
            return img;
        }
        HgiTextureHandle texture = m_engine.GetAovTexture(HdAovTokens->color);
        if (!texture) return img;
        HgiTextureDesc const desc = texture->GetDescriptor();
        size_t size = 0;
        auto buffer = HdStTextureUtils::HgiTextureReadback(m_engine.GetHgi(), texture, &size);
        img.width = desc.dimensions[0];
        img.height = desc.dimensions[1];
        const size_t count = static_cast<size_t>(img.width) * img.height * 4;
        img.rgba.resize(count);
        switch (desc.format) {
        case HgiFormatFloat16Vec4:
            for (size_t i = 0; i < count; ++i) img.rgba[i] = reinterpret_cast<const GfHalf *>(buffer.get())[i];
            break;
        case HgiFormatFloat32Vec4:
            std::memcpy(img.rgba.data(), buffer.get(), count * sizeof(float));
            break;
        case HgiFormatUNorm8Vec4:
            for (size_t i = 0; i < count; ++i) img.rgba[i] = buffer.get()[i] / 255.0f;
            break;
        default:
            std::fprintf(stderr, "unexpected AOV format %d\n", int(desc.format));
            img = {};
        }
        return img;
    }

    UsdStageRefPtr const &stage() const { return m_stage; }

private:
    static UsdImagingGLEngine::Parameters Params()
    {
        UsdImagingGLEngine::Parameters p;
        if (g_hgi) p.driver = HdDriver{HgiTokens->renderDriver, VtValue(g_hgi.get())};
        p.rendererPluginId = TfToken("HdStormRendererPlugin");
        return p;
    }

    UsdStageRefPtr m_stage;
    UsdImagingGLEngine m_engine;
    UsdImagingGLRenderParams m_params;
};

UsdStageRefPtr StageFromString(std::string const &text)
{
    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    if (!layer->ImportFromString(text)) return nullptr;
    return UsdStage::Open(layer);
}

Image Render(std::string const &text, bool sceneLights = false)
{
    UsdStageRefPtr stage = StageFromString(text);
    if (!stage) return {};
    return Renderer(stage, sceneLights).render();
}

// ---------------------------------------------------------------- textures

struct Texel {
    uint8_t r, g, b;
};

// Four quadrants (top-left red, top-right green, bottom-left blue,
// bottom-right white), RGBA u8, optionally recoloured.
std::vector<std::byte> Quadrants(int size, Texel tl, Texel tr, Texel bl, Texel br)
{
    std::vector<std::byte> px(static_cast<size_t>(size) * size * 4);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            Texel t = y < size / 2 ? (x < size / 2 ? tl : tr) : (x < size / 2 ? bl : br);
            std::byte *p = &px[(static_cast<size_t>(y) * size + x) * 4];
            p[0] = std::byte(t.r);
            p[1] = std::byte(t.g);
            p[2] = std::byte(t.b);
            p[3] = std::byte(255);
        }
    return px;
}

std::vector<std::byte> DefaultQuadrants(int size)
{
    return Quadrants(size, {230, 40, 40}, {40, 230, 40}, {40, 40, 230}, {230, 230, 230});
}

std::vector<std::byte> Checker(int size)
{
    std::vector<std::byte> px(static_cast<size_t>(size) * size * 4);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const std::byte v = ((x + y) & 1) ? std::byte(255) : std::byte(0);
            std::byte *p = &px[(static_cast<size_t>(y) * size + x) * 4];
            p[0] = p[1] = p[2] = v;
            p[3] = std::byte(255);
        }
    return px;
}

std::string WritePng(std::filesystem::path const &dir, std::string const &name, std::vector<std::byte> const &px,
                     int size)
{
    const std::filesystem::path path = dir / name;
    auto out = OIIO::ImageOutput::create(path.string());
    out->open(path.string(), OIIO::ImageSpec(size, size, 4, OIIO::TypeUInt8));
    out->write_image(OIIO::TypeUInt8, px.data());
    out->close();
    return path.generic_string();
}

using Bytes = std::shared_ptr<std::vector<std::byte>>;

uint64_t Publish(std::string const &name, Bytes const &px, int size, MipMode mode,
                 std::vector<Bytes> const &mips = {})
{
    RawImage raw;
    raw.width = raw.height = size;
    raw.channels = 4;
    raw.pixels = px->data();
    int w = size;
    for (Bytes const &m : mips) {
        w = std::max(1, w / 2);
        raw.mips.push_back({m->data(), w, w, 0, 0});
    }
    TextureDesc desc;
    desc.source = raw;
    desc.mips.mode = mode;
    auto keep = std::make_shared<std::vector<Bytes>>(mips);
    keep->push_back(px);
    desc.keepAlive = keep;
    std::string error;
    const uint64_t v = Registry::global().publish(name, std::move(desc), &error);
    if (!v) std::fprintf(stderr, "publish %s: %s\n", name.c_str(), error.c_str());
    return v;
}

Bytes Share(std::vector<std::byte> v) { return std::make_shared<std::vector<std::byte>>(std::move(v)); }

void Report(char const *what, Image const &mem, Image const &file)
{
    std::printf("%-46s mem == file: %s (max diff %g), lit: %s\n", what, mem == file ? "yes" : "no",
                MaxDifference(mem, file), Lit(mem) ? "yes" : "no");
}

// ---------------------------------------------------------------- cases

// The renderer draws at all: an unbound quad with a display colour.
bool Draws()
{
    std::string quad = test::QuadLayer(1);
    const std::string binding = "    rel material:binding = </Looks/M>\n";
    quad.replace(quad.find(binding), binding.size(), "    color3f[] primvars:displayColor = [(1, 0, 0)]\n");
    Image img = Render("#usda 1.0\n" + quad);
    if (!img.width) {
        std::fprintf(stderr, "no color AOV\n");
        return false;
    }
    const float *c = img.at(kSize / 2, kSize / 2), *corner = img.at(0, 0);
    std::printf("display colour quad: centre (%.3f %.3f %.3f %.3f), corner (%.3f %.3f %.3f %.3f)\n", c[0], c[1], c[2],
                c[3], corner[0], corner[1], corner[2], corner[3]);
    return c[0] > 0.05f;
}

void PreviewSurface(std::filesystem::path const &dir)
{
    auto px = Share(DefaultQuadrants(kSize));
    Publish("storm/quad.png", px, kSize, MipMode::FillMissing);
    const std::string file = WritePng(dir, "quad.png", *px, kSize);
    for (std::string cs : {"auto", "raw", "sRGB"}) {
        Image mem = Render(test::PreviewSurfaceStage("memtex:/storm/quad.png", cs));
        Image ref = Render(test::PreviewSurfaceStage(file, cs));
        Report(("UsdUVTexture sourceColorSpace=" + cs).c_str(), mem, ref);
        CHECK_MSG(mem.width == kSize && mem == ref, "UsdUVTexture %s: differs from the file", cs.c_str());
        CHECK(Lit(mem));
        if (cs == "raw" && mem.width == kSize) {
            const float *tl = mem.at(8, 8), *tr = mem.at(56, 8), *bl = mem.at(8, 56);
            std::printf("  raw quadrants: TL (%.3f %.3f %.3f) TR (%.3f %.3f %.3f) BL (%.3f %.3f %.3f)\n", tl[0], tl[1],
                        tl[2], tr[0], tr[1], tr[2], bl[0], bl[1], bl[2]);
            CHECK(std::fabs(tl[0] - 230 / 255.0f) < 0.01f && tl[1] < 0.2f); // red, the image's top-left
            CHECK(tr[1] > 0.8f && tr[0] < 0.2f);
            CHECK(bl[2] > 0.8f && bl[0] < 0.2f);
        }
    }
}

void Mips(std::filesystem::path const &dir)
{
    // Provided levels: level 0 quadrants, every lower level magenta. A
    // minified quad samples the lower levels.
    const int size = 256;
    auto l0 = Share(DefaultQuadrants(size));
    std::vector<Bytes> mips;
    const Texel magenta{255, 0, 255};
    for (int w = size / 2; w >= 1; w /= 2) mips.push_back(Share(Quadrants(w, magenta, magenta, magenta, magenta)));
    Publish("storm/provided.png", l0, size, MipMode::Off, mips);
    Image minified = Render(test::PreviewSurfaceStage("memtex:/storm/provided.png", "raw", 1.0f / 16));
    const float *c = minified.width ? minified.at(kSize / 2, kSize / 2) : nullptr;
    if (c) std::printf("provided mips, minified quad: (%.3f %.3f %.3f)\n", c[0], c[1], c[2]);
    CHECK_MSG(c && c[0] > 0.95f && c[1] < 0.05f && c[2] > 0.95f, "minified quad does not show the provided mips");

    // Generated levels: a 1-texel checker averages to grey from level 1 on.
    auto checker = Share(Checker(size));
    Publish("storm/checker.png", checker, size, MipMode::FillMissing);
    TexturePtr t = Registry::global().find("storm/checker.png");
    CHECK(!t->levelsReady());
    Image gen = Render(test::PreviewSurfaceStage("memtex:/storm/checker.png", "raw", 1.0f / 16));
    CHECK_MSG(t->levelsReady(), "Storm did not read the generated levels");
    const std::string file = WritePng(dir, "checker.png", *checker, size);
    Image ref = Render(test::PreviewSurfaceStage(file, "raw", 1.0f / 16)); // GPU-generated mips
    const float *g = gen.width ? gen.at(kSize / 2, kSize / 2) : nullptr;
    const float *r = ref.width ? ref.at(kSize / 2, kSize / 2) : nullptr;
    if (g && r) std::printf("generated mips, minified quad: %.3f (file with GPU mips: %.3f)\n", g[0], r[0]);
    CHECK(g && r && std::fabs(g[0] - 0.5f) < 0.02f && std::fabs(g[0] - r[0]) < 0.02f);
}

void Updates()
{
    auto a = Share(DefaultQuadrants(kSize));
    const uint64_t v1 = Publish("storm/live.png", a, kSize, MipMode::FillMissing);
    UsdStageRefPtr stage = StageFromString(test::PreviewSurfaceStage(MakeUri("storm/live.png", v1), "raw"));
    UsdShadeInput file = UsdShadeShader(stage->GetPrimAtPath(SdfPath("/Looks/M/Tex"))).GetInput(TfToken("file"));
    Renderer renderer(stage);
    Image first = renderer.render();
    CHECK(first.width && first.at(8, 8)[0] > 0.8f);

    // A new version under the same name, authored as its versioned URI.
    auto b = Share(Quadrants(kSize, {20, 20, 240}, {20, 20, 240}, {20, 20, 240}, {20, 20, 240}));
    const uint64_t v2 = Publish("storm/live.png", b, kSize, MipMode::FillMissing);
    file.Set(SdfAssetPath(MakeUri("storm/live.png", v2)));
    Image second = renderer.render();
    const float *p = second.width ? second.at(8, 8) : nullptr;
    if (p) std::printf("after the update: (%.3f %.3f %.3f)\n", p[0], p[1], p[2]);
    CHECK_MSG(p && p[2] > 0.9f && p[0] < 0.1f, "the new version is not shown");

    // Unversioned URI: Storm keeps the texture it loaded for that path.
    UsdStageRefPtr plainStage = StageFromString(test::PreviewSurfaceStage("memtex:/storm/live.png", "raw"));
    UsdShadeInput plainFile =
        UsdShadeShader(plainStage->GetPrimAtPath(SdfPath("/Looks/M/Tex"))).GetInput(TfToken("file"));
    Renderer plain(plainStage);
    Image before = plain.render();
    Publish("storm/live.png", a, kSize, MipMode::FillMissing);
    plainFile.Set(SdfAssetPath("memtex:/storm/live.png"));
    Image after = plain.render();
    std::printf("unversioned URI after a publish: %s\n", before == after ? "unchanged (as documented)" : "reloaded");
}

void MaterialX(std::filesystem::path const &dir)
{
    auto px = Share(DefaultQuadrants(kSize));
    Publish("storm/mtlx.png", px, kSize, MipMode::FillMissing);
    const std::string file = WritePng(dir, "mtlx.png", *px, kSize);
    Image srgb, raw;
    for (test::MtlxImageCase const &c : test::MtlxImageCases()) {
        Image mem = Render(test::MtlxStage(c, "memtex:/storm/mtlx.png"));
        Image ref = Render(test::MtlxStage(c, file));
        const std::string what = std::string(c.id) + " " + (*c.colorSpace ? c.colorSpace : "-");
        Report(what.c_str(), mem, ref);
        CHECK_MSG(mem.width == kSize && mem == ref, "%s: differs from the file", what.c_str());
        CHECK_MSG(Lit(mem), "%s: black", what.c_str());
        if (std::string(c.id) == "ND_image_color3" && std::string(c.colorSpace) == "srgb_texture") srgb = mem;
        if (std::string(c.id) == "ND_image_color3" && std::string(c.colorSpace) == "raw") raw = mem;
    }
    CHECK_MSG(srgb.width && raw.width && !(srgb == raw), "colour space on the node has no effect");

    // .mtlx documents referenced from a stage.
    for (std::string scope : {"", "override"}) {
        const std::string name = "storm_" + (scope.empty() ? std::string("plain") : scope);
        std::ofstream(dir / (name + "_mem.mtlx")) << test::MtlxDocument("memtex:/storm/mtlx.png", scope);
        std::ofstream(dir / (name + "_file.mtlx")) << test::MtlxDocument(file, scope);
        Image mem = Render(test::MtlxReferenceStage((dir / (name + "_mem.mtlx")).generic_string()));
        Image ref = Render(test::MtlxReferenceStage((dir / (name + "_file.mtlx")).generic_string()));
        Report(("referenced .mtlx, fileprefix " + (scope.empty() ? std::string("none") : scope)).c_str(), mem, ref);
        CHECK_MSG(mem.width == kSize && mem == ref && Lit(mem), ".mtlx %s: differs from the file", name.c_str());
    }

    // An update through a MaterialX image node.
    test::MtlxImageCase const &color3 = test::MtlxImageCases().front();
    auto a = Share(DefaultQuadrants(kSize));
    const uint64_t v1 = Publish("storm/mtlx_live.png", a, kSize, MipMode::FillMissing);
    UsdStageRefPtr stage = StageFromString(test::MtlxStage(color3, MakeUri("storm/mtlx_live.png", v1)));
    Renderer renderer(stage);
    Image first = renderer.render();
    auto b = Share(Quadrants(kSize, {20, 20, 240}, {20, 20, 240}, {20, 20, 240}, {20, 20, 240}));
    const uint64_t v2 = Publish("storm/mtlx_live.png", b, kSize, MipMode::FillMissing);
    UsdShadeShader(stage->GetPrimAtPath(SdfPath("/Looks/M/Image")))
        .GetInput(TfToken("file"))
        .Set(SdfAssetPath(MakeUri("storm/mtlx_live.png", v2)));
    Image second = renderer.render();
    const std::string fileB = WritePng(dir, "mtlx_live_b.png", *b, kSize);
    Image ref = Render(test::MtlxStage(color3, fileB));
    Report("MaterialX image update", second, ref);
    CHECK_MSG(second.width && !(first == second) && second == ref, "MaterialX image node: the update is not shown");
}

// ---------------------------------------------------------------- dome light

// A lat-long float RGB image: `top` above the horizon row, `bottom` below.
std::vector<std::byte> LatLong(int w, int h, std::array<float, 3> top, std::array<float, 3> bottom)
{
    std::vector<std::byte> px(static_cast<size_t>(w) * h * 3 * sizeof(float));
    auto *f = reinterpret_cast<float *>(px.data());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) f[(static_cast<size_t>(y) * w + x) * 3 + c] = (y < h / 2 ? top : bottom)[c];
    return px;
}

uint64_t PublishFloatRgb(std::string const &name, Bytes const &px, int w, int h)
{
    RawImage raw;
    raw.width = w;
    raw.height = h;
    raw.channels = 3;
    raw.type = PixelType::Float;
    raw.pixels = px->data();
    TextureDesc desc;
    desc.source = raw;
    desc.mips.mode = MipMode::FillMissing;
    desc.keepAlive = px;
    std::string error;
    const uint64_t v = Registry::global().publish(name, std::move(desc), &error);
    if (!v) std::fprintf(stderr, "publish %s: %s\n", name.c_str(), error.c_str());
    return v;
}

std::string WriteExr(std::filesystem::path const &dir, std::string const &name, std::vector<std::byte> const &px, int w,
                     int h)
{
    const std::filesystem::path path = dir / name;
    auto out = OIIO::ImageOutput::create(path.string());
    out->open(path.string(), OIIO::ImageSpec(w, h, 3, OIIO::TypeFloat));
    out->write_image(OIIO::TypeFloat, px.data());
    out->close();
    return path.generic_string();
}

std::string DomeStage(std::string const &file)
{
    return "#usda 1.0\n"
           "def Mesh \"Quad\" (prepend apiSchemas = [\"MaterialBindingAPI\"])\n"
           "{\n"
           "    int[] faceVertexCounts = [4]\n"
           "    int[] faceVertexIndices = [0, 1, 2, 3]\n"
           "    point3f[] points = [(-0.5, -0.5, 0), (0.5, -0.5, 0), (0.5, 0.5, 0), (-0.5, 0.5, 0)]\n"
           "    normal3f[] normals = [(0, 0, 1), (0, 0, 1), (0, 0, 1), (0, 0, 1)] (interpolation = \"vertex\")\n"
           "    uniform token subdivisionScheme = \"none\"\n"
           "    rel material:binding = </Looks/M>\n"
           "}\n"
           "def DomeLight \"Dome\"\n"
           "{\n"
           "    asset inputs:texture:file = @" + file + "@\n"
           "    token inputs:texture:format = \"latlong\"\n"
           "    float inputs:intensity = 1\n"
           "}\n"
           "def Scope \"Looks\"\n"
           "{\n"
           "    def Material \"M\"\n"
           "    {\n"
           "        token outputs:surface.connect = </Looks/M/Surface.outputs:surface>\n"
           "        def Shader \"Surface\"\n"
           "        {\n"
           "            uniform token info:id = \"UsdPreviewSurface\"\n"
           "            color3f inputs:diffuseColor = (1, 1, 1)\n"
           "            float inputs:roughness = 1\n"
           "            token outputs:surface\n"
           "        }\n"
           "    }\n"
           "}\n";
}

void DomeLight(std::filesystem::path const &dir)
{
    struct Case {
        const char *name, *file;
        std::array<float, 3> top, bottom;
    } const cases[] = {{"constant", "const", {0.9f, 0.45f, 0.15f}, {0.9f, 0.45f, 0.15f}},
                       {"two-colour", "two", {2.0f, 0.2f, 0.2f}, {0.1f, 0.1f, 1.5f}}};
    const int w = 64, h = 32;
    Image constant;
    for (Case const &c : cases) {
        const std::string name = std::string("dome_") + c.file + ".exr";
        auto px = Share(LatLong(w, h, c.top, c.bottom));
        PublishFloatRgb("storm/" + name, px, w, h);
        const std::string file = WriteExr(dir, name, *px, w, h);
        Image mem = Render(DomeStage("memtex:/storm/" + name), true);
        Image ref = Render(DomeStage(file), true);
        Report((std::string("DomeLight ") + c.name).c_str(), mem, ref);
        CHECK_MSG(mem.width == kSize && Lit(mem), "DomeLight %s: black", c.name);
        CHECK_MSG(mem.width == kSize && MaxDifference(mem, ref) < 1e-3f, "DomeLight %s: differs from the file",
                  c.name);
        if (mem.width != kSize) continue;
        // The background shows the dome, the quad is lit by it.
        const float *bg = mem.at(2, 2), *quad = mem.at(kSize / 2, kSize / 2);
        std::printf("  %s: background (%.3f %.3f %.3f), quad (%.3f %.3f %.3f)\n", c.name, bg[0], bg[1], bg[2], quad[0],
                    quad[1], quad[2]);
        if (c.top == c.bottom) {
            CHECK(std::fabs(bg[0] - c.top[0]) < 0.05f && std::fabs(bg[1] - c.top[1]) < 0.05f &&
                  std::fabs(bg[2] - c.top[2]) < 0.05f);
            CHECK(quad[0] > quad[1] && quad[1] > quad[2] && quad[0] > 0.1f);
            constant = mem;
        } else {
            CHECK_MSG(!(mem == constant), "two-colour dome renders like the constant one");
        }
    }
}

// ---------------------------------------------------------------- UDIM

// A quad over two tiles: u from 0 to 2, so the left half samples tile 1001
// and the right half tile 1002.
std::string UdimStage(std::string const &file)
{
    return "#usda 1.0\n"
           "def Mesh \"Quad\" (prepend apiSchemas = [\"MaterialBindingAPI\"])\n"
           "{\n"
           "    int[] faceVertexCounts = [4]\n"
           "    int[] faceVertexIndices = [0, 1, 2, 3]\n"
           "    point3f[] points = [(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)]\n"
           "    texCoord2f[] primvars:st = [(0, 0), (2, 0), (2, 1), (0, 1)] (interpolation = \"vertex\")\n"
           "    uniform token subdivisionScheme = \"none\"\n"
           "    rel material:binding = </Looks/M>\n"
           "}\n"
           "def Scope \"Looks\"\n"
           "{\n"
           "    def Material \"M\"\n"
           "    {\n"
           "        token outputs:surface.connect = </Looks/M/Surface.outputs:surface>\n"
           "        def Shader \"Surface\"\n"
           "        {\n"
           "            uniform token info:id = \"UsdPreviewSurface\"\n"
           "            color3f inputs:diffuseColor = (0, 0, 0)\n"
           "            int inputs:useSpecularWorkflow = 1\n"
           "            color3f inputs:specularColor = (0, 0, 0)\n"
           "            color3f inputs:emissiveColor.connect = </Looks/M/Tex.outputs:rgb>\n"
           "            token outputs:surface\n"
           "        }\n"
           "        def Shader \"Primvar\"\n"
           "        {\n"
           "            uniform token info:id = \"UsdPrimvarReader_float2\"\n"
           "            string inputs:varname = \"st\"\n"
           "            float2 outputs:result\n"
           "        }\n"
           "        def Shader \"Tex\"\n"
           "        {\n"
           "            uniform token info:id = \"UsdUVTexture\"\n"
           "            asset inputs:file = @" + file + "@\n"
           "            token inputs:sourceColorSpace = \"raw\"\n"
           "            float2 inputs:st.connect = </Looks/M/Primvar.outputs:result>\n"
           "            float3 outputs:rgb\n"
           "        }\n"
           "    }\n"
           "}\n";
}

void Udim(std::filesystem::path const &dir)
{
    auto t1 = Share(Quadrants(kSize, {230, 40, 40}, {230, 40, 40}, {230, 40, 40}, {230, 40, 40}));
    auto t2 = Share(Quadrants(kSize, {40, 40, 230}, {40, 40, 230}, {40, 40, 230}, {40, 40, 230}));
    Publish("storm/udim.1001.png", t1, kSize, MipMode::FillMissing);
    Publish("storm/udim.1002.png", t2, kSize, MipMode::FillMissing);
    WritePng(dir, "udim.1001.png", *t1, kSize);
    WritePng(dir, "udim.1002.png", *t2, kSize);
    Image mem = Render(UdimStage("memtex:/storm/udim.<UDIM>.png"));
    Image ref = Render(UdimStage((dir / "udim.<UDIM>.png").generic_string()));
    Report("UDIM two tiles", mem, ref);
    CHECK_MSG(ref.width == kSize && ref.at(8, 32)[0] > 0.5f && ref.at(56, 32)[2] > 0.5f,
              "the file reference does not show both tiles");
    CHECK_MSG(mem.width == kSize && Lit(mem) && mem == ref, "UDIM: differs from the files");
    if (mem.width == kSize) {
        const float *l = mem.at(8, 32), *r = mem.at(56, 32);
        std::printf("  left (%.3f %.3f %.3f), right (%.3f %.3f %.3f)\n", l[0], l[1], l[2], r[0], r[1], r[2]);
    }
}

} // namespace

int main(int argc, char **argv)
{
    const std::filesystem::path dir = argc > 1 ? argv[1] : "storm";
    std::filesystem::create_directories(dir);
    const std::string api = argc > 2 ? argv[2] : "opengl";
    if (api != "opengl" && api != "vulkan") {
        std::fprintf(stderr, "unknown graphics API '%s'\n", api.c_str());
        return 1;
    }
    GLContext context;
    // The Hgi must be destroyed on every exit path: the Vulkan validation
    // layer reports (and aborts on) objects alive at process exit.
    struct HgiReset {
        ~HgiReset() { g_hgi.reset(); }
    } hgiReset;
    if (api == "vulkan") {
        if (!Hgi::IsSupported(HgiTokens->Vulkan)) {
            std::fprintf(stderr, "HgiVulkan is not available in this USD build or on this machine: skipped\n");
            return kSkipExitCode;
        }
        g_hgi = Hgi::CreateNamedHgi(HgiTokens->Vulkan);
        if (!g_hgi) {
            std::fprintf(stderr, "HgiVulkan could not be created: skipped\n");
            return kSkipExitCode;
        }
    } else {
        if (!context.create()) {
            std::fprintf(stderr, "no OpenGL context\n");
            return 1;
        }
        GarchGLApiLoad();
    }
    ShaderFailures failures;
    g_shaderFailures = &failures;
    if (!Draws()) {
        std::fprintf(stderr, "Storm did not draw the display colour quad\n");
        return 1;
    }
    PreviewSurface(dir);
    Mips(dir);
    Updates();
    MaterialX(dir);
    DomeLight(dir);
    Udim(dir);
    g_shaderFailures = nullptr;
    return test::finish(api == "vulkan" ? "test_storm_vulkan" : "test_storm");
}
