// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// Writes the memtex textures a MaterialX document references to files and
// writes a copy of the document whose file names point at those files.
//
// Every input, parameter and nodedef default of type "filename" is looked at,
// at any depth (nodegraphs, nodedefs and their implementations in the
// document). The document is flattened first (FlattenFilenames): every
// fileprefix is applied to the names it covers, except memtex names, and
// removed; a name that then is "memtex:/<name>" is exported.
// The backslash form a TextureBaker writes on Windows ("memtex:\dir\a.png")
// is read as the same name. The rewritten value is relative to the output
// document. Other file names keep their flattened value.
//
// A name with a "<UDIM>" token exports every published tile (names that
// match it with a four digit number) and keeps the token in the new path.
//
// The input document is not modified: the output is a copy. Included files
// are not written as includes: the output document is self-contained.

#include "memtex/export.h"

#include <MaterialXCore/Document.h>
#include <MaterialXFormat/File.h>

#include <string>
#include <vector>

#if defined(_WIN32)
#if defined(MEMTEXMATERIALX_EXPORTS)
#define MEMTEXMATERIALX_API __declspec(dllexport)
#else
#define MEMTEXMATERIALX_API __declspec(dllimport)
#endif
#else
#define MEMTEXMATERIALX_API __attribute__((visibility("default")))
#endif

namespace memtex::materialx {

// The texture file options are those of memtex/export.h.
using ::memtex::ExportFormat;
using ::memtex::ExportOverwrite;
using ::memtex::ExportedTexture;

struct DocumentExportOptions {
    // The output .mtlx, absolute or relative to the working directory. Its
    // directory is created when missing; file names in the document are
    // relative to it.
    std::string documentPath = "material.mtlx";
    // Texture files go here: relative to the document's directory, or
    // absolute (empty: the document's directory itself).
    std::string textureDir = "textures";
    // false: rewrite the copy (DocumentExportResult::document) and the
    // textures, but do not write the document file.
    bool writeDocument = true;

    ExportFormat format = ExportFormat::Auto;
    bool mips = false;
    MipOptions mipOptions;
    ExportOverwrite overwrite = ExportOverwrite::Replace;
    // false: a "memtex:" name whose texture is not published fails the
    // export, naming every missing name, before anything is written.
    // true: those names stay as authored (backslashes read as "/") and are
    // listed in DocumentExportResult::missing.
    bool skipMissing = false;

    // Registry the textures are looked up in (null: Registry::global()).
    Registry *registry = nullptr;
};

struct DocumentExportResult {
    bool ok = false;
    std::string error;        // set when !ok: names every missing texture or existing file
    std::string documentPath; // absolute path of the document (written unless writeDocument is false)
    // One per distinct file written, with UDIM sets as one entry per tile
    // (uri and authored name the tile).
    std::vector<ExportedTexture> textures;
    std::vector<std::string> missing; // "memtex:" names not exported (skipMissing)
    int rewritten = 0;                // file name values rewritten
    MaterialX::DocumentPtr document;  // the rewritten copy
};

// Applies the fileprefix attributes to the filename values of a document, in
// place, like MaterialX's flattenFilenames, and removes the attributes. Unlike
// it, a value that already is complete is left unprefixed: "memtex:" names (a
// memtex name is complete, so a prefix would only break it), other URIs
// ("scheme:" with two or more letters) and absolute paths. A prefixed relative
// path that exists in `searchPath` is replaced by the path found there. Every
// input, parameter and nodedef default of type "filename" is visited, at any
// depth. Returns the number of values that changed.
// ExportDocument calls this first, on its copy.
MEMTEXMATERIALX_API int FlattenFilenames(MaterialX::DocumentPtr doc,
                                         MaterialX::FileSearchPath const &searchPath = {});

MEMTEXMATERIALX_API DocumentExportResult ExportDocument(MaterialX::ConstDocumentPtr const &document,
                                                        DocumentExportOptions const &options);

} // namespace memtex::materialx
