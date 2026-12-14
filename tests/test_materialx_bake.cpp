// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// MaterialX's GLSL TextureBaker with the memtex image loader (needs a GPU and
// OpenGL): an OpenPBR material whose base_color reads a "memtex:" image is
// baked to "memtex:/baked/...", so the baked texture is published instead of
// written to a file. Checks: the baked base_color matches the source pixels,
// the baked document names the published texture, MaterialX loads it back,
// and USD's Ar resolves and opens it in the same process.
//
// Arguments: <MaterialX root containing "libraries">

#include "common.h"

#include "memtex/materialx/image_loader.h"

#include <MaterialXCore/Document.h>
#include <MaterialXFormat/File.h>
#include <MaterialXFormat/Util.h>
#include <MaterialXFormat/XmlIo.h>
#include <MaterialXRenderGlsl/TextureBaker.h>

#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/resolver.h>

#include <algorithm>
#include <cstdlib>

using namespace memtex;
namespace mx = MaterialX;

namespace {

constexpr int kSize = 64;

char const *kDocument = R"(<?xml version="1.0"?>
<materialx version="1.39">
  <nodegraph name="NG_base">
    <image name="base_image" type="color3">
      <input name="file" type="filename" value="memtex:/bake/source.png" colorspace="srgb_texture" />
    </image>
    <output name="base_color_out" type="color3" nodename="base_image" />
  </nodegraph>
  <open_pbr_surface name="SR_memtex" type="surfaceshader">
    <input name="base_color" type="color3" nodegraph="NG_base" output="base_color_out" />
    <input name="specular_roughness" type="float" value="0.4" />
  </open_pbr_surface>
  <surfacematerial name="M_memtex" type="material">
    <input name="surfaceshader" type="surfaceshader" nodename="SR_memtex" />
  </surfacematerial>
</materialx>)";

// Largest per-channel difference over RGB between the source and a baked
// RGBA image, rows optionally flipped.
int MaxDiff(std::vector<uint8_t> const &source, LevelView const &baked, bool flipped)
{
    int worst = 0;
    for (int y = 0; y < kSize; ++y) {
        const int sy = flipped ? kSize - 1 - y : y;
        auto const *row = reinterpret_cast<const uint8_t *>(baked.data + y * baked.rowStride);
        for (int x = 0; x < kSize; ++x)
            for (int c = 0; c < 3; ++c)
                worst = std::max(worst, std::abs(int(row[x * 4 + c]) - int(source[(sy * kSize + x) * 4 + c])));
    }
    return worst;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_materialx_bake <MaterialX root>\n");
        return 2;
    }
    const mx::FileSearchPath searchPath(argv[1]);
    mx::DocumentPtr stdlib = mx::createDocument();
    mx::loadLibraries({"libraries"}, searchPath, stdlib);

    // The source texture: an sRGB pattern without uniform regions.
    auto pixels = std::make_shared<std::vector<uint8_t>>(kSize * kSize * 4);
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            uint8_t *p = pixels->data() + (y * kSize + x) * 4;
            p[0] = uint8_t(x * 4);
            p[1] = uint8_t(y * 4);
            p[2] = uint8_t(test::Hash(uint32_t(y * kSize + x)) & 0xff);
            p[3] = 255;
        }
    RawImage raw;
    raw.width = kSize;
    raw.height = kSize;
    raw.channels = 4;
    raw.pixels = pixels->data();
    TextureDesc desc;
    desc.source = raw;
    desc.colorSpace = "srgb_texture";
    desc.keepAlive = pixels;
    CHECK(Registry::global().publish("bake/source.png", std::move(desc)) != 0);

    mx::DocumentPtr doc = mx::createDocument();
    mx::readFromXmlString(doc, kDocument);
    doc->setDataLibrary(stdlib);
    std::string message;
    CHECK_MSG(doc->validate(&message), "%s", message.c_str());

    // Bake: the baker's image handler gets the memtex loader for reading the
    // source and for saving the baked textures.
    // [doc]
    auto loader = materialx::ImageLoader::create();
    materialx::ImageLoader::SaveOptions save;
    save.colorSpace = "srgb_texture"; // what an 8-bit baker writes for colour outputs
    loader->setSaveOptions(save);
    mx::TextureBakerPtr baker = mx::TextureBakerGlsl::create(kSize, kSize, mx::Image::BaseType::UINT8);
    baker->getImageHandler()->addLoader(loader);
    baker->setOutputImagePath(mx::FilePath("memtex:/baked"));
    std::string documentName;
    mx::DocumentPtr baked = baker->bakeMaterialToDoc(doc, searchPath, "M_memtex", {}, documentName);
    // [/doc]
    CHECK(baked != nullptr);

    for (TexturePtr const &t : Registry::global().list())
        std::printf("published: %s (%dx%dx%d)\n", t->uri().c_str(), t->info().width, t->info().height,
                    t->info().channels);
    // The baker's default file name template: $MATERIAL_$SHADINGMODEL_$INPUT.
    TexturePtr base = Registry::global().find("baked/M_memtex_open_pbr_surface_base_color.png");
    CHECK_MSG(base != nullptr, "the baked base_color was not published");
    if (base) {
        CHECK(base->info().width == kSize && base->info().height == kSize && base->info().channels == 4);
        CHECK(base->info().type == PixelType::UInt8 && base->desc().colorSpace == "srgb_texture");
        auto top = base->topLevel();
        CHECK(top.has_value());
        if (top) {
            const int direct = MaxDiff(*pixels, *top, false), flipped = MaxDiff(*pixels, *top, true);
            std::printf("baked base_color vs source: max diff %d (rows flipped: %d)\n", direct, flipped);
            // The baker samples at texel centres and re-encodes sRGB: 8-bit
            // rounding only.
            CHECK(direct <= 1);
        }
    }

    // The baked document names the published texture; its file name goes
    // through MaterialX's FilePath (native separators), which the loader
    // reads back.
    std::string bakedFile;
    if (baked)
        for (mx::ElementPtr elem : baked->traverseTree())
            if (mx::NodePtr node = elem->asA<mx::Node>(); node && node->getCategory() == "image")
                if (mx::InputPtr file = node->getInput("file")) bakedFile = file->getValueString();
    std::printf("baked document image file: %s\n", bakedFile.c_str());
    CHECK(!bakedFile.empty());
    auto reader = mx::ImageHandler::create(materialx::ImageLoader::create());
    mx::ImagePtr loaded = reader->acquireImage(mx::FilePath(bakedFile));
    CHECK(loaded && base && base->topLevel() && loaded->getResourceBuffer() == base->topLevel()->data);

    // USD in the same process: the published URI resolves through Ar.
    PXR_NS::ArResolver &resolver = PXR_NS::ArGetResolver();
    const std::string uri = MakeUri("baked/M_memtex_open_pbr_surface_base_color.png");
    PXR_NS::ArResolvedPath resolved = resolver.Resolve(uri);
    CHECK(resolved.GetPathString() == uri);
    std::shared_ptr<PXR_NS::ArAsset> asset = resolver.OpenAsset(resolved);
    CHECK(asset && asset->GetSize() == size_t(kSize) * kSize * 4);

    return test::finish("test_materialx_bake");
}
