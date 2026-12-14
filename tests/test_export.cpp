// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Exporting the memtex textures a stage references (memtex/usd/export.h):
// files written with the published pixels (exact for the lossless formats),
// asset paths rewritten relative to the output layer (single values, arrays,
// time samples, shader inputs and dome lights), source layers untouched, the
// output layer used without memtex, missing textures and the overwrite policy.

#include "common.h"

#include "memtex/usd/asset.h"
#include "memtex/usd/export.h"

#include <OpenImageIO/imagebuf.h>
#include <OpenImageIO/imageio.h>

#include <pxr/base/vt/array.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdLux/domeLight.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdShade/shader.h>

#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace memtex;
namespace fs = std::filesystem;

namespace {

struct Pub {
    std::shared_ptr<std::vector<std::byte>> pixels;
    int w = 0, h = 0, c = 0;
    PixelType type = PixelType::UInt8;
};

Pub Publish(Registry &registry, std::string const &name, int w, int h, int c, PixelType type, uint32_t seed,
            std::string colorSpace = {})
{
    Pub p;
    p.pixels = std::make_shared<std::vector<std::byte>>(test::MakePattern(w, h, c, type, seed));
    p.w = w;
    p.h = h;
    p.c = c;
    p.type = type;
    RawImage raw;
    raw.width = w;
    raw.height = h;
    raw.channels = c;
    raw.type = type;
    raw.pixels = p.pixels->data();
    TextureDesc desc;
    desc.source = raw;
    desc.colorSpace = std::move(colorSpace);
    desc.keepAlive = p.pixels;
    std::string error;
    CHECK_MSG(registry.publish(name, std::move(desc), &error) != 0, "%s", error.c_str());
    return p;
}

// Level 0 of a file, read as `type` (the file's own type for the lossless formats).
bool SameAsFile(fs::path const &file, Pub const &p, bool exact = true)
{
    // Straight alpha is read as stored (readers premultiply it by default).
    OIIO::ImageSpec config;
    config.attribute("oiio:UnassociatedAlpha", 1);
    OIIO::ImageBuf buf(file.string(), 0, 0, nullptr, &config);
    if (!buf.read(0, 0, true)) return false;
    if (buf.spec().width != p.w || buf.spec().height != p.h || buf.spec().nchannels != p.c) return false;
    std::vector<std::byte> out(p.pixels->size());
    if (!buf.get_pixels(buf.roi(), memtex::ToTypeDesc(p.type), out.data())) return false;
    return !exact || out == *p.pixels;
}

std::string LayerText(SdfLayerHandle const &layer)
{
    std::string text;
    layer->ExportToString(&text);
    return text;
}

std::string ReadFile(fs::path const &file)
{
    std::ifstream in(file, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

struct Scene {
    UsdStageRefPtr stage;
    Pub albedo, normal, env, mask, ramp;
    uint64_t albedoV1 = 0;
};

Scene MakeScene(Registry &registry)
{
    Scene s;
    s.albedo = Publish(registry, "exp/albedo.png", 32, 16, 4, PixelType::UInt8, 1, "srgb_texture");
    s.normal = Publish(registry, "exp/normal map.png", 16, 16, 3, PixelType::UInt16, 2, "raw");
    s.env = Publish(registry, "exp/env.exr", 32, 16, 4, PixelType::Float, 3);
    s.mask = Publish(registry, "exp/mask", 8, 8, 1, PixelType::UInt8, 4);
    s.ramp = Publish(registry, "exp/ramp", 8, 4, 2, PixelType::UInt8, 5);
    s.albedoV1 = registry.find("exp/albedo.png")->version();

    s.stage = UsdStage::CreateInMemory();
    UsdGeomMesh::Define(s.stage, SdfPath("/World/Quad"));
    UsdShadeMaterial::Define(s.stage, SdfPath("/World/Mat"));
    auto texture = UsdShadeShader::Define(s.stage, SdfPath("/World/Mat/Tex"));
    texture.CreateIdAttr(VtValue(TfToken("UsdUVTexture")));
    texture.CreateInput(TfToken("file"), SdfValueTypeNames->Asset).Set(SdfAssetPath("memtex:/exp/albedo.png"));
    // Same texture again, pinned to its version, and a name with a space.
    auto pinned = UsdShadeShader::Define(s.stage, SdfPath("/World/Mat/Pinned"));
    pinned.CreateInput(TfToken("file"), SdfValueTypeNames->Asset)
        .Set(SdfAssetPath(MakeUri("exp/albedo.png", s.albedoV1)));
    auto normal = UsdShadeShader::Define(s.stage, SdfPath("/World/Mat/Normal"));
    normal.CreateInput(TfToken("file"), SdfValueTypeNames->Asset).Set(SdfAssetPath("memtex:/exp/normal map.png"));
    // An array, a time-sampled path, a file path and a missing texture.
    auto other = UsdShadeShader::Define(s.stage, SdfPath("/World/Mat/Other"));
    other.GetPrim()
        .CreateAttribute(TfToken("custom:maps"), SdfValueTypeNames->AssetArray)
        .Set(VtArray<SdfAssetPath>{SdfAssetPath("memtex:/exp/mask"), SdfAssetPath("textures/disk.png"),
                                   SdfAssetPath("memtex:/exp/ramp")});
    auto animated = other.GetPrim().CreateAttribute(TfToken("custom:animated"), SdfValueTypeNames->Asset);
    animated.Set(SdfAssetPath("memtex:/exp/mask"), UsdTimeCode(1.0));
    animated.Set(SdfAssetPath("memtex:/exp/ramp"), UsdTimeCode(2.0));
    auto dome = UsdLuxDomeLight::Define(s.stage, SdfPath("/World/Dome"));
    dome.CreateTextureFileAttr().Set(SdfAssetPath("memtex:/exp/env.exr"));
    return s;
}

SdfAssetPath AssetOf(SdfLayerHandle const &layer, char const *path)
{
    VtValue v = layer->GetAttributeAtPath(SdfPath(path))->GetDefaultValue();
    return v.IsHolding<SdfAssetPath>() ? v.UncheckedGet<SdfAssetPath>() : SdfAssetPath();
}

void ExportsFormats(fs::path const &dir)
{
    Registry registry;
    usd::SetResolverRegistry(&registry);
    Scene s = MakeScene(registry);
    const std::string before = LayerText(s.stage->GetRootLayer());

    struct Case {
        usd::ExportFormat format;
        const char *name, *albedoExt, *normalExt, *envExt;
    };
    const Case cases[] = {
        {usd::ExportFormat::Auto, "auto", "png", "png", "exr"},
        {usd::ExportFormat::Png, "png", "png", "png", "png"},
        {usd::ExportFormat::Tiff, "tiff", "tif", "tif", "tif"},
        {usd::ExportFormat::Exr, "exr", "exr", "exr", "exr"},
        {usd::ExportFormat::Tx, "tx", "tx", "tx", "tx"},
    };
    for (Case const &c : cases) {
        const fs::path out = dir / c.name;
        usd::ExportOptions options;
        options.outputDir = out.string();
        options.layerPath = "shots/shot.usda";
        options.textureDir = "maps";
        options.format = c.format;
        options.skipMissing = false;
        usd::ExportResult r = usd::ExportStage(s.stage, options);
        // The stage has no missing texture here: only memtex ones.
        CHECK_MSG(r.ok, "%s: %s", c.name, r.error.c_str());
        if (!r.ok) continue;
        // albedo, albedo pinned (same version: one file), normal, mask, ramp, env
        CHECK_MSG(r.textures.size() == 6, "%s: %zu textures", c.name, r.textures.size());
        CHECK(r.rewritten == 8); // 2 albedo + normal + 3 array/animated mask,ramp... counted per path
        CHECK(fs::exists(r.layerPath));

        SdfLayerRefPtr layer = SdfLayer::FindOrOpen(r.layerPath);
        CHECK(layer);
        if (!layer) continue;
        const std::string text = LayerText(layer);
        CHECK_MSG(text.find("memtex:") == std::string::npos, "%s: memtex path left", c.name);
        // Paths are relative to the layer: ../maps/<file>.
        const std::string albedoAuthored = AssetOf(layer, "/World/Mat/Tex.inputs:file").GetAssetPath();
        CHECK_MSG(albedoAuthored == std::string("../maps/exp/albedo.") + c.albedoExt, "%s: %s", c.name,
                  albedoAuthored.c_str());
        CHECK(AssetOf(layer, "/World/Mat/Pinned.inputs:file").GetAssetPath() == albedoAuthored);
        // Resolved with the registry gone: plain files.
        for (const char *prop : {"/World/Mat/Tex.inputs:file", "/World/Mat/Normal.inputs:file",
                                 "/World/Dome.inputs:texture:file"}) {
            std::string asset = AssetOf(layer, prop).GetAssetPath();
            fs::path file = fs::path(layer->ComputeAbsolutePath(asset));
            CHECK_MSG(fs::exists(file), "%s: %s -> %s", c.name, prop, file.string().c_str());
        }
        VtValue arr = layer->GetAttributeAtPath(SdfPath("/World/Mat/Other.custom:maps"))->GetDefaultValue();
        CHECK(arr.IsHolding<VtArray<SdfAssetPath>>());
        if (arr.IsHolding<VtArray<SdfAssetPath>>()) {
            auto const &a = arr.UncheckedGet<VtArray<SdfAssetPath>>();
            CHECK(a.size() == 3);
            CHECK(a[1].GetAssetPath() == "textures/disk.png"); // untouched
            CHECK(a[0].GetAssetPath().rfind("../maps/exp/mask.", 0) == 0);
        }
        VtValue sample;
        CHECK(layer->QueryTimeSample(SdfPath("/World/Mat/Other.custom:animated"), 2.0, &sample));
        CHECK(sample.IsHolding<SdfAssetPath>() &&
              sample.UncheckedGet<SdfAssetPath>().GetAssetPath().rfind("../maps/exp/ramp.", 0) == 0);

        // Pixels: exact for lossless formats of the right type.
        fs::path maps = out / "maps" / "exp";
        // Png quantises float to 8 bit; OpenEXR stores 16 bit integers as half.
        const bool pngEnv = c.format == usd::ExportFormat::Png;
        const bool exr = c.format == usd::ExportFormat::Exr;
        CHECK_MSG(SameAsFile(maps / (std::string("albedo.") + c.albedoExt), s.albedo), "%s: albedo pixels", c.name);
        CHECK_MSG(SameAsFile(maps / (std::string("normal_map.") + c.normalExt), s.normal, !exr), "%s: normal pixels",
                  c.name);
        CHECK_MSG(SameAsFile(maps / (std::string("env.") + c.envExt), s.env, !pngEnv), "%s: env pixels", c.name);
        CHECK_MSG(SameAsFile(maps / (std::string("mask.") + c.albedoExt), s.mask), "%s: mask pixels", c.name);
        CHECK_MSG(SameAsFile(maps / (std::string("ramp.") + c.albedoExt), s.ramp), "%s: ramp pixels", c.name);
    }
    // The source stage's layers were not touched.
    CHECK(LayerText(s.stage->GetRootLayer()) == before);
    CHECK(s.stage->GetRootLayer()->GetAttributeAtPath(SdfPath("/World/Mat/Tex.inputs:file"))
              ->GetDefaultValue()
              .UncheckedGet<SdfAssetPath>()
              .GetAssetPath() == "memtex:/exp/albedo.png");
    usd::SetResolverRegistry(&Registry::global());
}

void ExportsLayerAndMips(fs::path const &dir)
{
    Registry registry;
    usd::SetResolverRegistry(&registry);
    Scene s = MakeScene(registry);
    // ExportLayer keeps the layer's own opinions: copy the root layer's content.
    usd::ExportOptions options;
    options.outputDir = (dir / "layer").string();
    options.layerPath = "scene.usdc";
    options.format = usd::ExportFormat::Exr;
    options.mips = true;
    usd::ExportResult r = usd::ExportLayer(s.stage->GetRootLayer(), options);
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    if (r.ok) {
        auto in = OIIO::ImageInput::open((fs::path(r.layerPath).parent_path() / "textures/exp/albedo.exr").string());
        CHECK(in);
        if (in) {
            int levels = 0;
            while (in->seek_subimage(0, levels)) ++levels;
            CHECK_MSG(levels == MipLevelCount(32, 16), "exr levels %d", levels);
            // Level 1 is the texture's own level 1 (box filter).
            TexturePtr t = registry.find("exp/albedo.png");
            auto lv = t->levels();
            CHECK(in->seek_subimage(0, 1));
            std::vector<std::byte> level1(lv[1].spanBytes(4));
            CHECK(in->read_image(0, 1, 0, -1, OIIO::TypeUInt8, level1.data()));
            bool same = true;
            for (int y = 0; y < lv[1].height; ++y)
                same = same && std::memcmp(level1.data() + y * lv[1].width * 4, lv[1].data + y * lv[1].rowStride,
                                           lv[1].width * 4) == 0;
            CHECK_MSG(same, "exr level 1 pixels");
            in->close();
        }
        // A .usdc layer opens and has no memtex path.
        SdfLayerRefPtr layer = SdfLayer::FindOrOpen(r.layerPath);
        CHECK(layer && LayerText(layer).find("memtex:") == std::string::npos);
    }
    // tx with a named filter: mip-mapped TIFF whose level 0 is exact.
    options.outputDir = (dir / "tx").string();
    options.layerPath = "scene.usda";
    options.format = usd::ExportFormat::Tx;
    options.mipOptions.filter = "lanczos3";
    r = usd::ExportLayer(s.stage->GetRootLayer(), options);
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    if (r.ok) {
        fs::path tx = fs::path(r.layerPath).parent_path() / "textures/exp/albedo.tx";
        auto in = OIIO::ImageInput::open(tx.string());
        CHECK(in);
        int levels = 0;
        while (in && in->seek_subimage(0, levels)) ++levels;
        CHECK_MSG(levels == MipLevelCount(32, 16), "tx levels %d", levels);
        CHECK(SameAsFile(tx, s.albedo));
    }
    usd::SetResolverRegistry(&Registry::global());
}

void MissingTextures(fs::path const &dir)
{
    Registry registry;
    usd::SetResolverRegistry(&registry);
    Scene s = MakeScene(registry);
    UsdShadeShader gone = UsdShadeShader::Define(s.stage, SdfPath("/World/Mat/Gone"));
    gone.CreateInput(TfToken("file"), SdfValueTypeNames->Asset).Set(SdfAssetPath("memtex:/exp/never"));
    gone.GetPrim()
        .CreateAttribute(TfToken("custom:pinned"), SdfValueTypeNames->Asset)
        .Set(SdfAssetPath(MakeUri("exp/albedo.png", 9999)));

    usd::ExportOptions options;
    options.outputDir = (dir / "missing").string();
    usd::ExportResult r = usd::ExportStage(s.stage, options);
    CHECK(!r.ok);
    CHECK(r.error.find("memtex:/exp/never") != std::string::npos);
    CHECK(r.error.find("v=9999") != std::string::npos);
    CHECK(r.missing.size() == 2);
    // Nothing was written.
    CHECK(!fs::exists(dir / "missing" / "scene.usda"));
    CHECK(!fs::exists(dir / "missing" / "textures"));

    options.skipMissing = true;
    r = usd::ExportStage(s.stage, options);
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    CHECK(r.missing.size() == 2);
    SdfLayerRefPtr layer = SdfLayer::FindOrOpen(r.layerPath);
    CHECK(layer);
    if (layer) {
        CHECK(AssetOf(layer, "/World/Mat/Gone.inputs:file").GetAssetPath() == "memtex:/exp/never");
        CHECK(AssetOf(layer, "/World/Mat/Tex.inputs:file").GetAssetPath().rfind("./textures/", 0) == 0);
    }
    usd::SetResolverRegistry(&Registry::global());
}

void OverwritePolicy(fs::path const &dir)
{
    Registry registry;
    usd::SetResolverRegistry(&registry);
    Scene s = MakeScene(registry);
    usd::ExportOptions options;
    options.outputDir = (dir / "overwrite").string();
    options.format = usd::ExportFormat::Png;
    usd::ExportResult r = usd::ExportStage(s.stage, options);
    CHECK_MSG(r.ok, "%s", r.error.c_str());

    options.overwrite = usd::ExportOverwrite::Fail;
    r = usd::ExportStage(s.stage, options);
    CHECK(!r.ok);
    CHECK(r.error.find("already exist") != std::string::npos);

    // Keep: an existing file is pointed at, not rewritten.
    const fs::path albedo = fs::path(options.outputDir) / "textures/exp/albedo.png";
    { std::ofstream(albedo, std::ios::binary | std::ios::trunc) << "keep me"; }
    options.overwrite = usd::ExportOverwrite::Keep;
    r = usd::ExportStage(s.stage, options);
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    CHECK(ReadFile(albedo) == "keep me");
    bool anyKept = false;
    for (auto const &t : r.textures) anyKept = anyKept || t.kept;
    CHECK(anyKept);

    // Replace (default): rewritten with the published pixels.
    options.overwrite = usd::ExportOverwrite::Replace;
    r = usd::ExportStage(s.stage, options);
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    CHECK(SameAsFile(albedo, s.albedo));
    usd::SetResolverRegistry(&Registry::global());
}

void NameCollisions(fs::path const &dir)
{
    Registry registry;
    usd::SetResolverRegistry(&registry);
    // Same stem, different extensions and versions: distinct files.
    Pub a = Publish(registry, "c/x.png", 8, 8, 4, PixelType::UInt8, 11);
    Pub b = Publish(registry, "c/x.exr", 8, 8, 4, PixelType::UInt8, 12);
    Pub c = Publish(registry, "../../escape.png", 8, 8, 4, PixelType::UInt8, 13);
    TexturePtr first = registry.find("c/x.png"); // a pinned version resolves while held
    const uint64_t v1 = first->version();
    Pub a2 = Publish(registry, "c/x.png", 8, 8, 4, PixelType::UInt8, 14);
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    auto prim = stage->DefinePrim(SdfPath("/P"));
    int i = 0;
    for (std::string uri : {std::string("memtex:/c/x.png"), std::string("memtex:/c/x.exr"),
                            MakeUri("c/x.png", v1), std::string("memtex:/../../escape.png")})
        prim.CreateAttribute(TfToken("custom:t" + std::to_string(i++)), SdfValueTypeNames->Asset)
            .Set(SdfAssetPath(uri));
    usd::ExportOptions options;
    options.outputDir = (dir / "collide").string();
    options.format = usd::ExportFormat::Png;
    usd::ExportResult r = usd::ExportStage(stage, options);
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    CHECK(r.textures.size() == 4);
    std::set<std::string> files;
    for (auto const &t : r.textures) {
        files.insert(t.file);
        CHECK(fs::exists(t.file));
        // Everything stays under the output directory.
        CHECK(fs::path(t.file).lexically_normal().string().rfind(fs::absolute(options.outputDir).string(), 0) == 0);
    }
    CHECK_MSG(files.size() == 4, "%zu distinct files", files.size());
    for (auto const &t : r.textures) {
        if (t.uri == "memtex:/c/x.png") CHECK(SameAsFile(t.file, a2));
        if (t.uri == MakeUri("c/x.png", v1)) CHECK(SameAsFile(t.file, a));
        if (t.uri == "memtex:/c/x.exr") CHECK(SameAsFile(t.file, b));
        if (t.uri == "memtex:/../../escape.png") CHECK(SameAsFile(t.file, c));
    }
    usd::SetResolverRegistry(&Registry::global());
}

} // namespace

int main(int argc, char **argv)
{
    const fs::path dir = argc > 1 ? argv[1] : "export";
    std::error_code ec;
    fs::remove_all(dir, ec);
    ExportsFormats(dir);
    ExportsLayerAndMips(dir);
    MissingTextures(dir);
    OverwritePolicy(dir);
    NameCollisions(dir);
    return test::finish("test_export");
}
