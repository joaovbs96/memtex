// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// Writes the memtex textures a USD stage or layer references to files and
// authors a layer whose asset paths point at those files.
//
// Every asset-valued attribute (UsdShade inputs such as UsdUVTexture
// "inputs:file", DomeLight "inputs:texture:file", ...), single values, arrays
// and time samples, is scanned for "memtex:" paths. Each distinct texture
// version found is written once to <outputDir>/<textureDir>/, and the
// output layer carries the same opinions with those paths replaced by paths
// relative to the output layer. The source layers are never modified: the
// output is a copy (ExportLayer) or the flattened stage (ExportStage), and
// an output path that names a layer open in the process fails the export.
// Asset paths that are not "memtex:" paths are left as authored.

#include "memtex/export.h"
#include "memtex/texture.h"

#include <pxr/pxr.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/common.h>

#include <string>
#include <vector>

#if defined(_WIN32)
#if defined(MEMTEXUSD_EXPORTS)
#define MEMTEXUSD_API __declspec(dllexport)
#else
#define MEMTEXUSD_API __declspec(dllimport)
#endif
#else
#define MEMTEXUSD_API __attribute__((visibility("default")))
#endif

namespace memtex::usd {

// The texture file options are those of memtex/export.h.
using ::memtex::ExportFormat;
using ::memtex::ExportOverwrite;
using ::memtex::ExportedTexture;

struct ExportOptions {
    // Directory the output is written under (created when missing).
    std::string outputDir;
    // The output layer: relative to outputDir, or absolute. The file format
    // follows the extension (.usda, .usdc, .usd), or layerFormat when set.
    std::string layerPath = "scene.usda";
    std::string layerFormat; // SdfFileFormat id ("usda", "usdc"); empty: by extension
    // Texture files go to outputDir/textureDir (empty: outputDir itself).
    std::string textureDir = "textures";

    ExportFormat format = ExportFormat::Auto;
    // Mip levels in the written file. Exr: the file is mip-mapped. Tx: always
    // mip-mapped. Png and Tiff cannot hold the chain: ignored.
    bool mips = false;
    // Options of the written chain (Tx, and Exr with mips); a field left at
    // its default inherits the texture's own mip options. A chain the texture
    // already provides is written as it is when no field is set.
    MipOptions mipOptions;

    ExportOverwrite overwrite = ExportOverwrite::Replace;
    // false: a "memtex:" path whose texture is not published fails the
    // export, naming every missing path, before anything is written.
    // true: those paths stay as authored and are listed in ExportResult::missing.
    bool skipMissing = false;

    // Registry the textures are looked up in (empty: the resolver's registry).
    Registry *registry = nullptr;
};

struct ExportResult {
    bool ok = false;
    std::string error; // set when !ok: names every missing texture or existing file
    std::string layerPath; // absolute path of the layer written
    std::vector<ExportedTexture> textures;
    std::vector<std::string> missing; // "memtex:" paths not exported (skipMissing)
    // Number of asset paths rewritten in the layer.
    int rewritten = 0;
};

// Exports a layer's own opinions (sublayers and references are not followed
// and keep their paths).
MEMTEXUSD_API ExportResult ExportLayer(PXR_NS::SdfLayerHandle const &layer, ExportOptions const &options);
// Exports the composed stage as one flattened layer.
MEMTEXUSD_API ExportResult ExportStage(PXR_NS::UsdStageWeakPtr const &stage, ExportOptions const &options);

} // namespace memtex::usd
