// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Publishes raw pixels and finds them again. Shown in docs/publishing.md.
// [doc]
#include <memtex/texture.h>

#include <cstring>
#include <iostream>

int main()
{
    const int w = 64, h = 64;
    // Page-aligned memory with tail padding: every consumer's zero-copy path.
    memtex::PixelBuffer buf = memtex::AllocatePixels(w, h, 4, memtex::PixelType::UInt8);
    std::memset(buf.data(), 0xFF, buf.bytes); // never written again once published

    memtex::RawImage raw;
    raw.width = w;
    raw.height = h;
    raw.channels = 4;
    raw.type = memtex::PixelType::UInt8;
    raw.pixels = buf.data();
    raw.rowStride = buf.rowStride;
    raw.tailPadding = buf.tailPadding;

    memtex::TextureDesc desc;
    desc.source = raw;
    desc.colorSpace = "srgb_texture";
    desc.keepAlive = buf.memory;            // released with the last reader
    desc.mips.mode = memtex::MipMode::FillMissing;

    std::string error;
    uint64_t version = memtex::Registry::global().publish("hello.png", std::move(desc), &error);
    if (!version) { std::cerr << error << "\n"; return 1; }

    memtex::TexturePtr texture = memtex::Registry::global().find("hello.png");
    std::cout << texture->uri() << " " << texture->info().width << "x" << texture->info().height << "\n";
}
// [/doc]
