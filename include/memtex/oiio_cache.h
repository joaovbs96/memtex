// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// Feeds published textures to an OpenImageIO ImageCache / TextureSystem
// without copying the pixels.
//
// Raw and ImageBuf sources: ImageCache::add_file with a stub ImageInput, then
// add_tile(copy = false) for every tile. Tiles span whole rows (tile width =
// row stride / pixel size), so each tile is a contiguous slice of the host
// buffer and any row stride that is a whole number of pixels stays zero-copy.
// Encoded sources: the bytes go to the cache through an in-memory IOProxy and
// tiles are decoded into the cache on demand.

#include "memtex/texture.h"

#include <OpenImageIO/imagecache.h>
#include <OpenImageIO/ustring.h>

namespace memtex::oiio {

struct BindOptions {
    int bandRows = 64; // tile height of the row-band tiles
};

struct BindStats {
    int levels = 0;
    int zeroCopyTiles = 0;
    int copiedTiles = 0;     // edge bands without enough tail padding, odd strides
    size_t copiedBytes = 0;
    bool viaIOProxy = false; // encoded bytes decoded by the cache
};

class MEMTEX_API CacheBinding {
public:
    explicit CacheBinding(std::shared_ptr<OIIO::ImageCache> cache);
    ~CacheBinding();
    CacheBinding(CacheBinding const &) = delete;
    CacheBinding &operator=(CacheBinding const &) = delete;

    // The cache name of this exact version, bound on first use (concurrent
    // callers get the same name). Thread-safe. Empty on failure (see *error).
    // The name is CacheName(texture), or a fresh name when the version is
    // bound again after an unbind.
    OIIO::ustring bind(TexturePtr const &texture, BindOptions const &options = {}, BindStats *stats = nullptr,
                       std::string *error = nullptr);
    // Drops the version's tiles from the cache and releases it. Call only once
    // no lookup uses the name any more: zero-copy tiles point into the
    // version's memory.
    void unbind(TexturePtr const &texture);

    // "memtex@v<version>:/<name>" (the version first, so the extension stays last).
    static OIIO::ustring CacheName(Texture const &texture);
    // Tiles the stub ImageInput served by copying (only after the cache evicted
    // a zero-copy tile).
    static uint64_t FallbackTileReads();

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace memtex::oiio
