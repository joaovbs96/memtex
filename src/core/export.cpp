// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// ExportTextures: see memtex/export.h.

#include "memtex/export.h"

#include "memtex/mips.h"

#include <OpenImageIO/imagebufalgo.h>
#include <OpenImageIO/imageio.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace memtex {
namespace {

// A texture name as a relative file path: separators kept, "." and ".."
// parts dropped, characters outside [A-Za-z0-9._+-] replaced.
std::string Sanitize(std::string const &name)
{
    std::string out;
    std::string part;
    auto flush = [&] {
        if (!part.empty() && part != "." && part != "..") out += (out.empty() ? "" : "/") + part;
        part.clear();
    };
    for (char c : name) {
        if (c == '/' || c == '\\') {
            flush();
        } else if (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-' || c == '+') {
            part += c;
        } else {
            part += '_';
        }
    }
    flush();
    return out.empty() ? "texture" : out;
}

std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

ExportFormat ResolveFormat(ExportFormat format, Texture const &texture)
{
    if (format != ExportFormat::Auto) return format;
    PixelType type = texture.levelType();
    return (type == PixelType::UInt8 || type == PixelType::UInt16) ? ExportFormat::Png : ExportFormat::Exr;
}

char const *Extension(ExportFormat format)
{
    switch (format) {
    case ExportFormat::Png: return "png";
    case ExportFormat::Exr: return "exr";
    case ExportFormat::Tiff: return "tif";
    default: return "tx";
    }
}

OIIO::ImageSpec LevelSpec(LevelView const &level, Texture const &texture, OIIO::TypeDesc format,
                          std::string const &colorSpace)
{
    OIIO::ImageSpec spec(level.width, level.height, texture.info().channels, format);
    if (texture.info().channels == 2) {
        spec.channelnames = {"Y", "A"};
        spec.alpha_channel = 1;
    }
    if (!colorSpace.empty()) spec.attribute("oiio:ColorSpace", colorSpace);
    // PNG and TIFF store unassociated alpha by default: the writers divide
    // colour by alpha unless told the data already is unassociated. Pixels
    // published as straight (or unmarked) alpha are written unchanged;
    // premultiplied ones are converted by the writer where the format
    // requires it (PNG).
    if (texture.desc().alpha != AlphaMode::Premultiplied) spec.attribute("oiio:UnassociatedAlpha", 1);
    return spec;
}

// Writes the texture as the readers of the registry see it (level 0 of
// Texture::levels(), so after the texture's own colour or type conversion).
bool WriteTexture(Texture const &texture, ExportFormat format, TextureExportOptions const &options, fs::path const &file,
                  std::string &error)
{
    std::span<const LevelView> chainView = texture.levels();
    if (chainView.empty()) {
        error = "texture " + texture.uri() + " has no pixels: " + texture.buildError();
        return false;
    }
    std::vector<LevelView> levels(chainView.begin(), chainView.end());
    PixelType memType = texture.levelType();
    MipOptions const &mo = options.mipOptions;
    MipOptions const &own = texture.mipOptions();
    // levels[0] already carries the texture's own conversion: only the
    // conversion and level type the export asks for are applied to it.
    const bool ownApplied = texture.convertsTopLevel();
    const std::string from = !mo.convertFrom.empty() ? mo.convertFrom : ownApplied ? "" : own.convertFrom;
    const std::string to = !mo.convertTo.empty() ? mo.convertTo : ownApplied ? "" : own.convertTo;
    const bool convertColor = !from.empty() && !to.empty() && from != to;
    const std::optional<PixelType> levelType = mo.levelType ? mo.levelType : ownApplied ? std::nullopt : own.levelType;

    if (format == ExportFormat::Tx) {
        LevelView const &top = levels[0];
        const size_t pixelBytes = texture.levelPixelBytes();
        // The spec's metadata goes to the file: tag it with the space the
        // file holds (make_texture converts from the maketx:incolorspace).
        OIIO::ImageSpec spec = LevelSpec(top, texture, ToTypeDesc(memType), convertColor ? to : texture.levelColorSpace());
        OIIO::ImageBuf src(spec,
                           OIIO::span<std::byte>(const_cast<std::byte *>(top.data), top.spanBytes(pixelBytes)),
                           const_cast<std::byte *>(top.data), static_cast<OIIO::stride_t>(pixelBytes),
                           static_cast<OIIO::stride_t>(top.rowStride));
        OIIO::ImageSpec config;
        config.attribute("maketx:filtername", !mo.filter.empty() ? mo.filter : own.filter);
        config.attribute("maketx:fileformatname", "tiff");
        if (convertColor) {
            config.attribute("maketx:incolorspace", from);
            config.attribute("maketx:outcolorspace", to);
        }
        if (levelType) config.set_format(ToTypeDesc(*levelType));
        std::stringstream log;
        if (!OIIO::ImageBufAlgo::make_texture(OIIO::ImageBufAlgo::MakeTxTexture, src, file.string(), config, &log)) {
            error = "make_texture failed for " + texture.uri() + ": " + OIIO::geterror() + " " + log.str();
            return false;
        }
        return true;
    }

    const bool mipFile = options.mips && format == ExportFormat::Exr;
    MipChain built;
    std::string colorSpace = texture.levelColorSpace();
    if (!mipFile) {
        levels.resize(1);
    } else if (!mo.filter.empty() || !mo.convertFrom.empty() || !mo.convertTo.empty() || mo.levelType ||
               mo.mode != MipMode::Inherit) {
        MipChainInput input;
        input.levels = {levels[0]};
        input.channels = texture.info().channels;
        input.type = memType;
        MipChainOptions chainOptions;
        chainOptions.filter = !mo.filter.empty() ? mo.filter : own.filter;
        if (convertColor) {
            chainOptions.convertFrom = from;
            chainOptions.convertTo = to;
        }
        chainOptions.levelType = levelType;
        chainOptions.regenerate = true;
        chainOptions.keepProvided = false;
        if (!BuildMipChain(input, chainOptions, built, &error)) return false;
        levels = built.levels;
        memType = built.type;
        if (convertColor) colorSpace = to;
    } else if (static_cast<int>(levels.size()) < MipLevelCount(texture.info().width, texture.info().height)) {
        // A mip-mapped OpenEXR file holds every level: an incomplete chain
        // (mode Off) gets its missing levels generated below the provided ones.
        MipChainInput input;
        input.levels = levels;
        input.channels = texture.info().channels;
        input.type = memType;
        MipChainOptions chainOptions;
        chainOptions.filter = own.filter;
        if (!BuildMipChain(input, chainOptions, built, &error)) return false;
        levels = built.levels;
    }
    const OIIO::TypeDesc dataType = ToTypeDesc(memType);
    const size_t pixelBytes = PixelTypeSize(memType) * texture.info().channels;
    // PNG holds 8 and 16 bit data: half and float are quantised to 8 bit.
    OIIO::TypeDesc fileType = dataType;
    if (format == ExportFormat::Png && memType != PixelType::UInt8 && memType != PixelType::UInt16)
        fileType = OIIO::TypeDesc::UINT8;

    auto out = OIIO::ImageOutput::create(file.string());
    if (!out) {
        error = "no image writer for " + file.string() + ": " + OIIO::geterror();
        return false;
    }
    for (size_t i = 0; i < levels.size(); ++i) {
        LevelView const &l = levels[i];
        OIIO::ImageSpec spec = LevelSpec(l, texture, fileType, colorSpace);
        if (mipFile) {
            spec.tile_width = spec.tile_height = 64;
            spec.attribute("textureformat", "Plain Texture"); // OpenEXR's MIP-mapped level mode
        }
        const auto mode = i == 0 ? OIIO::ImageOutput::Create : OIIO::ImageOutput::AppendMIPLevel;
        if (!out->open(file.string(), spec, mode)) {
            error = "cannot write " + file.string() + ": " + out->geterror();
            return false;
        }
        const auto xstride = static_cast<OIIO::stride_t>(pixelBytes);
        const auto ystride = static_cast<OIIO::stride_t>(l.rowStride);
        const bool ok = mipFile ? out->write_tiles(0, spec.width, 0, spec.height, 0, 1, dataType, l.data, xstride,
                                                   ystride)
                                : out->write_image(dataType, l.data, xstride, ystride);
        if (!ok) {
            error = "cannot write " + file.string() + ": " + out->geterror();
            return false;
        }
    }
    if (!out->close()) {
        error = "cannot write " + file.string() + ": " + out->geterror();
        return false;
    }
    return true;
}

std::string RelativePath(fs::path const &target, fs::path const &fromDir)
{
    std::error_code ec;
    fs::path rel = fs::relative(target, fromDir, ec);
    if (ec || rel.empty()) return target.generic_string();
    std::string s = rel.generic_string();
    if (s.rfind("../", 0) != 0 && s.rfind("./", 0) != 0) s = "./" + s;
    return s;
}


struct Entry {
    TexturePtr texture;
    fs::path file;
    std::string authored;
    bool kept = false;
};

} // namespace

TextureExportResult ExportTextures(std::vector<std::string> const &uris, TextureExportOptions const &options,
                                   std::string const &relativeTo, std::vector<std::string> const &otherOutputs)
{
    TextureExportResult result;
    auto fail = [&](std::string message) {
        result.ok = false;
        result.error = std::move(message);
        return result;
    };
    if (options.mipOptions.convertFrom.empty() != options.mipOptions.convertTo.empty())
        return fail("export: mipOptions.convertFrom and convertTo must be given together");
    Registry &registry = options.registry ? *options.registry : Registry::global();
    std::error_code ec;
    const fs::path textureDir = fs::absolute(options.textureDir, ec).lexically_normal();
    const fs::path baseDir = fs::absolute(relativeTo, ec).lexically_normal();

    // 1. The distinct textures, and the paths nothing is published for.
    std::map<std::string, Entry> byUri; // given path -> entry
    std::vector<std::string> missing;
    std::set<std::string> missingSeen;
    for (std::string const &uri : uris) {
        if (byUri.count(uri) || missingSeen.count(uri)) continue;
        TexturePtr texture;
        if (auto parsed = ParseUri(uri))
            texture = parsed->version ? registry.find(parsed->name, parsed->version) : registry.find(parsed->name);
        if (texture) {
            byUri[uri].texture = texture;
        } else {
            missing.push_back(uri);
            missingSeen.insert(uri);
        }
    }
    result.missing = missing;
    if (!missing.empty() && !options.skipMissing) {
        std::string message = "export: " + std::to_string(missing.size()) + " memtex texture(s) are not published:";
        for (std::string const &m : missing) message += "\n  " + m;
        return fail(message);
    }

    // 2. File names: one per (name, version), unique (ignoring case) within the directory.
    std::set<std::string> used;
    std::map<std::pair<std::string, uint64_t>, fs::path> files;
    std::vector<fs::path> planned;
    for (auto &[uri, entry] : byUri) {
        Texture const &t = *entry.texture;
        const auto key = std::make_pair(t.name(), t.version());
        if (auto it = files.find(key); it != files.end()) {
            entry.file = it->second;
            continue;
        }
        const char *ext = Extension(ResolveFormat(options.format, t));
        const std::string stem = fs::path(Sanitize(t.name())).replace_extension().generic_string();
        std::string name = stem + "." + ext;
        if (used.count(Lower(name))) name = stem + "_v" + std::to_string(t.version()) + "." + ext;
        for (int n = 2; used.count(Lower(name)); ++n)
            name = stem + "_v" + std::to_string(t.version()) + "_" + std::to_string(n) + "." + ext;
        used.insert(Lower(name));
        entry.file = (textureDir / name).lexically_normal();
        files[key] = entry.file;
        planned.push_back(entry.file);
    }

    // 3. The overwrite policy, checked before anything is written.
    if (options.overwrite == ExportOverwrite::Fail) {
        std::string existing;
        for (fs::path const &f : planned)
            if (fs::exists(f)) existing += "\n  " + f.string();
        for (std::string const &o : otherOutputs)
            if (fs::exists(o)) existing += "\n  " + fs::path(o).string();
        if (!existing.empty()) return fail("export: files already exist:" + existing);
    }

    // 4. The textures.
    fs::create_directories(textureDir, ec);
    std::map<fs::path, bool> kept;
    for (auto &[uri, entry] : byUri) {
        auto it = kept.find(entry.file);
        if (it == kept.end()) {
            bool keep = options.overwrite == ExportOverwrite::Keep && fs::exists(entry.file);
            if (!keep) {
                std::string error;
                fs::create_directories(entry.file.parent_path(), ec);
                if (!WriteTexture(*entry.texture, ResolveFormat(options.format, *entry.texture), options, entry.file,
                                  error))
                    return fail(error);
            }
            it = kept.emplace(entry.file, keep).first;
        }
        entry.kept = it->second;
        entry.authored = RelativePath(entry.file, baseDir);
    }

    for (auto const &[uri, entry] : byUri) {
        ExportedTexture t;
        t.uri = uri;
        t.name = entry.texture->name();
        t.version = entry.texture->version();
        t.file = entry.file.string();
        t.authored = entry.authored;
        t.kept = entry.kept;
        result.textures.push_back(std::move(t));
    }
    result.ok = true;
    return result;
}

} // namespace memtex
