// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// ExportLayer / ExportStage: see memtex/usd/export.h.

#include "memtex/usd/export.h"

#include "memtex/usd/asset.h"

#include <pxr/base/tf/token.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/stage.h>

#include <filesystem>
#include <functional>
#include <map>

PXR_NAMESPACE_USING_DIRECTIVE
namespace fs = std::filesystem;

namespace memtex::usd {
namespace {

// Calls fn on every SdfAssetPath authored in the layer (default values, array
// elements and time samples of attributes). fn returns true when it changed
// the path; the value is then written back.
void VisitAssetPaths(SdfLayerHandle const &layer, std::function<bool(SdfAssetPath &)> const &fn)
{
    std::vector<SdfPath> properties;
    layer->Traverse(SdfPath::AbsoluteRootPath(), [&](SdfPath const &path) {
        if (path.IsPropertyPath()) properties.push_back(path);
    });
    auto visitValue = [&](VtValue &value) {
        bool changed = false;
        if (value.IsHolding<SdfAssetPath>()) {
            SdfAssetPath p = value.UncheckedGet<SdfAssetPath>();
            if (fn(p)) {
                value = p;
                changed = true;
            }
        } else if (value.IsHolding<VtArray<SdfAssetPath>>()) {
            VtArray<SdfAssetPath> a = value.UncheckedGet<VtArray<SdfAssetPath>>();
            bool any = false;
            for (SdfAssetPath &p : a) any = fn(p) || any;
            if (any) {
                value = a;
                changed = true;
            }
        }
        return changed;
    };
    for (SdfPath const &path : properties) {
        VtValue value;
        if (layer->HasField(path, SdfFieldKeys->Default, &value) && visitValue(value))
            layer->SetField(path, SdfFieldKeys->Default, value);
        for (double t : layer->ListTimeSamplesForPath(path)) {
            VtValue sample;
            if (layer->QueryTimeSample(path, t, &sample) && visitValue(sample)) layer->SetTimeSample(path, t, sample);
        }
    }
}

ExportResult Fail(ExportResult result, std::string message)
{
    result.ok = false;
    result.error = std::move(message);
    return result;
}

// `work` is a private copy; its asset paths are rewritten in place.
ExportResult ExportWork(SdfLayerHandle const &work, ExportOptions const &options)
{
    ExportResult result;
    if (options.outputDir.empty()) return Fail(result, "export: outputDir is empty");

    std::error_code ec;
    const fs::path outputDir = fs::absolute(options.outputDir, ec);
    fs::path layerFile = fs::path(options.layerPath.empty() ? "scene.usda" : options.layerPath);
    if (layerFile.is_relative()) layerFile = outputDir / layerFile;
    layerFile = layerFile.lexically_normal();
    const fs::path layerDir = layerFile.parent_path();
    const fs::path textureDir =
        (options.textureDir.empty() ? outputDir : outputDir / options.textureDir).lexically_normal();

    // The output layer is checked before any texture is written.
    SdfFileFormatConstPtr format;
    if (!options.layerFormat.empty()) {
        format = SdfFileFormat::FindById(TfToken(options.layerFormat));
        if (!format) return Fail(result, "export: unknown layer format '" + options.layerFormat + "'");
    }
    const std::string layerId = layerFile.generic_string();
    // A layer open at the output path (a source layer, or one the host holds)
    // would be rewritten in place: refuse instead.
    if (SdfLayer::Find(layerId))
        return Fail(result, "export: layer " + layerId + " is open in this process; export to another path");

    // 1. The texture paths the layer authors.
    std::vector<std::string> uris;
    VisitAssetPaths(work, [&](SdfAssetPath &p) {
        if (p.GetAssetPath().rfind("memtex:", 0) == 0) uris.push_back(p.GetAssetPath());
        return false;
    });

    // 2. The textures: lookup, file names, overwrite policy, files.
    TextureExportOptions textures;
    textures.textureDir = textureDir.string();
    textures.format = options.format;
    textures.mips = options.mips;
    textures.mipOptions = options.mipOptions;
    textures.overwrite = options.overwrite;
    textures.skipMissing = options.skipMissing;
    textures.registry = options.registry ? options.registry : &ResolverRegistry();
    TextureExportResult exported = ExportTextures(uris, textures, layerDir.string(), {layerFile.string()});
    result.missing = exported.missing;
    if (!exported.ok) return Fail(result, exported.error);
    fs::create_directories(layerDir, ec);
    std::map<std::string, std::string> authoredByUri;
    for (ExportedTexture const &t : exported.textures) authoredByUri[t.uri] = t.authored;

    // 3. The paths in the work copy.
    VisitAssetPaths(work, [&](SdfAssetPath &p) {
        auto it = authoredByUri.find(p.GetAssetPath());
        if (it == authoredByUri.end()) return false;
        p = SdfAssetPath(it->second);
        ++result.rewritten;
        return true;
    });

    // 4. The output layer.
    SdfLayerRefPtr output = format ? SdfLayer::CreateNew(format, layerId) : SdfLayer::CreateNew(layerId);
    if (!output) return Fail(result, "export: cannot create layer " + layerId);
    output->TransferContent(work);
    if (!output->Save()) return Fail(result, "export: cannot save layer " + layerId);

    result.layerPath = layerFile.string();
    result.textures = std::move(exported.textures);
    result.ok = true;
    return result;
}

} // namespace

ExportResult ExportLayer(SdfLayerHandle const &layer, ExportOptions const &options)
{
    if (!layer) return Fail({}, "export: null layer");
    SdfLayerRefPtr work = SdfLayer::CreateAnonymous();
    work->TransferContent(layer);
    return ExportWork(work, options);
}

ExportResult ExportStage(UsdStageWeakPtr const &stage, ExportOptions const &options)
{
    if (!stage) return Fail({}, "export: null stage");
    // Flatten() builds a new anonymous layer; the stage's layers stay as they are.
    SdfLayerRefPtr work = stage->Flatten();
    if (!work) return Fail({}, "export: cannot flatten the stage");
    return ExportWork(work, options);
}

} // namespace memtex::usd
