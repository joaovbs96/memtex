// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Setup shared by the documentation snippets: publishes a small RGBA texture.
#pragma once

#include <memtex/texture.h>

#include <cstring>
#include <string>

namespace snippets {

// A descriptor for a w x h RGBA uint8 texture filled with `value`.
inline memtex::TextureDesc SolidDesc(int w, int h, unsigned char value)
{
    memtex::PixelBuffer buf = memtex::AllocatePixels(w, h, 4, memtex::PixelType::UInt8);
    std::memset(buf.data(), value, buf.bytes);
    memtex::RawImage raw;
    raw.width = w;
    raw.height = h;
    raw.channels = 4;
    raw.pixels = buf.data();
    raw.rowStride = buf.rowStride;
    raw.tailPadding = buf.tailPadding;
    memtex::TextureDesc desc;
    desc.source = raw;
    desc.colorSpace = "srgb_texture";
    desc.keepAlive = buf.memory;
    return desc;
}

inline uint64_t PublishSolid(std::string const &name, int w, int h, unsigned char value)
{
    return memtex::Registry::global().publish(name, SolidDesc(w, h, value));
}

} // namespace snippets
