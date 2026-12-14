// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// HioImage on "memtex:" paths, as Storm uses it (no rendering): plugin selection
// by the resolver's extension, pixel reads with stride, flip and a smaller
// target, mip > 0 behaviour, pinned versions, and encoded bytes read by Hio's
// own readers through Ar.

#include "common.h"

#include "memtex/mips.h"
#include "memtex/usd/asset.h"

#include <OpenImageIO/filesystem.h>
#include <OpenImageIO/imageio.h>

#include <pxr/base/tf/type.h>
#include <pxr/imaging/hio/image.h>
#include <pxr/usd/ar/resolver.h>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace memtex;

namespace {

std::string TypeName(HioImageSharedPtr const &image)
{
    if (!image) return "(none)";
    HioImage const &ref = *image;
    return TfType::Find(typeid(ref)).GetTypeName();
}

using Bytes = std::shared_ptr<std::vector<std::byte>>;
Bytes Share(std::vector<std::byte> v) { return std::make_shared<std::vector<std::byte>>(std::move(v)); }

uint64_t Publish(std::string const &name, Bytes const &bytes, int w, int h, int c, PixelType t, int64_t stride,
                 MipMode mode, std::string colorSpace = {})
{
    const void *pixels = bytes->data();
    RawImage raw;
    raw.width = w;
    raw.height = h;
    raw.channels = c;
    raw.type = t;
    raw.pixels = pixels;
    raw.rowStride = stride;
    TextureDesc desc;
    desc.source = raw;
    desc.colorSpace = std::move(colorSpace);
    desc.keepAlive = bytes;
    desc.mips.mode = mode;
    return Registry::global().publish(name, std::move(desc));
}

void ReadsRaw()
{
    struct Case {
        PixelType type;
        int channels;
        HioFormat format;
    } const cases[] = {{PixelType::UInt8, 3, HioFormatUNorm8Vec3srgb},
                       {PixelType::UInt16, 1, HioFormatUInt16},
                       {PixelType::Half, 4, HioFormatFloat16Vec4},
                       {PixelType::Float, 2, HioFormatFloat32Vec2}};
    for (auto const &c : cases) {
        const int w = 37, h = 21;
        const size_t px = PixelTypeSize(c.type) * c.channels;
        const int64_t stride = static_cast<int64_t>(w * px + 2 * px); // two pixels of row padding
        auto shared = Share(test::MakePattern(w, h, c.channels, c.type, 3, stride));
        auto const &pixels = *shared;
        const std::string name = "hio/" + std::to_string(int(c.type)) + "_" + std::to_string(c.channels) + ".memtex";
        Publish(name, shared, w, h, c.channels, c.type, stride, MipMode::Off, "srgb_texture");
        const std::string path = "memtex:/" + name;
        CHECK(HioImage::IsSupportedImageFile(path));
        HioImageSharedPtr image = HioImage::OpenForReading(path);
        CHECK_MSG(image, "cannot open %s", path.c_str());
        if (!image) continue;
        CHECK(TypeName(image) == "HioMemtex_Image");
        CHECK(image->GetWidth() == w && image->GetHeight() == h);
        CHECK_MSG(image->GetFormat() == c.format, "%s: format %d", path.c_str(), int(image->GetFormat()));
        CHECK(image->GetNumMipLevels() == 1);
        // Full read, top to bottom.
        std::vector<std::byte> out(w * h * px);
        HioImage::StorageSpec spec;
        spec.width = w;
        spec.height = h;
        spec.depth = 1;
        spec.format = image->GetFormat();
        spec.data = out.data();
        CHECK(image->Read(spec));
        bool same = true;
        for (int y = 0; y < h; ++y) same &= !std::memcmp(out.data() + y * w * px, pixels.data() + y * stride, w * px);
        CHECK(same);
        // Flipped.
        spec.flipped = true;
        CHECK(image->Read(spec));
        same = true;
        for (int y = 0; y < h; ++y)
            same &= !std::memcmp(out.data() + (h - 1 - y) * w * px, pixels.data() + y * stride, w * px);
        CHECK(same);
        // A smaller target (texture memory budget): nearest samples.
        std::vector<std::byte> small(18 * 10 * px);
        HioImage::StorageSpec s2 = spec;
        s2.flipped = false;
        s2.width = 18;
        s2.height = 10;
        s2.data = small.data();
        CHECK(image->Read(s2));
        CHECK(!std::memcmp(small.data() + (1 * 18 + 1) * px, pixels.data() + 2 * stride + 2 * px, px));
        // Only level 0 exists: mip 1 must fail, so Storm builds mips itself.
        CHECK(!HioImage::OpenForReading(path, 0, 1, HioImage::Auto, true));
    }
    // Raw colour space "raw": no sRGB format.
    auto img = HioImage::OpenForReading("memtex:/hio/0_3.memtex", 0, 0, HioImage::Raw);
    CHECK(img && img->GetFormat() == HioFormatUNorm8Vec3 && !img->IsColorSpaceSRGB());
}

void Mips()
{
    const int w = 64, h = 48;
    auto shared = Share(test::MakePattern(w, h, 4, PixelType::UInt8, 4));
    Publish("hio/mips.png", shared, w, h, 4, PixelType::UInt8, 0, MipMode::FillMissing);
    // The name says .png but the memory is raw: the resolver reports "memtex".
    CHECK(ArGetResolver().GetExtension("memtex:/hio/mips.png") == "memtex");
    auto texture = Registry::global().find("hio/mips.png");
    CHECK(!texture->levelsReady());
    HioImageSharedPtr l0 = HioImage::OpenForReading("memtex:/hio/mips.png");
    CHECK(l0 && TypeName(l0) == "HioMemtex_Image");
    CHECK(!texture->levelsReady()); // level 0 needs no build
    const int count = MipLevelCount(w, h);
    CHECK(l0->GetNumMipLevels() == count);
    for (int m = 1; m < count; ++m) {
        auto lm = HioImage::OpenForReading("memtex:/hio/mips.png", 0, m);
        CHECK_MSG(lm, "mip %d", m);
        if (!lm) continue;
        auto levels = texture->levels();
        CHECK(lm->GetWidth() == levels[m].width && lm->GetHeight() == levels[m].height);
        std::vector<std::byte> out(levels[m].width * levels[m].height * 4);
        HioImage::StorageSpec spec;
        spec.width = lm->GetWidth();
        spec.height = lm->GetHeight();
        spec.depth = 1;
        spec.format = lm->GetFormat();
        spec.data = out.data();
        CHECK(lm->Read(spec));
        CHECK(!std::memcmp(out.data(), levels[m].data, out.size()));
    }
    CHECK(texture->levelsReady());
    CHECK(!HioImage::OpenForReading("memtex:/hio/mips.png", 0, count, HioImage::Auto, true));

    // Levels converted from sRGB to linear are reported as linear data, at
    // every mip.
    auto srgb = Share(test::MakePattern(16, 16, 4, PixelType::UInt8, 5));
    {
        RawImage raw;
        raw.width = raw.height = 16;
        raw.channels = 4;
        raw.pixels = srgb->data();
        TextureDesc desc;
        desc.source = raw;
        desc.colorSpace = "srgb_texture";
        desc.keepAlive = srgb;
        desc.mips.mode = MipMode::FillMissing;
        desc.mips.convertFrom = "sRGB";
        desc.mips.convertTo = "linear";
        CHECK(Registry::global().publish("hio/converted.png", std::move(desc)) != 0);
    }
    for (int m : {0, 1}) {
        auto image = HioImage::OpenForReading("memtex:/hio/converted.png", 0, m);
        CHECK_MSG(image && image->GetFormat() == HioFormatUNorm8Vec4, "converted mip %d: format %d", m,
                  image ? int(image->GetFormat()) : -1);
    }
}

void PinnedVersions()
{
    auto a = Share(std::vector<std::byte>(8 * 8, std::byte{10}));
    auto b = Share(std::vector<std::byte>(8 * 8, std::byte{20}));
    const uint64_t va = Publish("hio/cam0.memtex", a, 8, 8, 1, PixelType::UInt8, 0, MipMode::Off);
    auto holdA = Registry::global().find("hio/cam0.memtex");
    Publish("hio/cam0.memtex", b, 8, 8, 1, PixelType::UInt8, 0, MipMode::Off);
    const std::string pinned = "memtex:/hio/cam0.memtex?v=" + std::to_string(va);
    CHECK(ArGetResolver().GetExtension(pinned) == "memtex");
    auto readFirst = [](std::string const &path) {
        auto img = HioImage::OpenForReading(path);
        if (!img) return -1;
        std::vector<std::byte> out(64);
        HioImage::StorageSpec spec;
        spec.width = spec.height = 8;
        spec.depth = 1;
        spec.format = img->GetFormat();
        spec.data = out.data();
        img->Read(spec);
        return static_cast<int>(out[0]);
    };
    CHECK(readFirst(pinned) == 10);
    CHECK(readFirst("memtex:/hio/cam0.memtex") == 20);
}

// Encoded bytes keep their extension and go to Hio's own readers through Ar.
void Encoded()
{
    auto pixels = test::MakePattern(40, 30, 3, PixelType::UInt8, 5);
    std::vector<unsigned char> file;
    {
        OIIO::Filesystem::IOVecOutput out(file);
        auto writer = OIIO::ImageOutput::create("png");
        writer->set_ioproxy(&out);
        writer->open("memory.png", OIIO::ImageSpec(40, 30, 3, OIIO::TypeUInt8));
        writer->write_image(OIIO::TypeUInt8, pixels.data());
        writer->close();
    }
    TextureDesc desc;
    desc.source = EncodedImage{file.data(), file.size(), ""};
    CHECK(Registry::global().publish("hio/enc.png", desc) != 0);
    CHECK(ArGetResolver().GetExtension("memtex:/hio/enc.png") == "png");
    auto img = HioImage::OpenForReading("memtex:/hio/enc.png");
    CHECK(img);
    std::printf("encoded png on memtex: read by %s\n", TypeName(img).c_str());
    if (img) {
        std::vector<std::byte> out(40 * 30 * 3);
        HioImage::StorageSpec spec;
        spec.width = 40;
        spec.height = 30;
        spec.depth = 1;
        spec.format = img->GetFormat();
        spec.data = out.data();
        CHECK(img->Read(spec));
        CHECK(!std::memcmp(out.data(), pixels.data(), out.size()));
    }
    img.reset();
    Registry::global().remove("hio/enc.png");
    // Which encoded formats Hio reads depends on how OpenUSD was built.
    std::printf("Hio supports .tx: %s, .exr: %s\n", HioImage::IsSupportedImageFile("memtex:/x.tx") ? "yes" : "no",
                HioImage::IsSupportedImageFile("memtex:/x.exr") ? "yes" : "no");
}

} // namespace

int main()
{
    ReadsRaw();
    Mips();
    PinnedVersions();
    Encoded();
    return test::finish("test_hio_plugin");
}
