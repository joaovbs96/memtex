// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Compares the generated mip chains with make_texture's (written by
// memtex_maketx_reference): every level byte for byte, and TextureSystem
// lookups on the in-memory binding against lookups on the .tx file.

#include "cases.h"
#include "common.h"

#include "memtex/mips.h"
#include "memtex/oiio_cache.h"

#include <OpenImageIO/filter.h>
#include <OpenImageIO/imagebufalgo.h>
#include <OpenImageIO/texture.h>

#include <filesystem>

using namespace memtex;

namespace {

struct CaseResult {
    int levels = 0;
    size_t mismatchedBytes = 0;
    int lookups = 0;
    int lookupMismatches = 0;
    float maxLookupDiff = 0;
};

bool CompareLevels(test::MipCase const &c, Texture const &tex, std::string const &refPath, CaseResult &result)
{
    auto in = OIIO::ImageInput::open(refPath);
    CHECK_MSG(in != nullptr, "%s: cannot open %s", c.id, refPath.c_str());
    if (!in) return false;
    auto levels = tex.levels();
    int refLevels = 0;
    while (in->seek_subimage(0, refLevels)) ++refLevels;
    result.levels = static_cast<int>(levels.size());
    CHECK_MSG(refLevels == static_cast<int>(levels.size()), "%s: %d reference levels, %d generated", c.id, refLevels,
              static_cast<int>(levels.size()));
    const OIIO::TypeDesc type = ToTypeDesc(tex.levelType());
    const size_t px = tex.levelPixelBytes();
    for (int m = 0; m < std::min<int>(refLevels, static_cast<int>(levels.size())); ++m) {
        in->seek_subimage(0, m);
        OIIO::ImageSpec const spec = in->spec();
        CHECK_MSG(spec.format == type, "%s level %d: reference type %s, generated %s", c.id, m,
                  spec.format.c_str(), type.c_str());
        LevelView const &v = levels[m];
        CHECK_MSG(spec.width == v.width && spec.height == v.height, "%s level %d: size %dx%d vs %dx%d", c.id, m,
                  spec.width, spec.height, v.width, v.height);
        std::vector<std::byte> ref(static_cast<size_t>(v.width) * v.height * px);
        in->read_image(0, m, 0, c.channels, type, ref.data());
        size_t bad = 0;
        for (int y = 0; y < v.height; ++y) {
            const std::byte *a = ref.data() + static_cast<size_t>(y) * v.width * px;
            const std::byte *b = v.data + y * v.rowStride;
            bad += test::CountLevelMismatches(a, b, static_cast<size_t>(v.width) * c.channels, c.type);
        }
        if (bad) std::fprintf(stderr, "%s level %d (%dx%d): %zu values differ\n", c.id, m, v.width, v.height, bad);
        result.mismatchedBytes += bad;
    }
    return true;
}

void CompareLookups(test::MipCase const &c, TexturePtr const &tex, std::string const &refPath, CaseResult &result)
{
    auto cache = OIIO::ImageCache::create(false);
    auto ts = OIIO::TextureSystem::create(false, cache);
    oiio::CacheBinding binding(cache);
    std::string error;
    oiio::BindStats stats;
    const OIIO::ustring memName = binding.bind(tex, {}, &stats, &error);
    CHECK_MSG(!memName.empty(), "%s: bind failed: %s", c.id, error.c_str());
    if (memName.empty()) return;
    const OIIO::ustring fileName(refPath);
    const float derivs[] = {0.0f, 0.5f / c.width, 2.0f / c.width, 9.0f / c.width, 0.3f, 1.5f};
    const OIIO::TextureOpt::Wrap wraps[] = {OIIO::TextureOpt::WrapPeriodic, OIIO::TextureOpt::WrapClamp,
                                            OIIO::TextureOpt::WrapBlack};
    float a[4], b[4];
    for (auto wrap : wraps)
        for (float d : derivs)
            for (int j = 0; j < 23; ++j)
                for (int i = 0; i < 23; ++i) {
                    OIIO::TextureOpt opt;
                    opt.swrap = opt.twrap = wrap;
                    const float s = -0.1f + 1.2f * (i + 0.37f) / 23.0f;
                    const float t = -0.1f + 1.2f * (j + 0.61f) / 23.0f;
                    // Anisotropic footprints on every other sample.
                    const float dsdx = d, dtdy = (i & 1) ? d * 3.0f : d;
                    const bool okA =
                        ts->texture(fileName, opt, s, t, dsdx, 0.0f, 0.0f, dtdy, c.channels, a);
                    const bool okB = ts->texture(memName, opt, s, t, dsdx, 0.0f, 0.0f, dtdy, c.channels, b);
                    ++result.lookups;
                    if (!okA || !okB || !test::SameLookup(a, b, c.channels)) {
                        ++result.lookupMismatches;
                        for (int k = 0; k < c.channels; ++k)
                            result.maxLookupDiff = std::max(result.maxLookupDiff, std::fabs(a[k] - b[k]));
                    }
                }
    if (std::string e = ts->geterror(); !e.empty()) std::fprintf(stderr, "%s: texture errors: %s\n", c.id, e.c_str());
    CHECK_MSG(result.lookupMismatches == 0, "%s: %d of %d lookups differ (max %g)", c.id, result.lookupMismatches,
              result.lookups, result.maxLookupDiff);
}

// For one HQ case: is make_texture's chain built level by level, or each level
// from level 0? Level 2 built directly from level 0 is compared to level 2.
void PreviousLevelEvidence(std::string const &refDir)
{
    test::MipCase const &c = test::kMipCases[10]; // lanczos3_u8_301x177_c3
    auto in = OIIO::ImageInput::open(refDir + "/" + c.id + ".tx");
    if (!in) return;
    auto pixels = test::MakePattern(c.width, c.height, c.channels, c.type, test::CaseSeed(c));
    OIIO::ImageBuf src(OIIO::ImageSpec(c.width, c.height, c.channels, OIIO::TypeUInt8),
                       OIIO::span<std::byte>(pixels.data(), pixels.size()));
    OIIO::ImageBuf srcFloat;
    srcFloat.copy(src, OIIO::TypeFloat);
    const int w2 = c.width / 4, h2 = c.height / 4;
    OIIO::ImageBuf direct(OIIO::ImageSpec(w2, h2, c.channels, OIIO::TypeFloat));
    std::unique_ptr<OIIO::Filter2D, void (*)(OIIO::Filter2D *)> f(OIIO::Filter2D::create("lanczos3", 6, 6),
                                                                  OIIO::Filter2D::destroy);
    OIIO::ImageBufAlgo::resize(direct, srcFloat, {OIIO::make_pv("filterptr", (const OIIO::Filter2D *)f.get())});
    std::vector<uint8_t> a(static_cast<size_t>(w2) * h2 * c.channels), b(a.size());
    direct.get_pixels(direct.roi(), OIIO::TypeUInt8, a.data());
    in->read_image(0, 2, 0, c.channels, OIIO::TypeUInt8, b.data());
    size_t bad = 0;
    for (size_t i = 0; i < a.size(); ++i) bad += a[i] != b[i];
    std::printf("evidence: lanczos3 level 2 resized straight from level 0 differs from make_texture's level 2 in "
                "%zu of %zu bytes (make_texture builds each level from the previous one)\n",
                bad, a.size());
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    const std::string refDir = argv[1];
    std::printf("OpenImageIO headers %s, library %d\n", OIIO_VERSION_STRING, OIIO::openimageio_version());
    std::printf("%-30s %6s %10s %8s %10s\n", "case", "levels", "bytesDiff", "lookups", "lookupDiff");
    for (test::MipCase const &c : test::kMipCases) {
        Registry registry;
        auto pixels = test::MakePattern(c.width, c.height, c.channels, c.type, test::CaseSeed(c));
        TextureDesc desc;
        RawImage raw;
        raw.width = c.width;
        raw.height = c.height;
        raw.channels = c.channels;
        raw.type = c.type;
        raw.pixels = pixels.data();
        desc.source = raw;
        desc.mips.mode = MipMode::FillMissing;
        desc.mips.filter = c.filter;
        desc.mips.convertFrom = c.convertFrom;
        desc.mips.convertTo = c.convertTo;
        desc.mips.levelType = c.levelType;
        std::string error;
        const uint64_t version = registry.publish(c.id, desc, &error);
        CHECK_MSG(version != 0, "%s: %s", c.id, error.c_str());
        TexturePtr tex = registry.find(c.id);
        if (!tex) continue;
        CaseResult result;
        const std::string refPath = refDir + "/" + test::ReferenceName(c);
        if (CompareLevels(c, *tex, refPath, result)) CompareLookups(c, tex, refPath, result);
        CHECK_MSG(result.mismatchedBytes == 0, "%s: %zu level bytes differ", c.id, result.mismatchedBytes);
        std::printf("%-30s %6d %10zu %8d %10d\n", c.id, result.levels, result.mismatchedBytes, result.lookups,
                    result.lookupMismatches);
    }
    PreviousLevelEvidence(refDir);
    return test::finish("test_mip_parity");
}
