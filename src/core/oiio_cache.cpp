// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#include "memtex/oiio_cache.h"

#include "memory.h"

#include <OpenImageIO/filesystem.h>
#include <OpenImageIO/imageio.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace memtex::oiio {
namespace {

std::atomic<uint64_t> g_fallbackReads{0};

struct BandTile {
    const std::byte *data = nullptr;
    bool copied = false;
};

struct LevelLayout {
    OIIO::ImageSpec spec;
    LevelView view;      // the level as tiles see it (may be an owned tight copy)
    std::vector<BandTile> bands;
};

struct Entry {
    uint64_t id = 0;
    TexturePtr texture;
    OIIO::ustring name;
    std::vector<LevelLayout> levels;
    std::vector<std::shared_ptr<std::byte>> owned;
    std::unique_ptr<OIIO::Filesystem::IOMemReader> proxy;
};

// Live binding entries by id. The cache keeps the configuration it was given
// for a file for as long as it knows the name, so the stub receives an id, not
// a pointer: a name reopened after its entry is gone fails cleanly.
std::mutex g_liveMutex;
std::unordered_map<uint64_t, std::weak_ptr<Entry>> g_live;
std::atomic<uint64_t> g_nextEntry{1};

std::shared_ptr<Entry> FindLive(uint64_t id)
{
    std::lock_guard lock(g_liveMutex);
    auto it = g_live.find(id);
    return it == g_live.end() ? nullptr : it->second.lock();
}

// The ImageInput the cache opens for a bound raw texture. Specs come from the
// layout; tiles are normally already in the cache (added with copy = false), so
// read_native_tile only runs after an eviction.
class StubInput final : public OIIO::ImageInput {
public:
    const char *format_name() const override { return "memtex"; }
    bool open(const std::string &, OIIO::ImageSpec &) override
    {
        errorfmt("memtex textures open only through a CacheBinding");
        return false;
    }
    bool open(const std::string &name, OIIO::ImageSpec &newspec, const OIIO::ImageSpec &config) override
    {
        const OIIO::ParamValue *p = config.find_attribute("memtex:entry", OIIO::TypeDesc::UINT64);
        if (!p) return open(name, newspec);
        m_entry = FindLive(*static_cast<const uint64_t *>(p->data()));
        if (!m_entry) {
            errorfmt("{} is no longer bound", name);
            return false;
        }
        if (!seek_subimage(0, 0)) return false;
        newspec = m_spec;
        return true;
    }
    int current_subimage() const override { return 0; }
    int current_miplevel() const override { return m_mip; }
    bool seek_subimage(int subimage, int miplevel) override
    {
        if (!m_entry || subimage != 0 || miplevel < 0 || miplevel >= static_cast<int>(m_entry->levels.size()))
            return false;
        m_mip = miplevel;
        m_spec = m_entry->levels[miplevel].spec;
        return true;
    }
    bool read_native_scanline(int, int, int, int, void *) override { return false; }
    bool read_native_tile(int subimage, int miplevel, int x, int y, int, void *data) override
    {
        if (!seek_subimage(subimage, miplevel)) return false;
        LevelLayout const &layout = m_entry->levels[miplevel];
        const size_t pixelBytes = m_entry->texture->levelPixelBytes();
        const size_t tileRowBytes = static_cast<size_t>(layout.spec.tile_width) * pixelBytes;
        const int rows = std::min(layout.spec.tile_height, layout.view.height - y);
        auto *out = static_cast<std::byte *>(data);
        std::memset(out, 0, tileRowBytes * layout.spec.tile_height);
        const size_t rowBytes = static_cast<size_t>(layout.view.width - x) * pixelBytes;
        for (int r = 0; r < rows; ++r)
            std::memcpy(out + r * tileRowBytes,
                        layout.view.data + static_cast<int64_t>(y + r) * layout.view.rowStride + x * pixelBytes,
                        std::min(rowBytes, tileRowBytes));
        ++g_fallbackReads;
        CountCopy(tileRowBytes * rows);
        return true;
    }
    bool close() override { return true; }

private:
    std::shared_ptr<Entry> m_entry; // alive while the cache reads through it
    int m_mip = 0;
};

OIIO::ImageInput *CreateStub() { return new StubInput(); }

} // namespace

struct CacheBinding::Impl {
    std::shared_ptr<OIIO::ImageCache> cache;
    std::mutex mutex;
    std::unordered_map<const Texture *, std::shared_ptr<Entry>> entries;
    // Binds per version: a version bound again after an unbind gets a new
    // cache name, since the cache keeps the first configuration of a name.
    std::unordered_map<uint64_t, int> binds;
};

CacheBinding::CacheBinding(std::shared_ptr<OIIO::ImageCache> cache) : m_impl(std::make_unique<Impl>())
{
    m_impl->cache = std::move(cache);
}

CacheBinding::~CacheBinding()
{
    for (auto &[key, entry] : m_impl->entries) {
        m_impl->cache->invalidate(entry->name, true);
        std::lock_guard lock(g_liveMutex);
        g_live.erase(entry->id);
    }
}

uint64_t CacheBinding::FallbackTileReads() { return g_fallbackReads.load(); }

OIIO::ustring CacheBinding::CacheName(Texture const &texture)
{
    // The version sits before the path so the extension stays last.
    return OIIO::ustring("memtex@v" + std::to_string(texture.version()) + ":/" + texture.name());
}

namespace {

bool BindEncoded(OIIO::ImageCache &cache, Entry &entry, BindStats &stats, std::string *error)
{
    auto bytes = entry.texture->encoded();
    entry.proxy = std::make_unique<OIIO::Filesystem::IOMemReader>(bytes.data(), bytes.size());
    OIIO::ImageSpec config;
    OIIO::Filesystem::IOProxy *proxy = entry.proxy.get();
    config.attribute("oiio:ioproxy", OIIO::TypeDesc::PTR, &proxy);
    if (!cache.add_file(entry.name, nullptr, &config)) {
        if (error) *error = cache.geterror();
        return false;
    }
    stats.viaIOProxy = true;
    stats.levels = entry.texture->info().providedLevels;
    return true;
}

bool BindRaw(OIIO::ImageCache &cache, Entry &entry, BindOptions const &options, BindStats &stats,
             std::string *error)
{
    Texture const &texture = *entry.texture;
    auto levels = texture.levels();
    if (levels.empty()) {
        if (error) *error = "texture has no levels";
        return false;
    }
    const OIIO::TypeDesc type = ToTypeDesc(texture.levelType());
    const size_t chainPixelBytes = texture.levelPixelBytes();
    for (size_t m = 0; m < levels.size(); ++m) {
        LevelLayout layout;
        layout.view = levels[m];
        if (layout.view.rowStride % static_cast<int64_t>(chainPixelBytes) != 0) {
            // A stride that is not a whole number of pixels cannot be a tile
            // width: one tight copy of the level.
            const int64_t stride = static_cast<int64_t>(layout.view.width * chainPixelBytes);
            auto memory = detail::AllocateAligned(static_cast<size_t>(stride) * layout.view.height);
            for (int y = 0; y < layout.view.height; ++y)
                std::memcpy(memory.get() + y * stride, layout.view.data + y * layout.view.rowStride, stride);
            CountCopy(static_cast<size_t>(stride) * layout.view.height);
            stats.copiedBytes += static_cast<size_t>(stride) * layout.view.height;
            layout.view = {memory.get(), layout.view.width, layout.view.height, stride, detail::kTailPadding};
            entry.owned.push_back(std::move(memory));
        }
        OIIO::ImageSpec &spec = layout.spec;
        spec = OIIO::ImageSpec(layout.view.width, layout.view.height, texture.info().channels, type);
        spec.tile_width = static_cast<int>(layout.view.rowStride / static_cast<int64_t>(chainPixelBytes));
        spec.tile_height = std::clamp(options.bandRows, 1, std::max(layout.view.height, 1));
        spec.tile_depth = 1;
        if (m == 0) {
            spec.attribute("textureformat", "Plain Texture");
            if (!texture.levelColorSpace().empty()) spec.attribute("oiio:ColorSpace", texture.levelColorSpace());
        }
        const int64_t tileBytes = layout.view.rowStride * spec.tile_height;
        for (int y = 0; y < layout.view.height; y += spec.tile_height) {
            BandTile band{layout.view.data + y * layout.view.rowStride, false};
            const bool last = y + spec.tile_height >= layout.view.height;
            if (last && layout.view.tailPadding < detail::kTailPadding) {
                // Vector loads may read a little past the last texel: give the
                // last band its own padded copy.
                const int rows = layout.view.height - y;
                auto memory = detail::AllocateAligned(static_cast<size_t>(tileBytes));
                const size_t bytes = static_cast<size_t>(layout.view.rowStride) * (rows - 1) +
                                     static_cast<size_t>(layout.view.width) * chainPixelBytes;
                std::memcpy(memory.get(), band.data, bytes);
                CountCopy(bytes);
                stats.copiedBytes += bytes;
                ++stats.copiedTiles;
                band = {memory.get(), true};
                entry.owned.push_back(std::move(memory));
            } else {
                ++stats.zeroCopyTiles;
            }
            layout.bands.push_back(band);
        }
        entry.levels.push_back(std::move(layout));
    }
    stats.levels = static_cast<int>(entry.levels.size());

    OIIO::ImageSpec config;
    config.attribute("memtex:entry", OIIO::TypeDesc::UINT64, &entry.id);
    if (!cache.add_file(entry.name, CreateStub, &config)) {
        if (error) *error = "add_file: " + cache.geterror();
        return false;
    }
    for (size_t m = 0; m < entry.levels.size(); ++m) {
        LevelLayout const &layout = entry.levels[m];
        for (size_t b = 0; b < layout.bands.size(); ++b) {
            const int y = static_cast<int>(b) * layout.spec.tile_height;
            if (!cache.add_tile(entry.name, 0, static_cast<int>(m), 0, y, 0, 0, -1, type, layout.bands[b].data,
                                OIIO::AutoStride, layout.view.rowStride, OIIO::AutoStride, false)) {
                if (error) *error = "add_tile: " + cache.geterror();
                return false;
            }
        }
    }
    return true;
}

} // namespace

OIIO::ustring CacheBinding::bind(TexturePtr const &texture, BindOptions const &options, BindStats *stats,
                                 std::string *error)
{
    // Encoded sources whose mips are used as provided, unconverted, go to the
    // cache as they are; anything else is decoded or generated and bound as
    // raw levels.
    const MipMode mode = texture->mipOptions().mode;
    const bool encodedAsIs =
        !texture->encoded().empty() &&
        (mode == MipMode::Off || (mode == MipMode::FillMissing &&
                                  texture->info().providedLevels == texture->levelCount() &&
                                  !texture->convertsTopLevel()));
    // The levels are built before the lock: the build runs TBB tasks, and a
    // thread waiting in it may run another task that binds.
    if (!encodedAsIs) texture->levels();

    std::lock_guard lock(m_impl->mutex);
    if (auto it = m_impl->entries.find(texture.get()); it != m_impl->entries.end()) return it->second->name;
    auto entry = std::make_shared<Entry>();
    entry->id = g_nextEntry.fetch_add(1);
    entry->texture = texture;
    const int previousBinds = m_impl->binds[texture->version()]++;
    entry->name = previousBinds == 0
                      ? CacheName(*texture)
                      : OIIO::ustring("memtex@v" + std::to_string(texture->version()) + "." +
                                      std::to_string(previousBinds) + ":/" + texture->name());
    {
        std::lock_guard liveLock(g_liveMutex);
        g_live.emplace(entry->id, entry);
    }
    BindStats local;
    const bool ok = encodedAsIs ? BindEncoded(*m_impl->cache, *entry, local, error)
                                : BindRaw(*m_impl->cache, *entry, options, local, error);
    if (stats) *stats = local;
    if (!ok) {
        m_impl->cache->invalidate(entry->name, true);
        std::lock_guard liveLock(g_liveMutex);
        g_live.erase(entry->id);
        return {};
    }
    OIIO::ustring name = entry->name;
    m_impl->entries.emplace(texture.get(), std::move(entry));
    return name;
}

void CacheBinding::unbind(TexturePtr const &texture)
{
    std::shared_ptr<Entry> entry;
    {
        std::lock_guard lock(m_impl->mutex);
        auto it = m_impl->entries.find(texture.get());
        if (it == m_impl->entries.end()) return;
        entry = std::move(it->second);
        m_impl->entries.erase(it);
    }
    {
        std::lock_guard lock(g_liveMutex);
        g_live.erase(entry->id);
    }
    m_impl->cache->invalidate(entry->name, true);
}

} // namespace memtex::oiio
