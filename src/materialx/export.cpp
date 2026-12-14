// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// ExportDocument: see memtex/materialx/export.h.

#include "memtex/materialx/export.h"

#include <MaterialXFormat/XmlIo.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <set>

namespace mx = MaterialX;
namespace fs = std::filesystem;

namespace memtex::materialx {
namespace {

constexpr char kUdim[] = "<UDIM>";

bool IsMemtexName(std::string const &value)
{
    if (value.size() < 7) return false;
    for (size_t i = 0; i < 7; ++i)
        if (std::tolower(static_cast<unsigned char>(value[i])) != "memtex:"[i]) return false;
    return true;
}

// "memtex:\dir\a.png" (what MaterialX's path joins write on Windows) as
// "memtex:/dir/a.png".
std::string Normalized(std::string value)
{
    if (IsMemtexName(value)) std::replace(value.begin(), value.end(), '\\', '/');
    return value;
}

// One file name value of the work copy that resolves to a memtex name.
struct Reference {
    mx::ValueElementPtr element;
    std::string name;                // normalised resolved name
    std::vector<std::string> tiles;  // UDIM: the tile URIs, sorted
};

bool IsUdimDigits(std::string const &s)
{
    return s.size() == 4 && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

// The published tiles a "memtex:/<prefix><UDIM><suffix>" name stands for.
std::vector<std::string> UdimTiles(std::string const &name, Registry &registry)
{
    std::vector<std::string> tiles;
    auto parsed = ParseUri(name);
    if (!parsed) return tiles;
    const size_t at = parsed->name.find(kUdim);
    if (at == std::string::npos) return tiles;
    const std::string prefix = parsed->name.substr(0, at);
    const std::string suffix = parsed->name.substr(at + sizeof(kUdim) - 1);
    for (TexturePtr const &t : registry.list()) {
        std::string const &n = t->name();
        if (n.size() != prefix.size() + 4 + suffix.size() || n.compare(0, prefix.size(), prefix) != 0 ||
            n.compare(prefix.size() + 4, std::string::npos, suffix) != 0 ||
            !IsUdimDigits(n.substr(prefix.size(), 4)))
            continue;
        if (parsed->version && !registry.find(n, parsed->version)) continue;
        tiles.push_back(MakeUri(n, parsed->version));
    }
    std::sort(tiles.begin(), tiles.end());
    return tiles;
}

bool IsAbsoluteOrUri(std::string const &value)
{
    if (value.empty()) return false;
    if (value[0] == '/' || value[0] == '\\') return true;
    // "scheme:" with two or more letters is a URI; one letter is a drive.
    size_t i = 0;
    while (i < value.size() && std::isalpha(static_cast<unsigned char>(value[i]))) ++i;
    if (i < value.size() && value[i] == ':') {
        if (i >= 2) return true;
        if (i == 1 && value.size() > 2 && (value[2] == '/' || value[2] == '\\')) return true;
    }
    return false;
}

DocumentExportResult Fail(DocumentExportResult result, std::string message)
{
    result.ok = false;
    result.error = std::move(message);
    return result;
}

} // namespace

int FlattenFilenames(mx::DocumentPtr doc, mx::FileSearchPath const &searchPath)
{
    int changed = 0;
    if (!doc) return changed;
    for (mx::ElementPtr const &element : doc->traverseTree()) {
        mx::ValueElementPtr value = element->asA<mx::ValueElement>();
        if (!value || value->getType() != "filename" || !value->hasValueString()) continue;
        const std::string authored = value->getValueString();
        const std::string prefix = value->getActiveFilePrefix();
        if (authored.empty() || IsAbsoluteOrUri(authored)) continue;
        std::string flat = prefix + authored;
        if (!searchPath.isEmpty() && !prefix.empty()) {
            mx::FilePath found = searchPath.find(mx::FilePath(flat));
            if (found.exists()) flat = found.asString();
        }
        if (flat == authored) continue;
        value->setValueString(flat);
        ++changed;
    }
    std::vector<mx::ElementPtr> prefixed;
    for (mx::ElementPtr const &element : doc->traverseTree())
        if (element->hasFilePrefix()) prefixed.push_back(element);
    for (mx::ElementPtr const &element : prefixed) element->removeAttribute(mx::Element::FILE_PREFIX_ATTRIBUTE);
    return changed;
}

DocumentExportResult ExportDocument(mx::ConstDocumentPtr const &document, DocumentExportOptions const &options)
{
    DocumentExportResult result;
    if (!document) return Fail(result, "export: null document");
    if (options.documentPath.empty()) return Fail(result, "export: documentPath is empty");
    Registry &registry = options.registry ? *options.registry : Registry::global();

    std::error_code ec;
    const fs::path documentFile = fs::absolute(options.documentPath, ec).lexically_normal();
    const fs::path documentDir = documentFile.parent_path();
    fs::path textureDir = fs::path(options.textureDir);
    if (textureDir.is_relative()) textureDir = documentDir / textureDir;
    textureDir = textureDir.lexically_normal();

    // The work copy.
    mx::DocumentPtr work = mx::createDocument();
    work->copyContentFrom(document);
    FlattenFilenames(work);

    // 1. The file name values that resolve to memtex names. Names written
    // with backslashes are read as "/" ones (and rewritten as such if they
    // stay).
    std::vector<Reference> references;
    std::vector<std::string> uris;
    for (mx::ElementPtr const &element : work->traverseTree()) {
        mx::ValueElementPtr value = element->asA<mx::ValueElement>();
        if (!value || value->getType() != "filename" || !value->hasValueString()) continue;
        const std::string authored = value->getValueString();
        const std::string resolved = Normalized(value->getResolvedValueString());
        if (!IsMemtexName(resolved)) continue;
        if (IsMemtexName(authored) && authored != Normalized(authored)) value->setValueString(Normalized(authored));
        Reference ref;
        ref.element = value;
        ref.name = resolved;
        if (resolved.find(kUdim) != std::string::npos) {
            ref.tiles = UdimTiles(resolved, registry);
            if (ref.tiles.empty()) uris.push_back(resolved); // reported as missing
            for (std::string const &tile : ref.tiles) uris.push_back(tile);
        } else {
            uris.push_back(resolved);
        }
        references.push_back(std::move(ref));
    }

    // 2. The textures: lookup, file names, overwrite policy, files.
    TextureExportOptions textures;
    textures.textureDir = textureDir.string();
    textures.format = options.format;
    textures.mips = options.mips;
    textures.mipOptions = options.mipOptions;
    textures.overwrite = options.overwrite;
    textures.skipMissing = options.skipMissing;
    textures.registry = &registry;
    std::vector<std::string> otherOutputs;
    if (options.writeDocument) otherOutputs.push_back(documentFile.string());
    TextureExportResult exported = ExportTextures(uris, textures, documentDir.string(), otherOutputs);
    result.missing = exported.missing;
    if (!exported.ok) return Fail(result, exported.error);
    std::map<std::string, std::string> authoredByUri;
    for (ExportedTexture const &t : exported.textures) authoredByUri[t.uri] = t.authored;

    // 3. The file names in the work copy.
    for (Reference const &ref : references) {
        std::string authored;
        if (ref.tiles.empty()) {
            auto it = authoredByUri.find(ref.name);
            if (it == authoredByUri.end()) continue; // missing, skipped
            authored = it->second;
        } else {
            // Every tile's path with its number replaced by the token must be
            // the same path: the tiles keep one name pattern.
            for (std::string const &tile : ref.tiles) {
                const std::string path = authoredByUri.at(tile);
                const std::string digits = ParseUri(tile)->name.substr(ParseUri(ref.name)->name.find(kUdim), 4);
                const size_t at = path.rfind(digits);
                if (at == std::string::npos)
                    return Fail(result, "export: the file written for " + tile + " lost its UDIM number: " + path);
                const std::string pattern = path.substr(0, at) + kUdim + path.substr(at + 4);
                if (authored.empty()) authored = pattern;
                if (pattern != authored)
                    return Fail(result, "export: the tiles of " + ref.name + " are not written under one name "
                                        "pattern (" + authored + " and " + pattern + ")");
            }
            if (authored.empty()) continue; // no tile published: missing, skipped
        }
        ref.element->setValueString(authored);
        ++result.rewritten;
    }

    // 4. The output document.
    if (options.writeDocument) {
        fs::create_directories(documentDir, ec);
        mx::XmlWriteOptions write;
        write.writeXIncludeEnable = false;
        try {
            mx::writeToXmlFile(work, mx::FilePath(documentFile.string()), &write);
        } catch (std::exception const &e) {
            return Fail(result, "export: cannot write " + documentFile.string() + ": " + e.what());
        }
    }

    result.documentPath = documentFile.string();
    result.textures = std::move(exported.textures);
    result.document = work;
    result.ok = true;
    return result;
}

} // namespace memtex::materialx
