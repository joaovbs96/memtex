// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Registry: versions, lifetime, mip modes, lazy/eager builds, concurrency.

#include "common.h"

#include "memtex/mips.h"
#include "memtex/version.h"

#include <tbb/task_arena.h>
#include <tbb/task_group.h>

#include <chrono>
#include <thread>

using namespace memtex;

namespace {

TextureDesc RawDesc(std::vector<std::byte> const &pixels, int w, int h, int c, PixelType t)
{
    RawImage raw;
    raw.width = w;
    raw.height = h;
    raw.channels = c;
    raw.type = t;
    raw.pixels = pixels.data();
    TextureDesc desc;
    desc.source = raw;
    return desc;
}

void Versions()
{
    Registry reg;
    auto a = test::MakePattern(8, 8, 3, PixelType::UInt8, 1);
    auto b = test::MakePattern(8, 8, 3, PixelType::UInt8, 2);
    bool releasedA = false;
    TextureDesc da = RawDesc(a, 8, 8, 3, PixelType::UInt8);
    da.onRelease = [&] { releasedA = true; };
    auto keep = std::make_shared<int>(7);
    std::weak_ptr<int> keepWeak = keep;
    da.keepAlive = keep;
    keep.reset();
    const uint64_t v1 = reg.publish("tex/a.png", std::move(da));
    CHECK(v1 != 0);
    TexturePtr held = reg.find("tex/a.png");
    CHECK(held && held->version() == v1);
    const uint64_t v2 = reg.publish("tex/a.png", RawDesc(b, 8, 8, 3, PixelType::UInt8));
    CHECK(v2 > v1);
    CHECK(reg.find("tex/a.png")->version() == v2);
    CHECK(reg.find("tex/a.png", v1) == held); // older version, still held
    CHECK(!releasedA);
    CHECK(!keepWeak.expired());
    held.reset();
    CHECK(releasedA);           // last reader gone
    CHECK(keepWeak.expired());  // host memory released
    CHECK(reg.find("tex/a.png", v1) == nullptr);
    CHECK(reg.remove("tex/a.png"));
    CHECK(reg.find("tex/a.png") == nullptr);
    CHECK(!reg.remove("tex/a.png"));
}

void RemoveKeepsHeldVersions()
{
    Registry reg;
    auto a = test::MakePattern(8, 8, 3, PixelType::UInt8, 1);
    const uint64_t v1 = reg.publish("rm/a.png", RawDesc(a, 8, 8, 3, PixelType::UInt8));
    TexturePtr held = reg.find("rm/a.png");
    CHECK(held && held->version() == v1);
    CHECK(reg.remove("rm/a.png"));
    CHECK(reg.find("rm/a.png") == nullptr);        // no current version
    CHECK(reg.find("rm/a.png", v1) == held);       // the pinned version stays
    CHECK(reg.list().empty());
    CHECK(!reg.remove("rm/a.png"));
    // Publishing the name again starts a new current version; the old one stays pinned.
    const uint64_t v2 = reg.publish("rm/a.png", RawDesc(a, 8, 8, 3, PixelType::UInt8));
    CHECK(reg.find("rm/a.png")->version() == v2);
    CHECK(reg.find("rm/a.png", v1) == held);
    CHECK(reg.remove("rm/a.png"));
    held.reset();
    CHECK(reg.find("rm/a.png", v1) == nullptr);
    CHECK(reg.find("rm/a.png", v2) == nullptr);    // nobody held v2
}

void Validation()
{
    Registry reg;
    auto p = test::MakePattern(8, 8, 3, PixelType::UInt8, 1);
    std::string error;
    auto bad = RawDesc(p, 0, 8, 3, PixelType::UInt8);
    CHECK(reg.publish("x", bad, &error) == 0 && !error.empty());
    auto stride = RawDesc(p, 8, 8, 3, PixelType::UInt8);
    std::get<RawImage>(stride.source).rowStride = 10;
    CHECK(reg.publish("x", stride) == 0);
    auto mips = RawDesc(p, 8, 8, 3, PixelType::UInt8);
    std::get<RawImage>(mips.source).mips.push_back({p.data(), 3, 4, 9, 0});
    CHECK(reg.publish("x", mips) == 0);
    CHECK(reg.publish("", RawDesc(p, 8, 8, 3, PixelType::UInt8)) == 0);
}

void Uris()
{
    auto a = ParseUri("memtex:/cam0.png");
    CHECK(a && a->name == "cam0.png" && a->version == 0);
    auto b = ParseUri("memtex:/dir/cam0.memtex?v=42");
    CHECK(b && b->name == "dir/cam0.memtex" && b->version == 42);
    CHECK(!ParseUri("memtex:/"));
    CHECK(!ParseUri("file:/x.png"));
    CHECK(!ParseUri("memtex:x.png"));
    CHECK(!ParseUri("memtex://x.png"));
    CHECK(!ParseUri("mem:/x.png"));
    CHECK(!ParseUri("memtex:/x?v=abc"));
    CHECK(MakeUri("a/b.png", 3) == "memtex:/a/b.png?v=3");

    // A memtex: name is complete: whatever precedes it is ignored.
    for (char const *path : {"memtex:/dir/a.png", "textures/memtex:/dir/a.png", "C:/lib/memtex:/dir/a.png",
                             "C:\\lib\\memtex:\\dir\\a.png", "./memtex:/dir/a.png", "MEMTEX:/dir/a.png"}) {
        auto p = ParseUriInPath(path);
        CHECK(p && p->name == "dir/a.png" && p->version == 0);
    }
    auto pinned = ParseUriInPath("textures\\memtex:/dir/a.png?v=5");
    CHECK(pinned && pinned->name == "dir/a.png" && pinned->version == 5);
    CHECK(!ParseUriInPath("textures/xmemtex:/a.png")); // not at a boundary
    CHECK(!ParseUriInPath("textures/a.png"));
    CHECK(!ParseUriInPath("textures/memtex:/"));
}

void Version()
{
    CHECK(MEMTEX_VERSION_MAJOR >= 0 && MEMTEX_VERSION_MINOR >= 0 && MEMTEX_VERSION_PATCH >= 0);
    const std::string expected = std::to_string(MEMTEX_VERSION_MAJOR) + "." + std::to_string(MEMTEX_VERSION_MINOR) +
                                 "." + std::to_string(MEMTEX_VERSION_PATCH);
    CHECK(std::string(MEMTEX_VERSION_STRING) == expected);
}

void RegistryId()
{
    Registry &global = Registry::global();
    CHECK(global.id() != 0);
    CHECK(global.id() == Registry::global().id());
    Registry other;
    CHECK(other.id() != 0 && other.id() != global.id());
}

void MipModes()
{
    Registry reg;
    auto l0 = test::MakePattern(16, 8, 4, PixelType::UInt8, 3);
    auto l1 = test::MakePattern(8, 4, 4, PixelType::UInt8, 4);
    auto desc = RawDesc(l0, 16, 8, 4, PixelType::UInt8);
    std::get<RawImage>(desc.source).mips.push_back({l1.data(), 8, 4, 32, 0});

    desc.mips.mode = MipMode::Off;
    reg.publish("p", desc);
    auto p = reg.find("p");
    CHECK(p->levelCount() == 2);
    CHECK(p->levels().size() == 2);
    CHECK(p->levels()[0].data == l0.data() && p->levels()[1].data == l1.data());

    desc.mips.mode = MipMode::FillMissing;
    reg.publish("g", desc);
    auto g = reg.find("g");
    CHECK(g->levelCount() == MipLevelCount(16, 8));
    auto gl = g->levels();
    CHECK(gl.size() == 5 && gl[0].data == l0.data() && gl[1].data == l1.data());
    CHECK(gl[4].width == 1 && gl[4].height == 1);

    desc.mips.mode = MipMode::Regenerate;
    reg.publish("r", desc);
    auto r = reg.find("r")->levels();
    CHECK(r.size() == 5 && r[0].data == l0.data() && r[1].data != l1.data());

    // Registry default applies when the descriptor inherits.
    MipOptions defaults;
    defaults.mode = MipMode::Off;
    reg.setDefaultMipOptions(defaults);
    desc.mips.mode = MipMode::Inherit;
    reg.publish("d", desc);
    CHECK(reg.find("d")->levelCount() == 2);
}

void ImageBufSource()
{
    Registry reg;
    auto l0 = std::make_shared<OIIO::ImageBuf>(OIIO::ImageSpec(32, 16, 3, OIIO::TypeFloat));
    auto l1 = std::make_shared<OIIO::ImageBuf>(OIIO::ImageSpec(16, 8, 3, OIIO::TypeFloat));
    TextureDesc desc;
    desc.source = ImageBufImage{{l0, l1}};
    desc.mips.mode = MipMode::FillMissing;
    CHECK(reg.publish("ib", desc) != 0);
    auto t = reg.find("ib");
    auto levels = t->levels();
    CHECK(levels.size() == static_cast<size_t>(MipLevelCount(32, 16)));
    CHECK(levels[0].data == l0->localpixels());
    CHECK(levels[1].data == l1->localpixels());
}

void LazyOnce()
{
    Registry reg;
    auto px = test::MakePattern(512, 512, 4, PixelType::Float, 5);
    auto desc = RawDesc(px, 512, 512, 4, PixelType::Float);
    desc.mips.mode = MipMode::FillMissing;
    desc.mips.filter = "lanczos3";
    reg.publish("lazy", desc);
    auto t = reg.find("lazy");
    CHECK(!t->levelsReady());
    ResetStats();
    std::vector<std::thread> threads;
    std::vector<const std::byte *> seen(16);
    for (int i = 0; i < 16; ++i)
        threads.emplace_back([&, i] { seen[i] = t->levels().back().data; });
    for (auto &th : threads) th.join();
    CHECK(GetStats().mipBuilds == 1);
    for (auto *p : seen) CHECK(p == seen[0]);
    CHECK(t->levelsReady());

    // Inside a host arena, from TBB tasks: waiters join the build.
    reg.publish("lazy", desc);
    auto t2 = reg.find("lazy");
    ResetStats();
    tbb::task_arena arena(3);
    arena.execute([&] {
        tbb::task_group g;
        for (int i = 0; i < 12; ++i) g.run([&] { t2->levels(); });
        g.wait();
    });
    CHECK(GetStats().mipBuilds == 1);
}

void Eager()
{
    Registry reg;
    auto px = test::MakePattern(256, 256, 3, PixelType::UInt8, 6);
    auto desc = RawDesc(px, 256, 256, 3, PixelType::UInt8);
    desc.mips.mode = MipMode::FillMissing;
    desc.mips.timing = BuildTiming::Eager;
    reg.publish("eager", desc);
    auto t = reg.find("eager");
    for (int i = 0; i < 500 && !t->levelsReady(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(t->levelsReady());
}

// Writers publish fresh buffers; readers must always see a version whose
// pixels and metadata belong together.
void ConcurrentPublish()
{
    Registry reg;
    std::atomic<bool> stop = false;
    std::atomic<int> bad = 0, reads = 0;
    auto writer = [&](int id) {
        for (int i = 1; i <= 300; ++i) {
            auto buffer = std::make_shared<std::vector<std::byte>>(16 * 16);
            std::fill(buffer->begin(), buffer->end(), std::byte(i & 0xff));
            RawImage raw;
            raw.width = raw.height = 16;
            raw.channels = 1;
            raw.pixels = buffer->data();
            TextureDesc d;
            d.source = raw;
            d.colorSpace = std::to_string(i & 0xff);
            d.keepAlive = buffer;
            d.mips.mode = MipMode::Off;
            reg.publish("n" + std::to_string(id % 2), std::move(d));
        }
    };
    auto reader = [&] {
        while (!stop) {
            for (int n = 0; n < 2; ++n) {
                auto t = reg.find("n" + std::to_string(n));
                if (!t) continue;
                const int tag = std::stoi(t->desc().colorSpace);
                auto v = t->topLevel();
                if (!v || static_cast<int>(v->data[255]) != tag) ++bad;
                ++reads;
            }
        }
    };
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) threads.emplace_back(reader);
    std::vector<std::thread> writers;
    for (int i = 0; i < 4; ++i) writers.emplace_back(writer, i);
    for (auto &w : writers) w.join();
    stop = true;
    for (auto &th : threads) th.join();
    CHECK(bad == 0);
    CHECK(reads > 0);
    std::printf("concurrency: %d reads, %d inconsistent\n", reads.load(), bad.load());
}

void Copies()
{
    Registry reg;
    auto px = test::MakePattern(300, 200, 4, PixelType::UInt8, 7);
    auto desc = RawDesc(px, 300, 200, 4, PixelType::UInt8);
    desc.mips.mode = MipMode::FillMissing;
    reg.publish("c", desc);
    ResetStats();
    auto levels = reg.find("c")->levels();
    Stats s = GetStats();
    // uint8 box chain: one float working copy of level 0, then per level one
    // float level + one quantised level. Level 0 itself is never copied.
    std::printf("u8 300x200x4 box chain: %zu levels, %llu copies, %llu bytes copied, %llu allocations, "
                "%llu bytes allocated (level 0 = %zu bytes)\n",
                levels.size(), (unsigned long long)s.copies, (unsigned long long)s.bytesCopied,
                (unsigned long long)s.allocations, (unsigned long long)s.bytesAllocated, px.size());
    CHECK(levels[0].data == px.data());
}

void ListenerExceptions()
{
    Registry reg;
    auto px = test::MakePattern(4, 4, 3, PixelType::UInt8, 1);
    int before = 0, after = 0;
    const int a = reg.addListener([&](std::string const &, uint64_t) { ++before; });
    const int b = reg.addListener([](std::string const &, uint64_t) { throw std::runtime_error("boom"); });
    const int c = reg.addListener([](std::string const &, uint64_t) { throw 42; });
    const int d = reg.addListener([&](std::string const &, uint64_t) { ++after; });

    const uint64_t v = reg.publish("l/a", RawDesc(px, 4, 4, 3, PixelType::UInt8));
    CHECK(v != 0);
    CHECK(reg.find("l/a") && reg.find("l/a")->version() == v);
    CHECK(before == 1 && after == 1);
    CHECK(reg.remove("l/a"));
    CHECK(!reg.find("l/a"));
    CHECK(before == 2 && after == 2);
    for (int id : {a, b, c, d}) reg.removeListener(id);
}

void ListenerReentry()
{
    Registry reg;
    auto px = test::MakePattern(4, 4, 3, PixelType::UInt8, 1);
    std::vector<std::string> seen;
    int mirrored = 0;
    int lid = 0;
    lid = reg.addListener([&](std::string const &name, uint64_t version) {
        seen.push_back(name);
        if (name == "r/src" && version) {
            // find, publish (which notifies this listener again), list,
            // addListener and removeListener from inside a notification.
            CHECK(reg.find(name) != nullptr);
            reg.publish("r/mirror", RawDesc(px, 4, 4, 3, PixelType::UInt8));
            CHECK(!reg.list().empty());
            const int extra = reg.addListener([&](std::string const &, uint64_t) { ++mirrored; });
            reg.removeListener(extra);
        }
    });
    CHECK(reg.publish("r/src", RawDesc(px, 4, 4, 3, PixelType::UInt8)) != 0);
    CHECK(reg.find("r/mirror") != nullptr);
    CHECK(seen.size() == 2 && seen[0] == "r/src" && seen[1] == "r/mirror");
    CHECK(mirrored == 0);
    reg.removeListener(lid);
}

} // namespace

int main()
{
    Versions();
    RemoveKeepsHeldVersions();
    Validation();
    Uris();
    RegistryId();
    Version();
    MipModes();
    ImageBufSource();
    LazyOnce();
    Eager();
    ConcurrentPublish();
    Copies();
    ListenerExceptions();
    ListenerReentry();
    return test::finish("test_registry");
}
