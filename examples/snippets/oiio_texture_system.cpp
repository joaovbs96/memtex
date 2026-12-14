// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Samples a published texture through an OpenImageIO TextureSystem, without
// copying it into the cache. Shown in docs/publishing.md.

#include "common_pixels.h"

#include <cstdio>

// [doc]
#include <memtex/oiio_cache.h>
#include <OpenImageIO/texture.h>

bool Sample(std::shared_ptr<OIIO::ImageCache> const &imageCache, float s, float t, float result[4])
{
    auto textureSystem = OIIO::TextureSystem::create(false, imageCache);
    memtex::oiio::CacheBinding binding(imageCache);
    memtex::TexturePtr texture = memtex::Registry::global().find("cam0.png");
    OIIO::ustring name = binding.bind(texture); // "memtex@v<n>:/cam0.png": one name per version
    OIIO::TextureOpt options;
    bool ok = textureSystem->texture(name, options, s, t, 0, 0, 0, 0, 4, result);
    binding.unbind(texture); // once no lookup uses the name any more
    return ok;
}
// [/doc]

int main()
{
    if (!snippets::PublishSolid("cam0.png", 32, 32, 255)) return 1;
    float result[4] = {};
    const bool ok = Sample(OIIO::ImageCache::create(false), 0.5f, 0.5f, result);
    std::printf("sampled %.3f %.3f %.3f %.3f\n", result[0], result[1], result[2], result[3]);
    return ok && result[0] > 0.99f && result[3] > 0.99f ? 0 : 1;
}
