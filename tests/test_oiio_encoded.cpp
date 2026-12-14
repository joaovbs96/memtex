// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Input kind (b): an encoded .tx held in memory, read by the ImageCache through
// an IOMemReader, and encoded images without mips decoded once and given
// generated levels.

#include "cases.h"
#include "common.h"

#include "memtex/oiio_cache.h"

#include <OpenImageIO/filesystem.h>
#include <OpenImageIO/imageio.h>
#include <OpenImageIO/texture.h>

#include <fstream>
#include <iterator>

using namespace memtex;

namespace {

std::vector<std::byte> ReadFile(std::string const &path)
{
    std::ifstream f(path, std::ios::binary);
    std::vector<char> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<std::byte> out(data.size());
    std::memcpy(out.data(), data.data(), data.size());
    return out;
}

int64_t CacheMemory(OIIO::ImageCache &cache)
{
    int64_t mem = 0;
    cache.getattribute("stat:cache_memory_used", OIIO::TypeInt64, &mem);
    return mem;
}

int CompareLookups(OIIO::TextureSystem &ts, OIIO::ustring a, OIIO::ustring b, int channels)
{
    int bad = 0;
    float ra[4], rb[4];
    const float derivs[] = {0.0f, 0.003f, 0.03f, 0.3f};
    for (float d : derivs)
        for (int j = 0; j < 19; ++j)
            for (int i = 0; i < 19; ++i) {
                OIIO::TextureOpt opt;
                opt.swrap = opt.twrap = OIIO::TextureOpt::WrapPeriodic;
                const float s = (i + 0.4f) / 19, t = (j + 0.2f) / 19;
                const bool okA = ts.texture(a, opt, s, t, d, 0, 0, d, channels, ra);
                const bool okB = ts.texture(b, opt, s, t, d, 0, 0, d, channels, rb);
                if (!okA || !okB || !test::SameLookup(ra, rb, channels)) ++bad;
            }
    return bad;
}

// A tiled TIFF of the case's pattern without mip levels, written to memory.
std::vector<std::byte> EncodeUnmipped(test::MipCase const &c)
{
    auto pixels = test::MakePattern(c.width, c.height, c.channels, c.type, test::CaseSeed(c));
    OIIO::ImageSpec spec(c.width, c.height, c.channels, ToTypeDesc(c.type));
    spec.tile_width = spec.tile_height = 64;
    std::vector<unsigned char> file;
    OIIO::Filesystem::IOVecOutput out(file);
    auto writer = OIIO::ImageOutput::create("tiff");
    writer->set_ioproxy(&out);
    writer->open("memory.tif", spec);
    writer->write_image(ToTypeDesc(c.type), pixels.data());
    writer->close();
    std::vector<std::byte> bytes(file.size());
    std::memcpy(bytes.data(), file.data(), file.size());
    return bytes;
}

void Case(std::string const &refDir, test::MipCase const &c)
{
    const std::string refPath = refDir + "/" + c.id + ".tx";
    auto bytes = ReadFile(refPath);
    CHECK_MSG(!bytes.empty(), "missing %s", refPath.c_str());
    if (bytes.empty()) return;

    Registry reg;
    TextureDesc desc;
    desc.source = EncodedImage{bytes.data(), bytes.size(), ""};
    std::string error;
    CHECK_MSG(reg.publish(std::string("enc/") + c.id + ".tx", desc, &error) != 0, "%s", error.c_str());
    auto tex = reg.find(std::string("enc/") + c.id + ".tx");
    if (!tex) return;
    CHECK(tex->info().providedLevels == tex->levelCount());

    auto cache = OIIO::ImageCache::create(false);
    auto ts = OIIO::TextureSystem::create(false, cache);
    oiio::CacheBinding binding(cache);
    oiio::BindStats stats;
    auto name = binding.bind(tex, {}, &stats, &error);
    CHECK_MSG(!name.empty(), "%s", error.c_str());
    CHECK(stats.viaIOProxy);
    const int bad = CompareLookups(*ts, OIIO::ustring(refPath), name, c.channels);
    CHECK(bad == 0);
    // Both the file and the in-memory copy have their tiles decoded into the
    // cache; the in-memory one adds no file read but the same decode.
    std::printf("%s: in-memory tx via IOMemReader: %d levels, lookups differing from the file: %d, encoded %zu "
                "bytes, cache tile memory for file+memory %lld bytes\n",
                c.id, stats.levels, bad, bytes.size(), (long long)CacheMemory(*cache));

    // The same full chain with a colour conversion: bound from the converted
    // levels, not the encoded bytes, and tagged with the converted space.
    TextureDesc converted = desc;
    converted.colorSpace = "srgb_texture";
    converted.mips.mode = MipMode::FillMissing;
    converted.mips.convertFrom = "sRGB";
    converted.mips.convertTo = "linear";
    CHECK_MSG(reg.publish("enc/converted.tx", converted, &error) != 0, "%s", error.c_str());
    auto convertedTex = reg.find("enc/converted.tx");
    CHECK(convertedTex && convertedTex->levelColorSpace() == "linear");
    if (convertedTex) {
        oiio::BindStats convertedStats;
        auto convertedName = binding.bind(convertedTex, {}, &convertedStats, &error);
        CHECK_MSG(!convertedName.empty(), "%s", error.c_str());
        CHECK(!convertedStats.viaIOProxy);
        OIIO::ustring space;
        CHECK(!convertedName.empty() &&
              ts->get_texture_info(convertedName, 0, OIIO::ustring("oiio:ColorSpace"), OIIO::TypeString, &space) &&
              space == "linear");
    }

    // The same pattern encoded without mips: decoded once, levels generated,
    // bound zero-copy from the decoded memory. Equal to make_texture's file.
    auto flat = EncodeUnmipped(c);
    TextureDesc flatDesc;
    flatDesc.source = EncodedImage{flat.data(), flat.size(), "tif"};
    flatDesc.mips.mode = MipMode::FillMissing;
    reg.publish("flat.tif", flatDesc);
    auto flatTex = reg.find("flat.tif");
    CHECK(flatTex->info().providedLevels == 1);
    ResetStats();
    oiio::BindStats flatStats;
    auto flatName = binding.bind(flatTex, {}, &flatStats, &error);
    CHECK_MSG(!flatName.empty(), "%s", error.c_str());
    CHECK(!flatStats.viaIOProxy && flatStats.copiedTiles == 0);
    const int flatBad = CompareLookups(*ts, OIIO::ustring(refPath), flatName, c.channels);
    CHECK(flatBad == 0);
    Stats s = GetStats();
    std::printf("%s: unmipped TIFF in memory, decoded once + generated chain: lookups differing from make_texture: "
                "%d; %llu copies / %llu bytes (decode + chain)\n",
                c.id, flatBad, (unsigned long long)s.copies, (unsigned long long)s.bytesCopied);
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    Case(argv[1], test::kMipCases[1]); // box_u8_301x177_c3
    Case(argv[1], test::kMipCases[8]); // box_f32_97x255_c4
    return test::finish("test_oiio_encoded");
}
