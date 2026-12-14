// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Publishes raw pixels under a name and prints the versioned URI.
// [doc]
#include <memtex/texture.h>

#include <iostream>
#include <memory>
#include <vector>

int main()
{
    auto pixels = std::make_shared<std::vector<unsigned char>>(64 * 64 * 4, 255);

    memtex::RawImage raw;
    raw.width = raw.height = 64;
    raw.channels = 4;
    raw.type = memtex::PixelType::UInt8;
    raw.pixels = pixels->data();            // not copied: keepAlive owns it

    memtex::TextureDesc desc;
    desc.source = raw;
    desc.colorSpace = "srgb_texture";
    desc.keepAlive = pixels;

    std::string error;
    uint64_t version = memtex::Registry::global().publish("hello.png", std::move(desc), &error);
    if (!version) { std::cerr << error << "\n"; return 1; }
    std::cout << memtex::MakeUri("hello.png", version) << "\n";   // memtex:/hello.png?v=1
}
// [/doc]
