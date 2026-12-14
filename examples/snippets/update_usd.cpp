// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Updates a texture that a UsdUVTexture shows by authoring the new version's
// URI. Shown in docs/publishing.md.

#include "common_pixels.h"

#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/shader.h>

#include <cstdio>

PXR_NAMESPACE_USING_DIRECTIVE

int main()
{
    memtex::Registry &registry = memtex::Registry::global();
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdShadeShader textureShader = UsdShadeShader::Define(stage, SdfPath("/World/Material/Albedo"));
    textureShader.CreateIdAttr(VtValue(TfToken("UsdUVTexture")));
    textureShader.CreateInput(TfToken("file"), SdfValueTypeNames->Asset)
        .Set(SdfAssetPath(memtex::MakeUri("cam0.png", snippets::PublishSolid("cam0.png", 8, 8, 0))));
    memtex::TextureDesc desc = snippets::SolidDesc(8, 8, 255); // the new pixels

    // [doc]
    uint64_t v = registry.publish("cam0.png", std::move(desc));
    textureShader.GetInput(TfToken("file")).Set(SdfAssetPath(memtex::MakeUri("cam0.png", v)));
    // [/doc]

    SdfAssetPath path;
    textureShader.GetInput(TfToken("file")).Get(&path);
    const std::string resolved = ArGetResolver().Resolve(path.GetAssetPath());
    std::printf("authored %s, resolved '%s'\n", path.GetAssetPath().c_str(), resolved.c_str());
    return v != 0 && path.GetAssetPath() == "memtex:/cam0.png?v=" + std::to_string(v) && !resolved.empty() ? 0 : 1;
}
