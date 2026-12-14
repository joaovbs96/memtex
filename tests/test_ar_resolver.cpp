// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// The "memtex:" Ar URI resolver: registration next to the default resolver,
// stable resolved paths, versions, zero-copy assets, lifetime, threads, and
// asset paths authored in a USD layer.
//
// Modes (argv[1]):
//   env      plugins found through PXR_PLUGINPATH_NAME (set by CTest)
//   runtime  plugins registered with PlugRegistry::RegisterPlugins before the
//            first ArGetResolver() call (argv[2]: plugin directory)
//   late     the same registration after ArGetResolver(): "memtex" must be missing

#include "common.h"

#include "memtex/usd/asset.h"

#include <pxr/base/plug/registry.h>
#include <pxr/base/tf/debug.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <filesystem>
#include <thread>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace memtex;

namespace {

bool HasMemScheme()
{
    for (auto const &s : ArGetRegisteredURISchemes())
        if (s == "memtex") return true;
    return false;
}

// An 8x8 RGBA float image served only through read().
class ReadOnlyFloat final : public ImageSource {
public:
    bool describe(ImageInfo &info, std::string *) const override
    {
        info = {8, 8, 4, PixelType::Float, 1};
        return true;
    }
    bool read(int level, PixelType type, std::byte *dst, int64_t rowStride, std::string *) const override
    {
        if (level != 0 || type != PixelType::Float) return false;
        for (int y = 0; y < 8; ++y) {
            auto *row = reinterpret_cast<float *>(dst + y * rowStride);
            for (int i = 0; i < 8 * 4; ++i) row[i] = float(y * 32 + i) / 256.0f;
        }
        return true;
    }
};

uint64_t PublishRaw(std::string const &name, std::vector<std::byte> const &pixels, int w, int h, int c,
                    std::function<void()> onRelease = {})
{
    RawImage raw;
    raw.width = w;
    raw.height = h;
    raw.channels = c;
    raw.pixels = pixels.data();
    TextureDesc desc;
    desc.source = raw;
    desc.onRelease = std::move(onRelease);
    return Registry::global().publish(name, std::move(desc));
}

void Basics(char const *exe)
{
    ArResolver &resolver = ArGetResolver();
    CHECK(HasMemScheme());
    CHECK(resolver.Resolve("memtex:/tex/a.png").empty()); // not published yet
    // The debug output (the symbol exists once the first memtex: path loaded the plugin) names the
    // registry and each resolve; it must not change any result.
    TfDebug::SetDebugSymbolsByName("MEMTEX_AR", true);
    CHECK(TfDebug::IsDebugSymbolNameEnabled("MEMTEX_AR"));
    CHECK(Registry::global().id() != 0);

    auto v1Pixels = test::MakePattern(64, 32, 3, PixelType::UInt8, 1);
    bool v1Released = false;
    const uint64_t v1 = PublishRaw("tex/a.png", v1Pixels, 64, 32, 3, [&] { v1Released = true; });
    CHECK(resolver.CreateIdentifier("MEMTEX:/tex/a.png") == "memtex:/tex/a.png");
    CHECK(resolver.CreateIdentifier("memtex:/tex/a.png", ArResolvedPath("scenes/shot.usda")) == "memtex:/tex/a.png");
    const ArResolvedPath r1 = resolver.Resolve("memtex:/tex/a.png");
    CHECK(r1.GetPathString() == "memtex:/tex/a.png");
    CHECK(resolver.GetExtension("memtex:/tex/a.png") == "memtex"); // raw memory: the memtex Hio plugin
    CHECK(resolver.GetExtension("memtex:/tex/a.png?v=" + std::to_string(v1)) == "memtex");
    const double t1 = resolver.GetModificationTimestamp("memtex:/tex/a.png", r1).GetTime();
    CHECK(t1 == static_cast<double>(v1));

    // Zero-copy: the asset buffer is the host pointer.
    std::shared_ptr<ArAsset> asset1 = resolver.OpenAsset(r1);
    CHECK(asset1 && asset1->GetBuffer().get() == reinterpret_cast<const char *>(v1Pixels.data()));
    CHECK(asset1->GetSize() == v1Pixels.size());
    CHECK(asset1->GetDetachedAsset()->GetBuffer().get() == asset1->GetBuffer().get());

    // A new version: same resolved path, newer timestamp, older asset still valid.
    auto v2Pixels = test::MakePattern(64, 32, 3, PixelType::UInt8, 2);
    const uint64_t v2 = PublishRaw("tex/a.png", v2Pixels, 64, 32, 3);
    const ArResolvedPath r2 = resolver.Resolve("memtex:/tex/a.png");
    CHECK(r2 == r1);
    CHECK(resolver.GetModificationTimestamp("memtex:/tex/a.png", r2).GetTime() == static_cast<double>(v2));
    CHECK(resolver.OpenAsset(r2)->GetBuffer().get() == reinterpret_cast<const char *>(v2Pixels.data()));
    const std::string pinned = "memtex:/tex/a.png?v=" + std::to_string(v1);
    CHECK(resolver.Resolve(pinned).GetPathString() == pinned); // v1 alive through asset1
    CHECK(!v1Released);
    auto buffer = asset1->GetBuffer();
    asset1.reset();
    CHECK(!v1Released); // the buffer alone keeps the version
    buffer.reset();
    CHECK(v1Released);
    CHECK(resolver.Resolve(pinned).empty());

    // remove() keeps the versions readers still hold resolvable by "?v=".
    auto rmPixels = test::MakePattern(8, 8, 3, PixelType::UInt8, 3);
    const uint64_t rmV = PublishRaw("tex/rm.png", rmPixels, 8, 8, 3);
    TexturePtr rmHeld = Registry::global().find("tex/rm.png");
    CHECK(Registry::global().remove("tex/rm.png"));
    CHECK(resolver.Resolve("memtex:/tex/rm.png").empty());
    const std::string rmPinned = "memtex:/tex/rm.png?v=" + std::to_string(rmV);
    CHECK(resolver.Resolve(rmPinned).GetPathString() == rmPinned);
    rmHeld.reset();
    CHECK(resolver.Resolve(rmPinned).empty());

    // Encoded bytes and ImageBuf sources.
    std::vector<std::byte> fakePng(100, std::byte{1});
    TextureDesc enc;
    enc.source = EncodedImage{fakePng.data(), fakePng.size(), "png"};
    // Not a decodable PNG: publishing must fail (the header is read).
    CHECK(Registry::global().publish("tex/bad.png", enc) == 0);
    auto ib = std::make_shared<OIIO::ImageBuf>(OIIO::ImageSpec(16, 16, 4, OIIO::TypeHalf));
    TextureDesc ibDesc;
    ibDesc.source = ImageBufImage{{ib}};
    Registry::global().publish("tex/ib.exr", ibDesc);
    // A source read into memory whose levels are converted: the asset serves
    // the level 0 read in the source type, sized for that type.
    TextureDesc readDesc;
    readDesc.source = std::shared_ptr<const ImageSource>(std::make_shared<ReadOnlyFloat>());
    readDesc.mips.mode = MipMode::FillMissing;
    readDesc.mips.levelType = PixelType::Half;
    CHECK(Registry::global().publish("tex/read.exr", std::move(readDesc)) != 0);
    auto readAsset = resolver.OpenAsset(resolver.Resolve("memtex:/tex/read.exr"));
    TexturePtr readTex = Registry::global().find("tex/read.exr");
    CHECK(readAsset && readTex && readAsset->GetSize() == 8 * 8 * 4 * sizeof(float));
    CHECK(readAsset && readTex && readTex->topLevel() &&
          readAsset->GetBuffer().get() == reinterpret_cast<const char *>(readTex->topLevel()->data));
    auto ibAsset = resolver.OpenAsset(resolver.Resolve("memtex:/tex/ib.exr"));
    CHECK(ibAsset && ibAsset->GetBuffer().get() == static_cast<const char *>(ib->localpixels()));

    // The default resolver still owns plain paths.
    const std::string self = std::filesystem::absolute(exe).string();
    CHECK(!resolver.Resolve(self).empty());
    CHECK(resolver.Resolve("definitely/not/here.png").empty());

    // A USD layer authoring the path: asset path resolution goes through Ar.
    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->ImportFromString(R"(#usda 1.0
def Shader "tex"
{
    asset inputs:file = @memtex:/tex/a.png@
}
)");
    UsdStageRefPtr stage = UsdStage::Open(layer);
    SdfAssetPath path;
    stage->GetPrimAtPath(SdfPath("/tex")).GetAttribute(TfToken("inputs:file")).Get(&path);
    CHECK(path.GetResolvedPath() == "memtex:/tex/a.png");
    std::printf("usd attribute: authored %s, resolved %s\n", path.GetAssetPath().c_str(),
                path.GetResolvedPath().c_str());
}

// Readers resolve and open while writers publish new versions.
void Threads()
{
    ArResolver &resolver = ArGetResolver();
    std::atomic<bool> stop = false;
    std::atomic<int> bad = 0, opened = 0;
    std::vector<std::thread> readers;
    for (int i = 0; i < 4; ++i)
        readers.emplace_back([&] {
            while (!stop) {
                auto resolved = resolver.Resolve("memtex:/stress.memtex");
                if (resolved.empty()) continue;
                auto asset = resolver.OpenAsset(resolved);
                if (!asset) continue;
                auto *mem = dynamic_cast<memtex::usd::Asset *>(asset.get());
                const char *buf = asset->GetBuffer().get();
                // Every byte of a version equals its tag.
                const char tag = buf[0];
                if (buf[asset->GetSize() - 1] != tag || !mem) ++bad;
                ++opened;
            }
        });
    for (int i = 1; i <= 400; ++i) {
        auto pixels = std::make_shared<std::vector<std::byte>>(32 * 32, std::byte(i & 0x7f));
        RawImage raw;
        raw.width = raw.height = 32;
        raw.channels = 1;
        raw.pixels = pixels->data();
        TextureDesc desc;
        desc.source = raw;
        desc.keepAlive = pixels;
        Registry::global().publish("stress.memtex", std::move(desc));
    }
    stop = true;
    for (auto &r : readers) r.join();
    CHECK(bad == 0);
    std::printf("threads: %d assets opened during 400 publishes, %d inconsistent\n", opened.load(), bad.load());
}

} // namespace

int main(int argc, char **argv)
{
    const std::string mode = argc > 1 ? argv[1] : "env";
    if (mode == "runtime" || mode == "late") {
        if (mode == "late") ArGetResolver().Resolve("x.usda");
        PlugRegistry::GetInstance().RegisterPlugins(argc > 2 ? argv[2] : ".");
        const bool has = HasMemScheme();
        std::printf("%s registration: \"mem\" scheme %s\n", mode.c_str(), has ? "available" : "missing");
        CHECK(has == (mode == "runtime"));
        if (mode == "late") return test::finish("test_ar_resolver late");
    }
    Basics(argv[0]);
    Threads();
    return test::finish(("test_ar_resolver " + mode).c_str());
}
