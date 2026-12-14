// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Every input kind x every mip mode: level counts, which levels stay in place
// (pointer identity, no copy counted), which are read or generated, and the
// generated levels against make_texture's chain byte for byte.
//
// Sources: raw pixels (level 0 only, and with provided levels), an encoded
// .tx with all its mips, an encoded TIFF without mips, ImageBufs with local
// pixels, an ImageBuf backed by a file, and a custom ImageSource that only
// reads.

#include "cases.h"
#include "common.h"

#include <OpenImageIO/filesystem.h>
#include <OpenImageIO/imagecache.h>
#include <OpenImageIO/imageio.h>

#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>

using namespace memtex;

namespace {

struct Level {
    int width = 0, height = 0;
    std::vector<std::byte> pixels; // tight
};

// make_texture's chain for a case, read from the reference file.
std::vector<Level> ReadReference(std::string const &path, PixelType type, int channels)
{
    std::vector<Level> levels;
    auto in = OIIO::ImageInput::open(path);
    if (!in) return levels;
    for (int m = 0; in->seek_subimage(0, m); ++m) {
        Level l;
        l.width = in->spec().width;
        l.height = in->spec().height;
        l.pixels.resize(static_cast<size_t>(l.width) * l.height * channels * PixelTypeSize(type));
        in->read_image(0, m, 0, channels, ToTypeDesc(type), l.pixels.data());
        levels.push_back(std::move(l));
    }
    return levels;
}

std::vector<std::byte> ReadFile(std::string const &path)
{
    std::ifstream f(path, std::ios::binary);
    std::vector<char> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<std::byte> out(data.size());
    std::memcpy(out.data(), data.data(), data.size());
    return out;
}

std::vector<std::byte> EncodeTiff(Level const &level, int channels, PixelType type)
{
    std::vector<unsigned char> file;
    OIIO::Filesystem::IOVecOutput out(file);
    auto writer = OIIO::ImageOutput::create("tiff");
    writer->set_ioproxy(&out);
    OIIO::ImageSpec spec(level.width, level.height, channels, ToTypeDesc(type));
    spec.tile_width = spec.tile_height = 64;
    writer->open("memory.tif", spec);
    writer->write_image(ToTypeDesc(type), level.pixels.data());
    writer->close();
    std::vector<std::byte> bytes(file.size());
    std::memcpy(bytes.data(), file.data(), file.size());
    return bytes;
}

bool SameLevel(LevelView const &v, Level const &ref, size_t pixelBytes, int channels, PixelType type)
{
    if (v.width != ref.width || v.height != ref.height) return false;
    const size_t row = static_cast<size_t>(v.width) * pixelBytes;
    for (int y = 0; y < v.height; ++y)
        if (test::CountLevelMismatches(v.data + y * v.rowStride, ref.pixels.data() + y * row,
                                       static_cast<size_t>(v.width) * channels, type))
            return false;
    return true;
}

// Serves the reference levels only through read(), as a procedural or remote
// source would.
class ReadOnlySource final : public ImageSource {
public:
    ReadOnlySource(std::vector<Level> const &levels, int count, int channels, PixelType type)
        : m_levels(levels.begin(), levels.begin() + count), m_channels(channels), m_type(type)
    {
    }
    bool describe(ImageInfo &info, std::string *) const override
    {
        info = {m_levels[0].width, m_levels[0].height, m_channels, m_type, static_cast<int>(m_levels.size())};
        return true;
    }
    bool read(int level, PixelType type, std::byte *dst, int64_t rowStride, std::string *error) const override
    {
        if (type != m_type) {
            if (error) *error = "only the native type";
            return false;
        }
        reads++;
        Level const &l = m_levels[level];
        const size_t row = static_cast<size_t>(l.width) * m_channels * PixelTypeSize(type);
        for (int y = 0; y < l.height; ++y) std::memcpy(dst + y * rowStride, l.pixels.data() + y * row, row);
        return true;
    }
    mutable std::atomic<int> reads{0};

private:
    std::vector<Level> m_levels;
    int m_channels;
    PixelType m_type;
};

struct Source {
    std::string id;
    TextureDesc desc;
    int provided = 0;
    // Pointers of the provided levels that must be used in place (empty when
    // the source is read).
    std::vector<const void *> inPlace;
    bool decoded = false; // provided levels are read/decoded (one copy each)
};

void RunCase(test::MipCase const &c, std::string const &refDir)
{
    const std::vector<Level> ref = ReadReference(refDir + "/" + test::ReferenceName(c), c.type, c.channels);
    CHECK_MSG(!ref.empty(), "%s: no reference", c.id);
    if (ref.empty()) return;
    const size_t px = PixelTypeSize(c.type) * c.channels;
    const int full = MipLevelCount(c.width, c.height);
    CHECK(static_cast<int>(ref.size()) == full);

    // Keep every source's memory alive for the whole case.
    std::vector<std::shared_ptr<void>> keep;
    auto hold = [&](auto value) {
        auto p = std::make_shared<decltype(value)>(std::move(value));
        keep.push_back(p);
        return p;
    };
    std::vector<Source> sources;

    {
        Source s{"raw_level0"};
        RawImage raw;
        raw.width = c.width;
        raw.height = c.height;
        raw.channels = c.channels;
        raw.type = c.type;
        raw.pixels = ref[0].pixels.data();
        s.desc.source = raw;
        s.provided = 1;
        s.inPlace = {ref[0].pixels.data()};
        sources.push_back(std::move(s));
    }
    {
        Source s{"raw_3_levels"};
        RawImage raw;
        raw.width = c.width;
        raw.height = c.height;
        raw.channels = c.channels;
        raw.type = c.type;
        raw.pixels = ref[0].pixels.data();
        for (int m = 1; m < 3; ++m) raw.mips.push_back({ref[m].pixels.data(), ref[m].width, ref[m].height, 0, 0});
        s.desc.source = raw;
        s.provided = 3;
        s.inPlace = {ref[0].pixels.data(), ref[1].pixels.data(), ref[2].pixels.data()};
        sources.push_back(std::move(s));
    }
    {
        Source s{"encoded_tx_all_mips"};
        auto bytes = hold(ReadFile(refDir + "/" + test::ReferenceName(c)));
        s.desc.source = EncodedImage{bytes->data(), bytes->size(), test::UsesExr(c) ? "exr" : "tx"};
        s.provided = full;
        s.decoded = true;
        sources.push_back(std::move(s));
    }
    {
        Source s{"encoded_tiff_level0"};
        auto bytes = hold(EncodeTiff(ref[0], c.channels, c.type));
        s.desc.source = EncodedImage{bytes->data(), bytes->size(), "tiff"};
        s.provided = 1;
        s.decoded = true;
        sources.push_back(std::move(s));
    }
    {
        Source s{"imagebuf_local_2_levels"};
        ImageBufImage bufs;
        for (int m = 0; m < 2; ++m) {
            auto buf = std::make_shared<OIIO::ImageBuf>(
                OIIO::ImageSpec(ref[m].width, ref[m].height, c.channels, ToTypeDesc(c.type)));
            buf->set_pixels(buf->roi(), ToTypeDesc(c.type), ref[m].pixels.data());
            s.inPlace.push_back(buf->localpixels());
            bufs.levels.push_back(buf);
        }
        s.desc.source = bufs;
        s.provided = 2;
        sources.push_back(std::move(s));
    }
    {
        Source s{"imagebuf_file"};
        // Backed by the file through an ImageCache: no local pixels, so
        // level 0 is read once. (Without a cache, OpenImageIO reads the file
        // into the ImageBuf itself on first pixel access, and the result is
        // used in place.)
        auto buf = std::make_shared<OIIO::ImageBuf>(refDir + "/" + test::ReferenceName(c), 0, 0,
                                                    OIIO::ImageCache::create(false));
        buf->read(0, 0);
        CHECK(buf->storage() == OIIO::ImageBuf::IMAGECACHE);
        s.desc.source = ImageBufImage{{buf}};
        s.provided = 1;
        s.decoded = true;
        sources.push_back(std::move(s));
    }
    {
        Source s{"custom_read_only"};
        s.desc.source = std::shared_ptr<const ImageSource>(std::make_shared<ReadOnlySource>(ref, 2, c.channels, c.type));
        s.provided = 2;
        s.decoded = true;
        sources.push_back(std::move(s));
    }

    const MipMode modes[] = {MipMode::Off, MipMode::FillMissing, MipMode::Regenerate};
    const char *modeNames[] = {"off", "fill", "regenerate"};
    for (Source &s : sources) {
        for (int mi = 0; mi < 3; ++mi) {
            const MipMode mode = modes[mi];
            Registry reg;
            TextureDesc desc = s.desc;
            desc.mips.mode = mode;
            desc.mips.filter = c.filter;
            std::string error;
            const uint64_t version = reg.publish(s.id, desc, &error);
            CHECK_MSG(version, "%s %s: %s", s.id.c_str(), modeNames[mi], error.c_str());
            TexturePtr t = reg.find(s.id);
            if (!t) continue;
            CHECK_MSG(t->info().providedLevels == s.provided, "%s: %d provided levels, expected %d", s.id.c_str(),
                      t->info().providedLevels, s.provided);
            const int expected = mode == MipMode::Off ? s.provided : full;
            CHECK(t->levelCount() == expected);
            ResetStats();
            auto levels = t->levels();
            const Stats st = GetStats();
            CHECK_MSG(static_cast<int>(levels.size()) == expected, "%s %s: %zu levels, expected %d (%s)",
                      s.id.c_str(), modeNames[mi], levels.size(), expected, t->buildError().c_str());
            const int kept = mode == MipMode::Regenerate ? 1 : s.provided;
            // In-place levels: the source's own memory.
            for (size_t m = 0; m < s.inPlace.size() && static_cast<int>(m) < std::min(kept, static_cast<int>(levels.size())); ++m)
                CHECK_MSG(levels[m].data == s.inPlace[m], "%s %s: level %zu not in place", s.id.c_str(),
                          modeNames[mi], m);
            // Every level equals make_texture's (Regenerate rebuilds from
            // level 0; FillMissing continues from the last provided level,
            // which is exact when the provided levels are make_texture's own
            // float levels, i.e. for float sources).
            const bool exactChain = mode != MipMode::FillMissing || c.type == PixelType::Float || kept == 1 ||
                                    kept == full;
            int differing = 0;
            for (size_t m = 0; m < levels.size(); ++m) {
                if (static_cast<int>(m) >= kept && !exactChain) continue;
                if (!SameLevel(levels[m], ref[m], px, c.channels, c.type)) ++differing;
            }
            CHECK_MSG(differing == 0, "%s %s: %d level(s) differ from make_texture", s.id.c_str(), modeNames[mi],
                      differing);
            // Copies: none for in-place sources used as provided; one per
            // read/decoded provided level; generated levels are allocations.
            const uint64_t reads = s.decoded ? static_cast<uint64_t>(kept) : 0;
            if (mode == MipMode::Off) {
                CHECK_MSG(st.copies == reads, "%s off: %llu copies, expected %llu", s.id.c_str(),
                          (unsigned long long)st.copies, (unsigned long long)reads);
                CHECK(st.mipBuilds == 0);
            } else {
                CHECK(st.mipBuilds == 1);
                CHECK_MSG(st.levelsBuilt == static_cast<uint64_t>(full - kept),
                          "%s %s: %llu levels built, expected %d", s.id.c_str(), modeNames[mi],
                          (unsigned long long)st.levelsBuilt, full - kept);
            }
            std::printf("%-22s %-24s %-10s levels %2zu  copies %3llu  allocations %3llu  built %2llu\n", c.id,
                        s.id.c_str(), modeNames[mi], levels.size(), (unsigned long long)st.copies,
                        (unsigned long long)st.allocations, (unsigned long long)st.levelsBuilt);
        }
    }
}

void Errors()
{
    Registry reg;
    std::vector<std::byte> px(64 * 64 * 4);
    RawImage raw;
    raw.width = raw.height = 64;
    raw.channels = 4;
    raw.pixels = px.data();
    TextureDesc desc;
    desc.source = raw;
    std::string error;
    desc.mips.filter = "no-such-filter";
    CHECK(reg.publish("e", desc, &error) == 0 && error.find("filter") != std::string::npos);
    desc.mips.filter = "lanczos3";
    desc.mips.convertFrom = "sRGB";
    CHECK(reg.publish("e", desc, &error) == 0 && error.find("convertTo") != std::string::npos);
    desc.mips.convertFrom.clear();
    for (char const *bad : {"", "/lead", "a?v=1", "a#b", "a\\b"}) CHECK(reg.publish(bad, desc) == 0);
    CHECK(reg.publish("ok/name.png", desc) != 0);
    // An unknown colour space fails when the chain is built, and says why.
    desc.mips.convertFrom = "no-such-space";
    desc.mips.convertTo = "linear";
    CHECK(reg.publish("convert", desc) != 0);
    auto t = reg.find("convert");
    CHECK(t->levels().empty() && !t->buildError().empty());
    std::printf("build error: %s\n", t->buildError().c_str());
    // Encoded bytes without a format and no extension in the name.
    std::vector<std::byte> junk(100, std::byte{1});
    TextureDesc enc;
    enc.source = EncodedImage{junk.data(), junk.size(), ""};
    CHECK(reg.publish("noext", enc, &error) == 0 && !error.empty());
    // ImageBuf levels must halve.
    auto l0 = std::make_shared<OIIO::ImageBuf>(OIIO::ImageSpec(32, 16, 3, OIIO::TypeFloat));
    auto l1 = std::make_shared<OIIO::ImageBuf>(OIIO::ImageSpec(15, 8, 3, OIIO::TypeFloat));
    TextureDesc bufs;
    bufs.source = ImageBufImage{{l0, l1}};
    CHECK(reg.publish("bufs", bufs, &error) == 0 && error.find("level 1") != std::string::npos);
    // A null custom source.
    TextureDesc custom;
    custom.source = std::shared_ptr<const ImageSource>();
    CHECK(reg.publish("custom", custom) == 0);
}

// An encoded file whose level 1 has more channels than level 0: the chain
// ends at level 0 (every level shares level 0's buffer layout).
void MixedChannelLevels()
{
    std::vector<unsigned char> file;
    OIIO::Filesystem::IOVecOutput out(file);
    auto writer = OIIO::ImageOutput::create("tiff");
    CHECK(writer != nullptr);
    if (!writer) return;
    writer->set_ioproxy(&out);
    // TIFF holds a texture's mip levels as subimages (as a .tx does); the
    // reader presents them as mip levels.
    auto spec = [](int size, int channels) {
        OIIO::ImageSpec s(size, size, channels, OIIO::TypeUInt8);
        s.tile_width = s.tile_height = 16;
        s.attribute("textureformat", "Plain Texture");
        return s;
    };
    std::vector<unsigned char> l0(32 * 32 * 3, 100), l1(16 * 16 * 4, 200);
    CHECK(writer->open("memory.tif", spec(32, 3)) && writer->write_image(OIIO::TypeUInt8, l0.data()));
    CHECK(writer->open("memory.tif", spec(16, 4), OIIO::ImageOutput::AppendSubimage) &&
          writer->write_image(OIIO::TypeUInt8, l1.data()));
    CHECK(writer->close());

    // The file really holds a 4-channel level 1.
    OIIO::Filesystem::IOMemReader probe(file.data(), file.size());
    auto in = OIIO::ImageInput::open("memory.tif", nullptr, &probe);
    const bool mixed = in && in->seek_subimage(0, 1) && in->spec().nchannels == 4;
    CHECK(mixed);
    in.reset();
    if (!mixed) return;

    Registry reg;
    for (MipMode mode : {MipMode::Off, MipMode::FillMissing}) {
        TextureDesc desc;
        desc.source = EncodedImage{file.data(), file.size(), "tif"};
        desc.mips.mode = mode;
        std::string error;
        CHECK_MSG(reg.publish("mixed.tif", std::move(desc), &error) != 0, "%s", error.c_str());
        auto t = reg.find("mixed.tif");
        CHECK(t && t->info().providedLevels == 1 && t->info().channels == 3);
        if (!t) continue;
        auto levels = t->levels();
        CHECK(!levels.empty() && levels[0].width == 32);
        if (mode == MipMode::FillMissing) CHECK(levels.size() == 6 && levels[1].width == 16);
    }
}

// A source whose read() throws: the build fails like any other (empty levels
// and an error), also when it runs as an eager prefetch task.
class ThrowingReadSource final : public ImageSource {
public:
    bool describe(ImageInfo &info, std::string *) const override
    {
        info = {8, 8, 4, PixelType::UInt8, 1};
        return true;
    }
    bool read(int, PixelType, std::byte *, int64_t, std::string *) const override
    {
        throw std::runtime_error("host read failed");
    }
};

void ThrowingSource()
{
    Registry reg;
    for (BuildTiming timing : {BuildTiming::Lazy, BuildTiming::Eager}) {
        TextureDesc desc;
        desc.source = std::shared_ptr<const ImageSource>(std::make_shared<ThrowingReadSource>());
        desc.mips.timing = timing;
        CHECK(reg.publish("throws", std::move(desc)) != 0);
        auto t = reg.find("throws");
        CHECK(t && t->levels().empty() && t->buildError().find("host read failed") != std::string::npos);
    }
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    const std::string refDir = argv[1];
    std::map<std::string, test::MipCase const *> byId;
    for (auto const &c : test::kMipCases) byId[c.id] = &c;
    for (char const *id : {"box_u8_256x256_c4", "box_f32_97x255_c4", "lanczos3_f32_256x128_c4",
                           "mitchell_u8_256x256_c4", "box_u16_333x222_c3"})
        RunCase(*byId.at(id), refDir);
    Errors();
    MixedChannelLevels();
    ThrowingSource();
    return test::finish("test_inputs");
}
