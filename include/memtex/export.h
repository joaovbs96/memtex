// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// Writes published textures to image files. This is the texture half of the
// exporters for USD stages (memtex/usd/export.h) and MaterialX documents
// (memtex/materialx/export.h), usable on its own: give it "memtex:" URIs, get
// one file per distinct texture version and the path each URI maps to.
//
// Nothing is written before every problem that can be found up front is
// known: unpublished textures (unless skipMissing) and, with
// ExportOverwrite::Fail, existing files.

#include "memtex/api.h"
#include "memtex/mips.h"
#include "memtex/texture.h"

#include <cstdint>
#include <string>
#include <vector>

namespace memtex {

enum class ExportFormat {
    Auto, // png for 8 and 16 bit textures, exr for half and float ones
    Png,  // 8 or 16 bit; half and float textures are quantised to 8 bit
    Exr,
    Tiff,
    Tx, // tiled, mip-mapped TIFF written by OpenImageIO's make_texture
};

enum class ExportOverwrite {
    Replace, // write over existing files
    Keep,    // keep an existing texture file and point at it
    Fail,    // fail, before writing anything, when a file already exists
};

struct TextureExportOptions {
    // Directory the texture files are written to (created when missing).
    std::string textureDir;

    ExportFormat format = ExportFormat::Auto;
    // Mip levels in the written file. Exr: the file is mip-mapped. Tx: always
    // mip-mapped. Png and Tiff cannot hold the chain: ignored.
    bool mips = false;
    // Options of the written chain (Tx, and Exr with mips); a field left at
    // its default inherits the texture's own mip options, except a colour
    // conversion or level type its levels already carry (not applied twice).
    // convertFrom and convertTo are given together or not at all. When no
    // field is set the texture's own chain is written as it is; an Exr gets
    // the levels an incomplete chain lacks generated below it.
    MipOptions mipOptions;

    ExportOverwrite overwrite = ExportOverwrite::Replace;
    // false: a "memtex:" path whose texture is not published fails the
    // export, naming every missing path, before anything is written.
    // true: those paths are listed in TextureExportResult::missing.
    bool skipMissing = false;

    // Registry the textures are looked up in (null: Registry::global()).
    Registry *registry = nullptr;
};

struct ExportedTexture {
    std::string uri;  // the "memtex:" path as given
    std::string name; // texture name
    uint64_t version = 0;
    std::string file;      // absolute path written (or kept)
    std::string authored;  // `file` relative to the directory given as relativeTo ("./x" or "../x")
    bool kept = false;     // an existing file was reused (ExportOverwrite::Keep)
};

struct TextureExportResult {
    bool ok = false;
    std::string error; // set when !ok: names every missing texture or existing file
    std::vector<ExportedTexture> textures; // one per distinct URI, sorted by URI
    std::vector<std::string> missing;      // "memtex:" paths not exported (skipMissing)
};

// Writes the textures `uris` name ("memtex:/name" or "memtex:/name?v=3").
// Each distinct (name, version) is written once, named after the texture
// (characters outside [A-Za-z0-9._+-] replaced, ".." parts dropped, so
// nothing leaves textureDir) with the extension of the format; names that
// collide (ignoring case) get a version suffix. `relativeTo` is the directory
// ExportedTexture::authored is relative to. `otherOutputs` are further files
// the caller is about to write; they count for ExportOverwrite::Fail.
MEMTEX_API TextureExportResult ExportTextures(std::vector<std::string> const &uris,
                                              TextureExportOptions const &options, std::string const &relativeTo,
                                              std::vector<std::string> const &otherOutputs = {});

} // namespace memtex
