// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// OpenImageIO ImageCache fed with add_tile(copy = false): pointer identity of
// the cached tiles, strides, edge bands, one tile per level, cache limits and
// eviction.

#include "common.h"

#include "memtex/oiio_cache.h"

#include <OpenImageIO/imagebuf.h>
#include <OpenImageIO/texture.h>

#include <filesystem>

using namespace memtex;

namespace {

const void *TilePointer(OIIO::ImageCache &cache, OIIO::ustring name, int mip, int x, int y)
{
    OIIO::ImageCache::Tile *tile = cache.get_tile(name, 0, mip, x, y, 0);
    if (!tile) return nullptr;
    OIIO::TypeDesc format;
    const void *p = cache.tile_pixels(tile, format);
    cache.release_tile(tile);
    return p;
}

int64_t CacheMemory(OIIO::ImageCache &cache)
{
    int64_t mem = 0;
    cache.getattribute("stat:cache_memory_used", OIIO::TypeInt64, &mem);
    return mem;
}

TexturePtr Publish(Registry &reg, std::string const &name, const void *pixels, int w, int h, int c, PixelType t,
                   int64_t stride, size_t tail, MipMode mode = MipMode::FillMissing)
{
    RawImage raw;
    raw.width = w;
    raw.height = h;
    raw.channels = c;
    raw.type = t;
    raw.pixels = pixels;
    raw.rowStride = stride;
    raw.tailPadding = tail;
    TextureDesc desc;
    desc.source = raw;
    desc.mips.mode = mode;
    reg.publish(name, desc);
    return reg.find(name);
}

std::vector<float> Lookups(OIIO::TextureSystem &ts, OIIO::ustring name, int channels)
{
    std::vector<float> out;
    float r[4];
    const float derivs[] = {0.0f, 0.002f, 0.02f, 0.2f};
    for (float d : derivs)
        for (int j = 0; j < 17; ++j)
            for (int i = 0; i < 17; ++i) {
                OIIO::TextureOpt opt;
                opt.swrap = opt.twrap = OIIO::TextureOpt::WrapPeriodic;
                ts.texture(name, opt, (i + 0.3f) / 17.0f, (j + 0.7f) / 17.0f, d, 0, 0, d * 1.7f, channels, r);
                out.insert(out.end(), r, r + channels);
            }
    return out;
}

struct Fixture {
    std::shared_ptr<OIIO::ImageCache> cache = OIIO::ImageCache::create(false);
    std::shared_ptr<OIIO::TextureSystem> ts = OIIO::TextureSystem::create(false, cache);
    oiio::CacheBinding binding{cache};
};

void Tight()
{
    Registry reg;
    Fixture f;
    const int w = 300, h = 200, c = 4;
    PixelBuffer buf = AllocatePixels(w, h, c, PixelType::UInt8);
    auto pattern = test::MakePattern(w, h, c, PixelType::UInt8, 11);
    std::memcpy(buf.data(), pattern.data(), pattern.size());
    auto tex = Publish(reg, "tight.memtex", buf.data(), w, h, c, PixelType::UInt8, buf.rowStride, buf.tailPadding);
    oiio::BindStats stats;
    std::string error;
    auto name = f.binding.bind(tex, {}, &stats, &error);
    CHECK_MSG(!name.empty(), "%s", error.c_str());
    CHECK(stats.copiedTiles == 0 && stats.copiedBytes == 0);
    CHECK(TilePointer(*f.cache, name, 0, 0, 0) == buf.data());
    CHECK(TilePointer(*f.cache, name, 0, 0, 192) == buf.data() + 192 * buf.rowStride); // last (partial) band
    CHECK(TilePointer(*f.cache, name, 0, 299, 130) == buf.data() + 128 * buf.rowStride);
    auto levels = tex->levels();
    CHECK(TilePointer(*f.cache, name, 1, 0, 0) == levels[1].data);
    CHECK(TilePointer(*f.cache, name, static_cast<int>(levels.size()) - 1, 0, 0) == levels.back().data);
    auto values = Lookups(*f.ts, name, c);
    CHECK(CacheMemory(*f.cache) == 0);
    std::printf("tight u8 300x200x4: %d levels, %d zero-copy tiles, %d copied, cache tile memory %lld bytes\n",
                stats.levels, stats.zeroCopyTiles, stats.copiedTiles, (long long)CacheMemory(*f.cache));
    std::printf("  stub fallback tile reads so far: %llu\n", (unsigned long long)oiio::CacheBinding::FallbackTileReads());
    CHECK(oiio::CacheBinding::FallbackTileReads() == 0);
}

void Strides()
{
    Registry reg;
    Fixture f;
    const int w = 301, h = 177, c = 3;
    auto tight = test::MakePattern(w, h, c, PixelType::UInt8, 12);
    // Stride padded by 3 pixels: a whole number of pixels, still zero-copy.
    const int64_t padded = (w + 3) * c;
    std::vector<std::byte> strided(padded * h + 64);
    for (int y = 0; y < h; ++y) std::memcpy(strided.data() + y * padded, tight.data() + y * w * c, w * c);
    // Stride rounded to 4 bytes: not a whole number of RGB pixels.
    const int64_t odd = (w * c + 3) / 4 * 4;
    std::vector<std::byte> oddRows(odd * h + 64);
    for (int y = 0; y < h; ++y) std::memcpy(oddRows.data() + y * odd, tight.data() + y * w * c, w * c);

    auto texTight = Publish(reg, "a.memtex", tight.data(), w, h, c, PixelType::UInt8, 0, 0);
    auto texStrided = Publish(reg, "b.memtex", strided.data(), w, h, c, PixelType::UInt8, padded, 64);
    auto texOdd = Publish(reg, "c.memtex", oddRows.data(), w, h, c, PixelType::UInt8, odd, 64);
    oiio::BindStats sTight, sStrided, sOdd;
    auto nTight = f.binding.bind(texTight, {}, &sTight);
    auto nStrided = f.binding.bind(texStrided, {}, &sStrided);
    auto nOdd = f.binding.bind(texOdd, {}, &sOdd);
    CHECK(sStrided.copiedBytes == 0);
    CHECK(TilePointer(*f.cache, nStrided, 0, 0, 64) == strided.data() + 64 * padded);
    // A host buffer without tail padding: only the last band of level 0 is copied.
    CHECK(sTight.copiedTiles == 1);
    CHECK(sOdd.copiedBytes >= static_cast<size_t>(w * c * h));
    auto a = Lookups(*f.ts, nTight, c), b = Lookups(*f.ts, nStrided, c), d = Lookups(*f.ts, nOdd, c);
    CHECK(a == b);
    CHECK(a == d);
    std::printf("strided u8 301x177x3: padded stride %lld -> %d zero-copy tiles, 0 bytes copied; "
                "4-byte rows (%lld) -> %zu bytes copied; no tail padding -> %d band copied (%zu bytes)\n",
                (long long)padded, sStrided.zeroCopyTiles, (long long)odd, sOdd.copiedBytes, sTight.copiedTiles,
                sTight.copiedBytes);
}

void OneTilePerLevel()
{
    Registry reg;
    Fixture f;
    const int w = 513, h = 257, c = 1;
    PixelBuffer buf = AllocatePixels(w, h, c, PixelType::Float);
    auto pattern = test::MakePattern(w, h, c, PixelType::Float, 13);
    std::memcpy(buf.data(), pattern.data(), pattern.size());
    auto tex = Publish(reg, "one.memtex", buf.data(), w, h, c, PixelType::Float, buf.rowStride, buf.tailPadding);
    oiio::BindOptions whole;
    whole.bandRows = 1 << 20;
    oiio::BindStats stats;
    auto name = f.binding.bind(tex, whole, &stats);
    CHECK(stats.zeroCopyTiles == stats.levels && stats.copiedTiles == 0);
    CHECK(TilePointer(*f.cache, name, 0, 400, 250) == buf.data());

    // Same pixels as 64-row bands: identical lookups.
    Registry reg2;
    auto tex2 = Publish(reg2, "bands.memtex", buf.data(), w, h, c, PixelType::Float, buf.rowStride, buf.tailPadding);
    auto name2 = f.binding.bind(tex2);
    CHECK(Lookups(*f.ts, name, c) == Lookups(*f.ts, name2, c));

    // A band height below 1 is taken as 1 row (it used to never finish).
    Registry reg3;
    auto tex3 = Publish(reg3, "rows.memtex", buf.data(), w, h, c, PixelType::Float, buf.rowStride, buf.tailPadding);
    oiio::BindOptions none;
    none.bandRows = 0;
    auto name3 = f.binding.bind(tex3, none);
    CHECK(!name3.empty() && Lookups(*f.ts, name, c) == Lookups(*f.ts, name3, c));
    std::printf("one tile per level, float 513x257x1: %d tiles, all zero-copy\n", stats.zeroCopyTiles);
}

// Zero-copy tiles cost no cache memory, but the cache can still evict them
// when other files push it over its limit; the stub then copies on re-read.
void Eviction(std::string const &dataDir)
{
    std::filesystem::create_directories(dataDir);
    const std::string bigFile = dataDir + "/big.tif";
    {
        OIIO::ImageSpec spec(2048, 2048, 4, OIIO::TypeUInt8);
        spec.tile_width = spec.tile_height = 64;
        OIIO::ImageBuf big(spec);
        auto pattern = test::MakePattern(2048, 2048, 4, PixelType::UInt8, 14);
        big.set_pixels(big.roi(), OIIO::TypeUInt8, pattern.data());
        CHECK(big.write(bigFile));
    }
    Registry reg;
    Fixture f;
    f.cache->attribute("max_memory_MB", 2.0f);
    float maxMB = 0;
    f.cache->getattribute("max_memory_MB", OIIO::TypeFloat, &maxMB);
    const int w = 256, h = 256, c = 4;
    PixelBuffer buf = AllocatePixels(w, h, c, PixelType::UInt8);
    auto pattern = test::MakePattern(w, h, c, PixelType::UInt8, 15);
    std::memcpy(buf.data(), pattern.data(), pattern.size());
    auto tex = Publish(reg, "evict.memtex", buf.data(), w, h, c, PixelType::UInt8, buf.rowStride, buf.tailPadding);
    auto name = f.binding.bind(tex);
    auto before = Lookups(*f.ts, name, c);
    const uint64_t readsBefore = oiio::CacheBinding::FallbackTileReads();
    // Fill the cache with tiles of a file texture.
    float r[4];
    const OIIO::ustring bigName(bigFile);
    for (int j = 0; j < 64; ++j)
        for (int i = 0; i < 64; ++i) {
            OIIO::TextureOpt opt;
            f.ts->texture(bigName, opt, (i + 0.5f) / 64, (j + 0.5f) / 64, 0, 0, 0, 0, 4, r);
        }
    auto after = Lookups(*f.ts, name, c);
    const uint64_t fallback = oiio::CacheBinding::FallbackTileReads() - readsBefore;
    const bool stillZeroCopy = TilePointer(*f.cache, name, 0, 0, 0) == buf.data();
    CHECK(before == after);
    std::printf("eviction: max_memory_MB=%.1f (asked 2), cache tile memory %lld bytes after the file texture; "
                "%llu tiles of the memory texture re-read through the stub (copies); level 0 band 0 %s\n",
                maxMB, (long long)CacheMemory(*f.cache), (unsigned long long)fallback,
                stillZeroCopy ? "still zero-copy" : "now a cache-owned copy");
}

// Input kind (c): an ImageBuf with local pixels is bound in place.
void ImageBufSource()
{
    Registry reg;
    Fixture f;
    auto buf = std::make_shared<OIIO::ImageBuf>(OIIO::ImageSpec(200, 150, 3, OIIO::TypeHalf));
    TextureDesc desc;
    desc.source = ImageBufImage{{buf}};
    desc.mips.mode = MipMode::FillMissing;
    reg.publish("ib.memtex", desc);
    oiio::BindStats stats;
    auto name = f.binding.bind(reg.find("ib.memtex"), {}, &stats);
    // An owned ImageBuf has no tail padding guarantee: its last band is copied.
    CHECK(TilePointer(*f.cache, name, 0, 0, 0) == buf->localpixels());
    CHECK(stats.copiedTiles == 1);
    std::printf("ImageBuf half 200x150x3: %d zero-copy tiles, %d copied (last band of level 0)\n",
                stats.zeroCopyTiles, stats.copiedTiles);
}

} // namespace

// UDIM sets through OpenImageIO: a version's cache name carries the version
// ("memtex@v<n>:/name"), so two tiles never share a "<UDIM>" template, and a
// host picks the tile and binds each one itself.
void UdimTiles()
{
    Registry reg;
    Fixture f;
    const int w = 32, h = 32, c = 3;
    auto a = test::MakePattern(w, h, c, PixelType::UInt8, 31);
    auto b = test::MakePattern(w, h, c, PixelType::UInt8, 32);
    auto tex1 = Publish(reg, "udim.1001.png", a.data(), w, h, c, PixelType::UInt8, 0, 0);
    auto tex2 = Publish(reg, "udim.1002.png", b.data(), w, h, c, PixelType::UInt8, 0, 0);
    std::string error;
    auto n1 = f.binding.bind(tex1, {}, nullptr, &error);
    auto n2 = f.binding.bind(tex2, {}, nullptr, &error);
    CHECK(!n1.empty() && !n2.empty());
    // Each bound tile reads on its own.
    float r1[3] = {}, r2[3] = {};
    OIIO::TextureOpt opt;
    CHECK(f.ts->texture(n1, opt, 0.5f, 0.5f, 0, 0, 0, 0, c, r1));
    CHECK(f.ts->texture(n2, opt, 0.5f, 0.5f, 0, 0, 0, 0, c, r2));
    CHECK(r1[0] != r2[0] || r1[1] != r2[1] || r1[2] != r2[2]);
    // The template over the cache names: tile 1002 is not found.
    const std::string t1 = n1.string(), t2 = n2.string();
    const size_t pos = t1.find("1001");
    CHECK(pos != std::string::npos);
    const std::string tmpl = t1.substr(0, pos) + "<UDIM>" + t1.substr(pos + 4);
    float r[3] = {};
    const bool second = f.ts->texture(OIIO::ustring(tmpl), opt, 1.5f, 0.5f, 0, 0, 0, 0, c, r);
    std::printf("UDIM template over version-qualified cache names: tile 1002 lookup %s (names %s, %s)\n",
                second ? "succeeds" : "fails", t1.c_str(), t2.c_str());
    CHECK_MSG(!second, "a UDIM template over cache names now resolves: document it and support it");
}

int main(int argc, char **argv)
{
    const std::string dataDir = argc > 1 ? argv[1] : ".";
    Tight();
    Strides();
    OneTilePerLevel();
    ImageBufSource();
    Eviction(dataDir);
    UdimTiles();
    return test::finish("test_oiio_zero_copy");
}
