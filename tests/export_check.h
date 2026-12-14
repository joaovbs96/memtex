// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// Helpers of the export tests: publish a pattern and compare it with a file.

#include "common.h"

#include "memtex/texture.h"

#include <OpenImageIO/imagebuf.h>
#include <OpenImageIO/imageio.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace test {

struct Pub {
    std::shared_ptr<std::vector<std::byte>> pixels;
    int w = 0, h = 0, c = 0;
    memtex::PixelType type = memtex::PixelType::UInt8;
};

inline Pub PublishPattern(memtex::Registry &registry, std::string const &name, int w, int h, int c,
                          memtex::PixelType type, uint32_t seed, std::string colorSpace = {})
{
    Pub p;
    p.pixels = std::make_shared<std::vector<std::byte>>(MakePattern(w, h, c, type, seed));
    p.w = w;
    p.h = h;
    p.c = c;
    p.type = type;
    memtex::RawImage raw;
    raw.width = w;
    raw.height = h;
    raw.channels = c;
    raw.type = type;
    raw.pixels = p.pixels->data();
    memtex::TextureDesc desc;
    desc.source = raw;
    desc.colorSpace = std::move(colorSpace);
    desc.keepAlive = p.pixels;
    std::string error;
    CHECK_MSG(registry.publish(name, std::move(desc), &error) != 0, "%s", error.c_str());
    return p;
}

// Level 0 of a file, read as the published type: the same pixels (exactly for
// the lossless formats).
inline bool SameAsFile(std::filesystem::path const &file, Pub const &p)
{
    // Straight alpha is read as stored (readers premultiply it by default).
    OIIO::ImageSpec config;
    config.attribute("oiio:UnassociatedAlpha", 1);
    OIIO::ImageBuf buf(file.string(), 0, 0, nullptr, &config);
    if (!buf.read(0, 0, true)) return false;
    if (buf.spec().width != p.w || buf.spec().height != p.h || buf.spec().nchannels != p.c) return false;
    std::vector<std::byte> out(p.pixels->size());
    if (!buf.get_pixels(buf.roi(), memtex::ToTypeDesc(p.type), out.data())) return false;
    return out == *p.pixels;
}

} // namespace test
