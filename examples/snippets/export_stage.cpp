// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Writes the memtex textures of a stage to files and a layer that points at
// them. Shown in docs/export.md.

#include "common_pixels.h"

#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/shader.h>

#include <cstdio>
#include <filesystem>

PXR_NAMESPACE_USING_DIRECTIVE

void report(std::string const &error) { std::fprintf(stderr, "export failed: %s\n", error.c_str()); }

// [doc]
#include <memtex/usd/export.h>

bool SaveShot(UsdStageRefPtr const &stage)
{
    memtex::usd::ExportOptions options;
    options.outputDir = "out/shot";
    options.layerPath = "shot.usda";            // relative to outputDir, or absolute
    options.format = memtex::usd::ExportFormat::Auto; // png (8/16 bit) or exr (half/float)
    memtex::usd::ExportResult result = memtex::usd::ExportStage(stage, options);
    if (!result.ok) report(result.error);
    return result.ok;
}
// [/doc]

int main()
{
    if (!snippets::PublishSolid("albedo.png", 8, 8, 200)) return 1;
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdShadeShader texture = UsdShadeShader::Define(stage, SdfPath("/World/Material/Albedo"));
    texture.CreateIdAttr(VtValue(TfToken("UsdUVTexture")));
    texture.CreateInput(TfToken("file"), SdfValueTypeNames->Asset).Set(SdfAssetPath("memtex:/albedo.png"));
    if (!SaveShot(stage)) return 1;
    const bool ok = std::filesystem::exists("out/shot/shot.usda") && std::filesystem::exists("out/shot/textures/albedo.png");
    std::printf("exported: %s\n", ok ? "ok" : "files missing");
    return ok ? 0 : 1;
}
