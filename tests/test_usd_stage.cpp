// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// "memtex:" textures in USD shading networks, without rendering:
// - a UsdUVTexture network: the authored asset resolves through Ar and the
//   resolved path reads through Hio with the network's colour space, as
//   Storm loads it; a versioned URI reads the version it names;
// - MaterialX image nodes authored in USD: the Hydra material network that
//   UsdImaging builds carries the resolved "memtex:" path, the MaterialX
//   document hdMtlx builds from it keeps the URI, and Hio reads it;
// - .mtlx documents through USD's MaterialX file format plugin, opened as a
//   stage and referenced from a .usda: the URI stays absolute, also with a
//   fileprefix overridden on the image node; a fileprefix that applies to
//   the node is prepended by MaterialX (a documented limitation).

#include "common.h"
#include "shading_cases.h"

#include "memtex/usd/asset.h"

#include <pxr/base/tf/token.h>
#include <pxr/imaging/hd/material.h>
#include <pxr/imaging/hdMtlx/hdMtlx.h>
#include <pxr/imaging/hio/image.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdr/registry.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdShade/shader.h>
#include <pxr/usdImaging/usdImaging/materialParamUtils.h>

#include <MaterialXCore/Document.h>

#include <filesystem>
#include <fstream>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace memtex;
namespace mx = MaterialX;

namespace {

struct Published {
    std::shared_ptr<std::vector<std::byte>> pixels;
    uint64_t version = 0;
};

Published PublishRgba(std::string const &name, uint32_t seed, std::string colorSpace = {})
{
    Published p;
    p.pixels = std::make_shared<std::vector<std::byte>>(test::MakePattern(32, 16, 4, PixelType::UInt8, seed));
    RawImage raw;
    raw.width = 32;
    raw.height = 16;
    raw.channels = 4;
    raw.pixels = p.pixels->data();
    TextureDesc desc;
    desc.source = raw;
    desc.colorSpace = std::move(colorSpace);
    desc.keepAlive = p.pixels;
    p.version = Registry::global().publish(name, std::move(desc));
    return p;
}

HioImage::SourceColorSpace ToHio(std::string const &token)
{
    if (token == "sRGB") return HioImage::SRGB;
    if (token == "raw") return HioImage::Raw;
    return HioImage::Auto;
}

// Opens the path the way Storm's texture loader does and compares level 0
// with the published pixels.
bool ReadsBack(std::string const &path, std::vector<std::byte> const &pixels, HioImage::SourceColorSpace cs,
               HioFormat *format = nullptr)
{
    if (!HioImage::IsSupportedImageFile(path)) return false;
    HioImageSharedPtr image = HioImage::OpenForReading(path, 0, 0, cs);
    if (!image || image->GetWidth() != 32 || image->GetHeight() != 16) return false;
    std::vector<std::byte> out(32 * 16 * 4);
    HioImage::StorageSpec spec;
    spec.width = 32;
    spec.height = 16;
    spec.depth = 1;
    spec.format = image->GetFormat();
    spec.data = out.data();
    if (format) *format = image->GetFormat();
    return image->Read(spec) && out == pixels;
}

void PreviewSurface()
{
    Published a = PublishRgba("stage/a.png", 1);
    for (std::string cs : {"auto", "raw", "sRGB"}) {
        SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
        CHECK(layer->ImportFromString(test::PreviewSurfaceStage("memtex:/stage/a.png", cs)));
        UsdStageRefPtr stage = UsdStage::Open(layer);
        UsdShadeShader tex(stage->GetPrimAtPath(SdfPath("/Looks/M/Tex")));
        SdfAssetPath file;
        CHECK(tex.GetInput(TfToken("file")).Get(&file));
        CHECK_MSG(file.GetResolvedPath() == "memtex:/stage/a.png", "resolved \"%s\"", file.GetResolvedPath().c_str());
        HioFormat format = HioFormatInvalid;
        CHECK_MSG(ReadsBack(file.GetResolvedPath(), *a.pixels, ToHio(cs), &format), "colour space %s", cs.c_str());
        // Untagged 8-bit RGBA counts as sRGB unless the network says raw, as
        // for image files.
        CHECK_MSG((format == HioFormatUNorm8Vec4srgb) == (cs != "raw"), "colour space %s: format %d", cs.c_str(),
                  int(format));
    }

    // A versioned URI names exactly one version, and a new version is a new
    // asset path (the update path for consumers that cache by path).
    Published b = PublishRgba("stage/a.png", 2);
    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    CHECK(layer->ImportFromString(test::PreviewSurfaceStage(MakeUri("stage/a.png", b.version), "raw")));
    UsdStageRefPtr stage = UsdStage::Open(layer);
    UsdShadeInput input = UsdShadeShader(stage->GetPrimAtPath(SdfPath("/Looks/M/Tex"))).GetInput(TfToken("file"));
    SdfAssetPath file;
    input.Get(&file);
    CHECK(file.GetResolvedPath() == MakeUri("stage/a.png", b.version));
    CHECK(ReadsBack(file.GetResolvedPath(), *b.pixels, HioImage::Raw));
    Published c = PublishRgba("stage/a.png", 3);
    input.Set(SdfAssetPath(MakeUri("stage/a.png", c.version)));
    input.Get(&file);
    CHECK(ReadsBack(file.GetResolvedPath(), *c.pixels, HioImage::Raw));
}

// The image node of a Hydra material network built the way UsdImaging builds
// it for a render delegate.
bool MaterialNetwork(UsdStageRefPtr const &stage, HdMaterialNetwork2 &network)
{
    UsdShadeMaterial material(stage->GetPrimAtPath(SdfPath("/Looks/M")));
    UsdShadeShader surface = material.ComputeSurfaceSource({TfToken("mtlx")});
    if (!surface) return false;
    HdMaterialNetworkMap map;
    UsdImagingBuildHdMaterialNetworkFromTerminal(surface.GetPrim(), TfToken("surface"), {TfToken("mtlx")},
                                                 {TfToken("mtlx")}, &map, UsdTimeCode::Default());
    bool isVolume = false;
    network = HdConvertToHdMaterialNetwork2(map, &isVolume);
    return !network.nodes.empty();
}

void MaterialXInUsd()
{
    Published a = PublishRgba("stage/mtlx.png", 4);
    SdrRegistry &sdr = SdrRegistry::GetInstance();
    mx::DocumentPtr libraries = HdMtlxStdLibraries();
    CHECK(libraries != nullptr);
    int ran = 0;
    for (test::MtlxImageCase const &c : test::MtlxImageCases()) {
        if (!sdr.GetShaderNodeByIdentifierAndType(TfToken(c.id), TfToken("mtlx"))) {
            std::printf("%s: not in this MaterialX library, skipped\n", c.id);
            continue;
        }
        ++ran;
        SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
        CHECK(layer->ImportFromString(test::MtlxStage(c, "memtex:/stage/mtlx.png")));
        UsdStageRefPtr stage = UsdStage::Open(layer);
        HdMaterialNetwork2 network;
        CHECK_MSG(MaterialNetwork(stage, network), "%s: no material network", c.id);
        auto it = network.nodes.find(SdfPath("/Looks/M/Image"));
        CHECK_MSG(it != network.nodes.end(), "%s: no image node", c.id);
        if (it == network.nodes.end()) continue;
        // Storm takes the resolved path of the SdfAssetPath parameter.
        VtValue const &file = it->second.parameters[TfToken("file")];
        CHECK_MSG(file.IsHolding<SdfAssetPath>(), "%s: file is not an asset", c.id);
        const SdfAssetPath asset = file.GetWithDefault<SdfAssetPath>();
        CHECK_MSG(asset.GetResolvedPath() == "memtex:/stage/mtlx.png", "%s: resolved \"%s\"", c.id,
                  asset.GetResolvedPath().c_str());
        // Storm reads MaterialX textures raw: the generated shader applies the
        // node's colour space.
        CHECK_MSG(ReadsBack(asset.GetResolvedPath(), *a.pixels, HioImage::Raw), "%s: Hio read", c.id);

        // The MaterialX document hdMtlx generates code from names the URI as
        // authored, with no prefix.
        auto terminal = network.terminals.find(TfToken("surface"));
        CHECK(terminal != network.terminals.end());
        if (terminal == network.terminals.end()) continue;
        HdMtlxTexturePrimvarData data;
        mx::DocumentPtr doc = HdMtlxCreateMtlxDocumentFromHdNetwork(
            network, network.nodes[terminal->second.upstreamNode], terminal->second.upstreamNode,
            SdfPath("/Looks/M"), libraries, &data);
        CHECK_MSG(doc != nullptr, "%s: no MaterialX document", c.id);
        if (!doc) continue;
        bool found = false;
        for (mx::ElementPtr elem : doc->traverseTree()) {
            // Only the network's own nodes, not the imported libraries.
            mx::InputPtr input = elem->asA<mx::Input>();
            if (!input || input->getName() != "file" || !input->getActiveSourceUri().empty() ||
                !input->getParent()->isA<mx::Node>())
                continue;
            found = true;
            CHECK_MSG(input->getValueString() == "memtex:/stage/mtlx.png", "%s: document file \"%s\"", c.id,
                      input->getValueString().c_str());
            if (*c.colorSpace)
                CHECK_MSG(input->getColorSpace() == c.colorSpace, "%s: document colour space \"%s\"", c.id,
                          input->getColorSpace().c_str());
        }
        CHECK_MSG(found, "%s: no file input in the document", c.id);
        std::printf("%s (%s): network and document keep %s\n", c.id, *c.colorSpace ? c.colorSpace : "-",
                    asset.GetResolvedPath().c_str());
    }
    CHECK_MSG(ran > 0, "no MaterialX image node found in Sdr: nothing was checked");
}

// The file input of the image shader usdMtlx makes from a document.
SdfAssetPath MtlxFileInput(UsdStageRefPtr const &stage)
{
    for (UsdPrim prim : stage->Traverse()) {
        UsdShadeShader shader(prim);
        if (!shader) continue;
        if (UsdShadeInput input = shader.GetInput(TfToken("file"))) {
            SdfAssetPath path;
            input.Get(&path);
            return path;
        }
    }
    return {};
}

void MtlxDocuments(std::filesystem::path const &dir)
{
    Published a = PublishRgba("stage/doc.png", 5);
    std::filesystem::create_directories(dir);
    struct Case {
        const char *scope;
        bool expectMem;
    } const cases[] = {{"", true}, {"override", true}, {"document", false}};
    for (Case const &c : cases) {
        const std::string name = std::string("memdoc_") + (*c.scope ? c.scope : "plain");
        const std::filesystem::path mtlx = dir / (name + ".mtlx");
        std::ofstream(mtlx) << test::MtlxDocument("memtex:/stage/doc.png", c.scope);
        const std::filesystem::path usda = dir / (name + ".usda");
        std::ofstream(usda) << test::MtlxReferenceStage(mtlx.filename().string());
        for (std::filesystem::path const &file : {mtlx, usda}) {
            UsdStageRefPtr stage = UsdStage::Open(file.string());
            CHECK_MSG(stage, "cannot open %s", file.string().c_str());
            if (!stage) continue;
            const SdfAssetPath path = MtlxFileInput(stage);
            std::printf("%s: authored \"%s\", resolved \"%s\"\n", file.filename().string().c_str(),
                        path.GetAssetPath().c_str(), path.GetResolvedPath().c_str());
            if (c.expectMem) {
                CHECK_MSG(path.GetAssetPath() == "memtex:/stage/doc.png", "%s: authored \"%s\"",
                          file.filename().string().c_str(), path.GetAssetPath().c_str());
                CHECK_MSG(path.GetResolvedPath() == "memtex:/stage/doc.png", "%s: resolved \"%s\"",
                          file.filename().string().c_str(), path.GetResolvedPath().c_str());
                CHECK(ReadsBack(path.GetResolvedPath(), *a.pixels, HioImage::Raw));
            } else {
                // MaterialX prepends a fileprefix to any filename it does not
                // consider absolute, and "memtex:/..." is not absolute to it.
                CHECK_MSG(path.GetAssetPath() == "textures/memtex:/stage/doc.png", "%s: authored \"%s\"",
                          file.filename().string().c_str(), path.GetAssetPath().c_str());
                CHECK(path.GetResolvedPath().empty());
            }
        }
    }
}

} // namespace

int main(int argc, char **argv)
{
    const std::filesystem::path dir = argc > 1 ? argv[1] : "usd_stage";
    PreviewSurface();
    MaterialXInUsd();
    MtlxDocuments(dir);
    return test::finish("test_usd_stage");
}
