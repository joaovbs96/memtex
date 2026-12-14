// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// The other input kinds: encoded bytes, OpenImageIO ImageBufs and a custom
// ImageSource. Shown in docs/publishing.md.

#include <memtex/texture.h>

#include <OpenImageIO/imagebuf.h>
#include <OpenImageIO/imagebufalgo.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

namespace {

// A custom source: one level of 8x8 grey RGBA pixels it owns.
class MySource : public memtex::ImageSource {
public:
    MySource() : m_pixels(8 * 8 * 4, 128) {}
    bool describe(memtex::ImageInfo &info, std::string *) const override
    {
        info.width = info.height = 8;
        info.channels = 4;
        info.type = memtex::PixelType::UInt8;
        info.providedLevels = 1;
        return true;
    }
    std::optional<memtex::LevelView> view(int level) const override
    {
        if (level != 0) return std::nullopt;
        memtex::LevelView v;
        v.data = reinterpret_cast<const std::byte *>(m_pixels.data());
        v.width = v.height = 8;
        v.rowStride = 8 * 4;
        return v;
    }

private:
    std::vector<unsigned char> m_pixels;
};

// The bytes of a PNG file, as an application would hold them in memory.
std::vector<unsigned char> PngBytes()
{
    OIIO::ImageBuf image(OIIO::ImageSpec(16, 16, 4, OIIO::TypeDesc::UINT8));
    const float red[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    OIIO::ImageBufAlgo::fill(image, red);
    const std::string path = (std::filesystem::temp_directory_path() / "memtex_snippet_sources.png").string();
    image.write(path);
    std::vector<unsigned char> bytes;
    {
        std::ifstream file(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
    std::filesystem::remove(path);
    return bytes;
}

} // namespace

int main()
{
    memtex::Registry &registry = memtex::Registry::global();
    std::vector<unsigned char> bytes = PngBytes(); // stays alive while published
    auto level0 = std::make_shared<OIIO::ImageBuf>(OIIO::ImageSpec(16, 16, 4, OIIO::TypeDesc::UINT8));
    auto level1 = std::make_shared<OIIO::ImageBuf>(OIIO::ImageSpec(8, 8, 4, OIIO::TypeDesc::UINT8));

    // [doc]
    // An encoded image held in memory (a .tx with or without mips, a .png, ...).
    memtex::TextureDesc encoded;
    encoded.source = memtex::EncodedImage{bytes.data(), bytes.size(), "png"};
    registry.publish("encoded.png", std::move(encoded));

    // OpenImageIO ImageBufs, level 0 first (optionally more levels).
    memtex::TextureDesc buffers;
    buffers.source = memtex::ImageBufImage{{level0, level1}};
    registry.publish("buffers.png", std::move(buffers));

    // Anything else: implement memtex::ImageSource (describe, then view() for
    // levels in memory or read() for levels that must be produced).
    memtex::TextureDesc custom;
    custom.source = std::shared_ptr<const memtex::ImageSource>(std::make_shared<MySource>());
    registry.publish("custom.png", std::move(custom));
    // [/doc]

    int failures = 0;
    for (const char *name : {"encoded.png", "buffers.png", "custom.png"}) {
        memtex::TexturePtr texture = registry.find(name);
        const bool ok = texture && !texture->levels().empty();
        std::printf("%s: %s\n", name, ok ? "ok" : texture ? texture->buildError().c_str() : "not published");
        failures += ok ? 0 : 1;
    }
    for (const char *name : {"encoded.png", "buffers.png", "custom.png"}) registry.remove(name);
    return failures ? 1 : 0;
}
