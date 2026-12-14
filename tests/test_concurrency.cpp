// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Concurrent updates and lookups: writers publish new versions of a few names
// while readers look them up, build their mip chains (lazily, joining each
// other), bind them to OpenImageIO caches and sample them, and (with USD)
// open them through Ar and Hio. Every version is a uniform image whose value
// is its tag (also stored in the colour space string), and box mips of a
// uniform image keep the value, so any torn or mixed read shows up as a
// level, lookup or asset whose value does not match the version's tag.
//
// argv[1]: iterations (default 1); every iteration uses fresh names.

#include "common.h"

#include "memtex/oiio_cache.h"

#include <OpenImageIO/texture.h>

#ifdef MEMTEX_TEST_USD
#include "memtex/usd/asset.h"
#include <pxr/imaging/hio/image.h>
#include <pxr/usd/ar/resolver.h>
PXR_NAMESPACE_USING_DIRECTIVE
#endif

#include <atomic>
#include <chrono>
#include <random>
#include <thread>

using namespace memtex;

namespace {

constexpr int kNames = 3;
constexpr int kWriters = 3;
constexpr int kPublishes = 150; // per writer
constexpr int kSize = 64;

struct Counters {
    std::atomic<int> bad{0}, levelReads{0}, lookups{0}, assets{0}, released{0}, notified{0}, published{0};
};

// Writers keep publishing until every kind of reader has had enough turns
// (bounded in time), so the readers overlap many updates.
bool EnoughReads(Counters const &n)
{
#ifdef MEMTEX_TEST_USD
    const bool assets = n.assets >= 300;
#else
    const bool assets = true;
#endif
    return n.levelReads >= 3000 && n.lookups >= 1000 && assets;
}

int TagOf(Texture const &t) { return std::stoi(t.desc().colorSpace); }

bool LevelsMatch(Texture const &t, int tag)
{
    auto levels = t.levels();
    if (static_cast<int>(levels.size()) != MipLevelCount(kSize, kSize)) return false;
    for (LevelView const &l : levels) {
        const size_t bytes = static_cast<size_t>(l.width) * 4;
        for (int y = 0; y < l.height; ++y)
            for (size_t i = 0; i < bytes; ++i)
                if (static_cast<int>(l.data[y * l.rowStride + i]) != tag) return false;
    }
    return true;
}

void Iteration(int iteration, Counters &n)
{
    Registry &reg = Registry::global();
    const std::string prefix = "stress" + std::to_string(iteration) + "/n";
    std::atomic<bool> stop = false;
    const int listener = reg.addListener([&](std::string const &name, uint64_t version) {
        if (name.rfind(prefix, 0) == 0 && version) ++n.notified;
    });

    auto writer = [&](int id) {
        std::mt19937 rng(id * 7 + iteration);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (int i = 0; i < kPublishes || (!EnoughReads(n) && std::chrono::steady_clock::now() < deadline); ++i) {
            const int tag = 1 + (id * kPublishes + i) % 250;
            PixelBuffer buf = AllocatePixels(kSize, kSize, 4, PixelType::UInt8);
            std::memset(buf.data(), tag, buf.bytes);
            RawImage raw;
            raw.width = raw.height = kSize;
            raw.channels = 4;
            raw.pixels = buf.data();
            raw.rowStride = buf.rowStride;
            raw.tailPadding = buf.tailPadding;
            TextureDesc d;
            d.source = raw;
            d.colorSpace = std::to_string(tag);
            d.keepAlive = buf.memory;
            d.mips.mode = MipMode::FillMissing;
            // Some versions build at once on the registry's arena, the
            // others when a reader first asks.
            d.mips.timing = (rng() & 3) == 0 ? BuildTiming::Eager : BuildTiming::Lazy;
            d.onRelease = [&n] { ++n.released; };
            reg.publish(prefix + std::to_string(rng() % kNames), std::move(d));
            ++n.published;
        }
    };

    auto levelReader = [&](int id) {
        std::mt19937 rng(100 + id);
        while (!stop) {
            TexturePtr t = reg.find(prefix + std::to_string(rng() % kNames));
            if (!t) continue;
            if (!LevelsMatch(*t, TagOf(*t))) ++n.bad;
            ++n.levelReads;
        }
    };

    // One shared binding (concurrent binds of the same version share one
    // entry) and per-thread bindings that bind, sample and unbind.
    auto sharedCache = OIIO::ImageCache::create(false);
    auto sharedTs = OIIO::TextureSystem::create(false, sharedCache);
    oiio::CacheBinding shared(sharedCache);
    auto sampler = [&](int id) {
        std::mt19937 rng(200 + id);
        auto cache = OIIO::ImageCache::create(false);
        auto ts = OIIO::TextureSystem::create(false, cache);
        oiio::CacheBinding own(cache);
        while (!stop) {
            TexturePtr t = reg.find(prefix + std::to_string(rng() % kNames));
            if (!t) continue;
            const float expected = TagOf(*t) / 255.0f;
            const bool useShared = rng() & 1;
            OIIO::ustring name = useShared ? shared.bind(t) : own.bind(t);
            OIIO::TextureSystem &system = useShared ? *sharedTs : *ts;
            float rgba[4] = {};
            OIIO::TextureOpt opt;
            const float d = (rng() & 1) ? 0.0f : 0.25f; // level 0 or a generated level
            if (!system.texture(name, opt, 0.4f, 0.6f, d, 0, 0, d, 4, rgba)) ++n.bad;
            for (float v : rgba)
                if (std::fabs(v - expected) > 1e-6f) ++n.bad;
            if (!useShared) own.unbind(t);
            ++n.lookups;
        }
    };

#ifdef MEMTEX_TEST_USD
    auto assetReader = [&](int id) {
        std::mt19937 rng(300 + id);
        ArResolver &resolver = ArGetResolver();
        while (!stop) {
            const std::string name = prefix + std::to_string(rng() % kNames);
            TexturePtr t = reg.find(name);
            if (!t) continue;
            // The pinned URI of a version this thread holds always opens to
            // that version; the plain URI opens to some consistent version.
            const std::string path = (rng() & 1) ? t->uri() : MakeUri(name);
            HioImageSharedPtr image = HioImage::OpenForReading(path, 0, (rng() & 1) ? 0 : 2, HioImage::Raw);
            std::shared_ptr<ArAsset> asset = resolver.OpenAsset(resolver.Resolve(path));
            if (!image || !asset) {
                ++n.bad;
                continue;
            }
            std::vector<std::byte> out(static_cast<size_t>(image->GetWidth()) * image->GetHeight() * 4);
            HioImage::StorageSpec spec;
            spec.width = image->GetWidth();
            spec.height = image->GetHeight();
            spec.depth = 1;
            spec.format = image->GetFormat();
            spec.data = out.data();
            if (!image->Read(spec)) ++n.bad;
            const int first = static_cast<int>(out.front());
            for (std::byte b : out)
                if (static_cast<int>(b) != first) ++n.bad;
            if (path == t->uri() && first != TagOf(*t)) ++n.bad;
            const char *buf = asset->GetBuffer().get();
            if (static_cast<unsigned char>(buf[0]) != static_cast<unsigned char>(buf[asset->GetSize() - 1])) ++n.bad;
            ++n.assets;
        }
    };
#endif

    std::vector<std::thread> readers;
    for (int i = 0; i < 4; ++i) readers.emplace_back(levelReader, i);
    for (int i = 0; i < 3; ++i) readers.emplace_back(sampler, i);
#ifdef MEMTEX_TEST_USD
    for (int i = 0; i < 2; ++i) readers.emplace_back(assetReader, i);
#endif
    std::vector<std::thread> writers;
    for (int i = 0; i < kWriters; ++i) writers.emplace_back(writer, i);
    for (auto &w : writers) w.join();
    stop = true;
    for (auto &r : readers) r.join();
    reg.removeListener(listener);
    for (TexturePtr const &t : reg.list())
        if (t->name().rfind(prefix, 0) == 0) shared.unbind(t);
    for (int i = 0; i < kNames; ++i) reg.remove(prefix + std::to_string(i));
}

} // namespace

int main(int argc, char **argv)
{
    const int iterations = argc > 1 ? std::max(1, std::atoi(argv[1])) : 1;
    for (int it = 0; it < iterations; ++it) {
        Counters n;
        Iteration(it, n);
        const int publishes = n.published;
        std::printf("iteration %d: %d publishes, %d chain reads, %d lookups, %d Hio/Ar reads, %d inconsistent, "
                    "%d released\n",
                    it, publishes, n.levelReads.load(), n.lookups.load(), n.assets.load(), n.bad.load(),
                    n.released.load());
        CHECK(n.bad == 0);
        CHECK(EnoughReads(n));
        CHECK(n.notified == publishes);
        // Every version released exactly once, nothing left alive (eager
        // builds may still hold a version for a moment).
        for (int i = 0; i < 500 && n.released < publishes; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK_MSG(n.released == publishes, "%d of %d versions released", n.released.load(), publishes);
    }
    return test::finish("test_concurrency");
}
