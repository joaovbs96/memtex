// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Exporting textures without USD or MaterialX (memtex/export.h): files with
// the published pixels, names and collisions, paths relative to a directory,
// pinned versions, missing textures and the overwrite policy.

#include "export_check.h"

#include "memtex/export.h"

#include <OpenImageIO/color.h>

#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>

using namespace memtex;
namespace fs = std::filesystem;

namespace {

void WritesFiles(fs::path const &dir)
{
    Registry registry;
    test::Pub a = test::PublishPattern(registry, "core/a b.png", 16, 8, 4, PixelType::UInt8, 1);
    test::Pub e = test::PublishPattern(registry, "core/env.exr", 8, 8, 3, PixelType::Float, 2);
    test::Pub m = test::PublishPattern(registry, "core/mask", 8, 8, 1, PixelType::UInt16, 3);
    // A pinned version stays findable while a reader holds it.
    const TexturePtr heldV1 = registry.find("core/a b.png");
    const uint64_t v1 = heldV1->version();
    test::Pub a2 = test::PublishPattern(registry, "core/a b.png", 16, 8, 4, PixelType::UInt8, 4);
    // Two names that differ only by case: one directory entry each.
    test::Pub lower = test::PublishPattern(registry, "core/Case.png", 8, 8, 3, PixelType::UInt8, 5);
    test::Pub upper = test::PublishPattern(registry, "core/case.png", 8, 8, 3, PixelType::UInt8, 6);

    TextureExportOptions options;
    options.textureDir = (dir / "out" / "maps").string();
    options.registry = &registry;
    const std::vector<std::string> uris = {"memtex:/core/a b.png", MakeUri("core/a b.png", v1),
                                           "memtex:/core/env.exr", "memtex:/core/mask", "memtex:/core/Case.png",
                                           "memtex:/core/case.png", "memtex:/core/a b.png"};
    TextureExportResult r = ExportTextures(uris, options, (dir / "out").string());
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    if (!r.ok) return;
    CHECK_MSG(r.textures.size() == 6, "%zu textures", r.textures.size()); // the repeated URI counts once
    for (ExportedTexture const &t : r.textures) {
        CHECK(fs::exists(t.file));
        CHECK(t.authored.rfind("./maps/core/", 0) == 0);
        CHECK(!t.kept);
        if (t.uri == "memtex:/core/a b.png") {
            CHECK(t.authored == "./maps/core/a_b.png");
            CHECK(test::SameAsFile(t.file, a2));
        }
        if (t.uri == MakeUri("core/a b.png", v1)) CHECK(test::SameAsFile(t.file, a));
        if (t.uri == "memtex:/core/env.exr") {
            CHECK(t.authored == "./maps/core/env.exr"); // float: exr
            CHECK(test::SameAsFile(t.file, e));
        }
        if (t.uri == "memtex:/core/mask") {
            CHECK(t.authored == "./maps/core/mask.png"); // 16 bit: png
            CHECK(test::SameAsFile(t.file, m));
        }
        if (t.uri == "memtex:/core/Case.png") CHECK(test::SameAsFile(t.file, lower));
        if (t.uri == "memtex:/core/case.png") CHECK(test::SameAsFile(t.file, upper));
    }
    // Two versions of one name and two names that differ by case: distinct files.
    std::set<std::string> lowered;
    for (ExportedTexture const &t : r.textures) {
        std::string f = t.file;
        for (char &ch : f) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        lowered.insert(f);
    }
    CHECK(lowered.size() == 6);
}

void MissingAndOverwrite(fs::path const &dir)
{
    Registry registry;
    test::Pub a = test::PublishPattern(registry, "core/a.png", 8, 8, 3, PixelType::UInt8, 1);
    TextureExportOptions options;
    options.textureDir = (dir / "m" / "tex").string();
    options.registry = &registry;
    const std::vector<std::string> uris = {"memtex:/core/a.png", "memtex:/core/never", "memtex:/core/a.png?v=99"};

    TextureExportResult r = ExportTextures(uris, options, (dir / "m").string());
    CHECK(!r.ok);
    CHECK(r.error.find("memtex:/core/never") != std::string::npos);
    CHECK(r.error.find("v=99") != std::string::npos);
    CHECK(r.missing.size() == 2);
    CHECK(!fs::exists(dir / "m" / "tex")); // nothing written

    options.skipMissing = true;
    r = ExportTextures(uris, options, (dir / "m").string());
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    CHECK(r.missing.size() == 2 && r.textures.size() == 1);
    CHECK(fs::exists(dir / "m" / "tex" / "core" / "a.png"));

    // Fail: the existing texture and a file the caller is about to write.
    options.overwrite = ExportOverwrite::Fail;
    r = ExportTextures({"memtex:/core/a.png"}, options, (dir / "m").string());
    CHECK(!r.ok && r.error.find("already exist") != std::string::npos);
    options.textureDir = (dir / "m" / "fresh").string();
    const fs::path other = dir / "m" / "doc.txt";
    std::ofstream(other) << "x";
    r = ExportTextures({"memtex:/core/a.png"}, options, (dir / "m").string(), {other.string()});
    CHECK(!r.ok && r.error.find("doc.txt") != std::string::npos);
    CHECK(!fs::exists(dir / "m" / "fresh"));

    // Keep: the file is reused as it is.
    options.textureDir = (dir / "m" / "tex").string();
    options.overwrite = ExportOverwrite::Keep;
    const fs::path file = dir / "m" / "tex" / "core" / "a.png";
    std::ofstream(file) << "not an image";
    r = ExportTextures({"memtex:/core/a.png"}, options, (dir / "m").string());
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    CHECK(r.ok && r.textures[0].kept);
    CHECK(fs::file_size(file) == 12);
    // Replace writes the pixels again.
    options.overwrite = ExportOverwrite::Replace;
    r = ExportTextures({"memtex:/core/a.png"}, options, (dir / "m").string());
    CHECK(r.ok && !r.textures[0].kept && test::SameAsFile(file, a));
}

// A texture that converts its own colour, exported as a mip-mapped EXR with
// another filter: level 0 in the file is the texture's converted level 0
// (converted once), tagged with the converted colour space.
void ConvertedMips(fs::path const &dir)
{
    Registry registry;
    std::vector<float> pixels(16 * 16 * 3);
    for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = float(i % 17) / 16.0f;
    RawImage raw;
    raw.width = raw.height = 16;
    raw.channels = 3;
    raw.type = PixelType::Float;
    raw.pixels = pixels.data();
    TextureDesc desc;
    desc.source = raw;
    desc.colorSpace = "srgb_texture";
    desc.mips.mode = MipMode::FillMissing;
    desc.mips.convertFrom = "sRGB";
    desc.mips.convertTo = "linear";
    CHECK(registry.publish("core/conv.exr", std::move(desc)) != 0);
    TexturePtr t = registry.find("core/conv.exr");
    CHECK(t && t->levelColorSpace() == "linear");
    if (!t || t->levels().empty()) return;

    TextureExportOptions options;
    options.textureDir = (dir / "conv").string();
    options.registry = &registry;
    options.format = ExportFormat::Exr;
    options.mips = true;
    options.mipOptions.filter = "lanczos3"; // the chain is rebuilt for the file
    TextureExportResult r = ExportTextures({"memtex:/core/conv.exr"}, options, dir.string());
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    if (!r.ok) return;
    auto in = OIIO::ImageInput::open(r.textures[0].file);
    CHECK(in != nullptr);
    if (!in) return;
    const std::string space = in->spec().get_string_attribute("oiio:ColorSpace");
    // The writer stores the canonical name of the space.
    CHECK_MSG(OIIO::ColorConfig::default_colorconfig().equivalent(space, "linear"), "file colour space \"%s\"",
              space.c_str());
    std::vector<float> level0(16 * 16 * 3);
    CHECK(in->read_image(0, 0, 0, 3, OIIO::TypeFloat, level0.data()));
    LevelView const &top = t->levels()[0];
    bool same = true;
    for (int y = 0; y < 16; ++y)
        same = same && !std::memcmp(level0.data() + y * 16 * 3, top.data + y * top.rowStride, 16 * 3 * sizeof(float));
    CHECK_MSG(same, "level 0 in the file is not the texture's converted level 0");
    in.reset();

    // A level type the export asks for applies to a converting texture in
    // every format (here a .tx).
    options.format = ExportFormat::Tx;
    options.mipOptions.levelType = PixelType::UInt16; // TIFF writes half as float
    r = ExportTextures({"memtex:/core/conv.exr"}, options, dir.string());
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    if (r.ok) {
        auto tx = OIIO::ImageInput::open(r.textures[0].file);
        CHECK_MSG(tx && tx->spec().format == OIIO::TypeUInt16, "tx format %s", tx ? tx->spec().format.c_str() : "-");
    }

    // Half a colour conversion is refused before anything is written.
    options.mipOptions = {};
    options.mipOptions.convertTo = "linear";
    options.textureDir = (dir / "half_pair").string();
    r = ExportTextures({"memtex:/core/conv.exr"}, options, dir.string());
    CHECK(!r.ok && r.error.find("together") != std::string::npos && !fs::exists(dir / "half_pair"));
}

// A mip-mapped EXR of a texture whose chain is incomplete (mode Off, level 0
// only) still holds every level down to 1x1: OpenEXR's mip-mapped files must.
void IncompleteChainMips(fs::path const &dir)
{
    Registry registry;
    std::vector<float> pixels(16 * 8 * 4, 0.5f);
    RawImage raw;
    raw.width = 16;
    raw.height = 8;
    raw.channels = 4;
    raw.type = PixelType::Float;
    raw.pixels = pixels.data();
    TextureDesc desc;
    desc.source = raw;
    desc.mips.mode = MipMode::Off;
    CHECK(registry.publish("core/off.exr", std::move(desc)) != 0);
    TextureExportOptions options;
    options.textureDir = (dir / "off").string();
    options.registry = &registry;
    options.format = ExportFormat::Exr;
    options.mips = true;
    TextureExportResult r = ExportTextures({"memtex:/core/off.exr"}, options, dir.string());
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    if (!r.ok) return;
    auto in = OIIO::ImageInput::open(r.textures[0].file);
    CHECK(in != nullptr);
    if (!in) return;
    int levels = 0;
    while (in->seek_subimage(0, levels)) ++levels;
    CHECK_MSG(levels == MipLevelCount(16, 8), "%d levels in the file", levels);
    std::vector<float> last(4);
    CHECK(levels > 0 && in->read_image(0, levels - 1, 0, 4, OIIO::TypeFloat, last.data()) && last[0] == 0.5f);
}

// A .tx export that converts an sRGB texture to linear does not mark the file
// as sRGB (TIFF records only whether the data is sRGB).
void TxConversionTag(fs::path const &dir)
{
    Registry registry;
    test::Pub a = test::PublishPattern(registry, "core/tag.png", 16, 16, 3, PixelType::UInt8, 7, "srgb_texture");
    (void)a;
    TexturePtr t = registry.find("core/tag.png");
    CHECK(t && !t->convertsTopLevel());
    TextureExportOptions options;
    options.textureDir = (dir / "tag").string();
    options.registry = &registry;
    options.format = ExportFormat::Tx;
    options.mipOptions.convertFrom = "sRGB";
    options.mipOptions.convertTo = "linear";
    TextureExportResult r = ExportTextures({"memtex:/core/tag.png"}, options, dir.string());
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    if (!r.ok) return;
    auto in = OIIO::ImageInput::open(r.textures[0].file);
    const std::string space = in ? in->spec().get_string_attribute("oiio:ColorSpace") : "";
    CHECK_MSG(in && (space.empty() || OIIO::ColorConfig::default_colorconfig().equivalent(space, "linear")),
              "tx colour space \"%s\"", space.c_str());
    // The pixels are still converted (linear values of sRGB data are darker).
    if (in) {
        std::vector<unsigned char> tx(16 * 16 * 3);
        CHECK(in->read_image(0, 0, 0, 3, OIIO::TypeUInt8, tx.data()));
        LevelView const &top = t->levels()[0];
        long sumTx = 0, sumSrc = 0;
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16 * 3; ++x) {
                sumTx += tx[y * 16 * 3 + x];
                sumSrc += static_cast<unsigned char>(top.data[y * top.rowStride + x]);
            }
        CHECK_MSG(sumTx < sumSrc, "tx sum %ld, source sum %ld", sumTx, sumSrc);
    }
}

} // namespace

int main(int argc, char **argv)
{
    const fs::path dir = argc > 1 ? argv[1] : "export_core";
    std::error_code ec;
    fs::remove_all(dir, ec);
    WritesFiles(dir);
    MissingAndOverwrite(dir);
    ConvertedMips(dir);
    IncompleteChainMips(dir);
    TxConversionTag(dir);
    return test::finish("test_export_core");
}
