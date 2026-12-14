// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Loads a published texture through a MaterialX ImageHandler, outside USD.
// Shown in docs/materialx.md.

#include "common_pixels.h"

#include <cstdio>

// [doc]
#include <memtex/materialx/image_loader.h>

MaterialX::ImagePtr LoadCam0()
{
    auto handler = MaterialX::ImageHandler::create(memtex::materialx::ImageLoader::create());
    return handler->acquireImage("memtex:/cam0.png");
}
// [/doc]

int main()
{
    if (!snippets::PublishSolid("cam0.png", 16, 8, 255)) return 1;
    MaterialX::ImagePtr image = LoadCam0();
    const bool ok = image && image->getWidth() == 16 && image->getHeight() == 8;
    std::printf("loaded: %s\n", ok ? "16x8" : "failed");
    return ok ? 0 : 1;
}
