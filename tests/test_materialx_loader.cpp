// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// The MaterialXRender image loader: "memtex:" file names through a MaterialX
// ImageHandler (no GPU), level 0 shared with the version when its rows are
// tight, a copy otherwise, pixel types, cache refresh for new versions,
// lifetime, a filename read from a MaterialX document, and saving images to
// "memtex:" paths (published instead of written: copied by default, flipped,
// shared on request, read back through the handler), and UDIM tile sets: the
// <UDIM> token of a file name resolved to each tile through MaterialX's string
// resolver (as renderers do for a UDIM set), every tile read by the handler.

#include "common.h"

#include "memtex/materialx/image_loader.h"

#include <MaterialXCore/Document.h>
#include <MaterialXFormat/XmlIo.h>
#include <MaterialXRender/Image.h>

#include <algorithm>

using namespace memtex;
namespace mx = MaterialX;

namespace {

struct Host {
    PixelBuffer buffer;
    uint64_t version = 0;
};

Host Publish(std::string const &name, int w, int h, int c, PixelType type, uint32_t seed, bool *released = nullptr)
{
    Host host;
    host.buffer = AllocatePixels(w, h, c, type);
    auto pattern = test::MakePattern(w, h, c, type, seed);
    std::memcpy(host.buffer.data(), pattern.data(), pattern.size());
    RawImage raw;
    raw.width = w;
    raw.height = h;
    raw.channels = c;
    raw.type = type;
    raw.pixels = host.buffer.data();
    raw.rowStride = host.buffer.rowStride;
    raw.tailPadding = host.buffer.tailPadding;
    TextureDesc desc;
    desc.source = raw;
    desc.keepAlive = host.buffer.memory;
    if (released) desc.onRelease = [released] { *released = true; };
    host.version = Registry::global().publish(name, std::move(desc));
    return host;
}

void ZeroCopyAndTypes()
{
    auto handler = mx::ImageHandler::create(materialx::ImageLoader::create());
    struct Case {
        PixelType type;
        mx::Image::BaseType base;
    } const cases[] = {{PixelType::UInt8, mx::Image::BaseType::UINT8},
                       {PixelType::UInt16, mx::Image::BaseType::UINT16},
                       {PixelType::Half, mx::Image::BaseType::HALF},
                       {PixelType::Float, mx::Image::BaseType::FLOAT}};
    for (auto const &c : cases) {
        const std::string name = "mx/type" + std::to_string(int(c.type)) + ".png";
        Host host = Publish(name, 40, 24, 3, c.type, 1);
        mx::ImagePtr image = handler->acquireImage(mx::FilePath("memtex:/" + name));
        CHECK(image && image->getWidth() == 40 && image->getHeight() == 24 && image->getChannelCount() == 3);
        if (!image) continue;
        CHECK(image->getBaseType() == c.base);
        CHECK(image->getResourceBuffer() == host.buffer.data()); // tight rows: shared
    }

    // A prefix in front of the name (fileprefix, search path) is ignored.
    {
        Host host = Publish("mx/prefixed.png", 16, 8, 3, PixelType::UInt8, 4);
        auto loader = materialx::ImageLoader::create();
        for (char const *path : {"textures/memtex:/mx/prefixed.png", "C:/lib/memtex:/mx/prefixed.png",
                                 "textures\\memtex:\\mx\\prefixed.png"}) {
            mx::ImagePtr image = loader->loadImage(mx::FilePath(path));
            CHECK(image && image->getWidth() == 16);
            if (image) CHECK(image->getResourceBuffer() == host.buffer.data());
        }
        // acquireImage falls back to a uniform image when no loader reads the
        // file: check that this is the published one.
        mx::ImagePtr acquired = handler->acquireImage(mx::FilePath("textures/memtex:/mx/prefixed.png"));
        CHECK(acquired && acquired->getWidth() == 16 && acquired->getResourceBuffer() == host.buffer.data());
    }

    // A strided level is copied once into the image.
    auto pixels = std::make_shared<std::vector<std::byte>>(test::MakePattern(10, 6, 4, PixelType::UInt8, 2, 48));
    RawImage raw;
    raw.width = 10;
    raw.height = 6;
    raw.channels = 4;
    raw.pixels = pixels->data();
    raw.rowStride = 48;
    TextureDesc desc;
    desc.source = raw;
    desc.keepAlive = pixels;
    Registry::global().publish("mx/strided.memtex", desc);
    ResetStats();
    mx::ImagePtr image = handler->acquireImage(mx::FilePath("memtex:/mx/strided.memtex"));
    CHECK(image && image->getResourceBuffer() != pixels->data() && GetStats().copies == 1);
    if (image) {
        bool same = true;
        for (int y = 0; y < 6; ++y)
            same &= !std::memcmp(static_cast<std::byte *>(image->getResourceBuffer()) + y * 40,
                                 pixels->data() + y * 48, 40);
        CHECK(same);
    }

    // Not a memtex: name or not published: the loader declines.
    auto loader = materialx::ImageLoader::create();
    CHECK(!loader->loadImage(mx::FilePath("memtex:/mx/missing.png")));
    CHECK(!loader->loadImage(mx::FilePath("textures/file.png")));
}

void UpdatesAndLifetime()
{
    auto handler = mx::ImageHandler::create(materialx::ImageLoader::create());
    bool v1Released = false;
    Host v1 = Publish("mx/cam.png", 16, 16, 4, PixelType::UInt8, 3, &v1Released);
    mx::ImagePtr a = handler->acquireImage(mx::FilePath("memtex:/mx/cam.png"));
    CHECK(a && a->getResourceBuffer() == v1.buffer.data());
    Host v2 = Publish("mx/cam.png", 16, 16, 4, PixelType::UInt8, 4);
    // The handler caches by file name until told otherwise.
    CHECK(handler->acquireImage(mx::FilePath("memtex:/mx/cam.png")) == a);
    handler->clearImageCache();
    mx::ImagePtr b = handler->acquireImage(mx::FilePath("memtex:/mx/cam.png"));
    CHECK(b && b->getResourceBuffer() == v2.buffer.data());
    // The image held version 1 alive; dropping it releases the version.
    v1.buffer = {};
    CHECK(!v1Released);
    a.reset();
    CHECK(v1Released);
    // A pinned version through the loader directly.
    auto loader = materialx::ImageLoader::create();
    mx::ImagePtr pinned = loader->loadImage(mx::FilePath(MakeUri("mx/cam.png", v2.version)));
    CHECK(pinned && pinned->getResourceBuffer() == v2.buffer.data());
}

void FromDocument()
{
    Host host = Publish("mx/doc.png", 8, 8, 3, PixelType::UInt8, 5);
    mx::DocumentPtr doc = mx::createDocument();
    mx::readFromXmlString(doc, R"(<?xml version="1.0"?>
<materialx version="1.39">
  <image name="plain" type="color3">
    <input name="file" type="filename" value="memtex:/mx/doc.png" />
  </image>
  <nodegraph name="prefixed" fileprefix="textures/">
    <image name="image" type="color3">
      <input name="file" type="filename" value="memtex:/mx/doc.png" />
    </image>
    <image name="override" type="color3" fileprefix="">
      <input name="file" type="filename" value="memtex:/mx/doc.png" />
    </image>
  </nodegraph>
</materialx>)");
    auto load = [&](mx::NodePtr node) {
        mx::InputPtr file = node->getInput("file");
        const std::string resolved = file->getResolvedValueString();
        std::printf("%s: resolved file name \"%s\"\n", node->getNamePath().c_str(), resolved.c_str());
        return materialx::ImageLoader::create()->loadImage(mx::FilePath(resolved));
    };
    mx::ImagePtr plain = load(doc->getNode("plain"));
    CHECK(plain && plain->getResourceBuffer() == host.buffer.data());
    mx::NodeGraphPtr graph = doc->getNodeGraph("prefixed");
    // MaterialX prepends the fileprefix in scope to filenames it does not see
    // as absolute ("textures/memtex:/..."); the loader ignores the prefix.
    CHECK(load(graph->getNode("image")) != nullptr);
    CHECK(load(graph->getNode("override")) != nullptr);
}

mx::ImagePtr MakeImage(unsigned w, unsigned h, unsigned c, mx::Image::BaseType base, uint32_t seed)
{
    mx::ImagePtr image = mx::Image::create(w, h, c, base);
    image->createResourceBuffer();
    std::vector<std::byte> pattern = test::MakePattern(int(w), int(h), int(c),
                                                       base == mx::Image::BaseType::UINT8    ? PixelType::UInt8
                                                       : base == mx::Image::BaseType::UINT16 ? PixelType::UInt16
                                                       : base == mx::Image::BaseType::HALF   ? PixelType::Half
                                                                                             : PixelType::Float,
                                                       seed);
    // INT8 images get a part of a float pattern: any bytes do.
    std::memcpy(image->getResourceBuffer(), pattern.data(),
                std::min(pattern.size(), size_t(image->getRowStride()) * image->getHeight()));
    return image;
}

bool SameRows(TexturePtr const &texture, mx::ConstImagePtr const &image, bool flipped)
{
    auto top = texture ? texture->topLevel() : std::nullopt;
    if (!top || top->width != int(image->getWidth()) || top->height != int(image->getHeight())) return false;
    const size_t row = image->getRowStride();
    auto const *src = static_cast<const std::byte *>(image->getResourceBuffer());
    for (int y = 0; y < top->height; ++y) {
        const int sy = flipped ? top->height - 1 - y : y;
        if (std::memcmp(top->data + y * top->rowStride, src + sy * row, row)) return false;
    }
    return true;
}

void Saving()
{
    auto loader = materialx::ImageLoader::create();
    auto handler = mx::ImageHandler::create(loader);

    // Every memtex pixel type: published as a copy, the writer may reuse its
    // image afterwards.
    struct Case {
        mx::Image::BaseType base;
        PixelType type;
    } const cases[] = {{mx::Image::BaseType::UINT8, PixelType::UInt8},
                       {mx::Image::BaseType::UINT16, PixelType::UInt16},
                       {mx::Image::BaseType::HALF, PixelType::Half},
                       {mx::Image::BaseType::FLOAT, PixelType::Float}};
    for (auto const &c : cases) {
        mx::ImagePtr image = MakeImage(24, 10, 4, c.base, 11);
        const std::string name = "baked/type" + std::to_string(int(c.type)) + ".png";
        ResetStats();
        CHECK(handler->saveImage(mx::FilePath("memtex:/" + name), image));
        TexturePtr t = Registry::global().find(name);
        CHECK(t && t->info().type == c.type && t->info().channels == 4);
        CHECK(t && loader->lastSavedVersion() == t->version());
        CHECK(SameRows(t, image, false));
        CHECK(t && t->topLevel()->data != image->getResourceBuffer());
        CHECK(GetStats().copies == 1);
        // Changing the image after saving leaves the published version alone.
        std::memset(image->getResourceBuffer(), 0, image->getRowStride() * image->getHeight());
        CHECK(!SameRows(t, image, false));
    }

    // Vertical flip, 3 channels, read back through the handler.
    mx::ImagePtr rgb = MakeImage(9, 7, 3, mx::Image::BaseType::UINT8, 12);
    CHECK(handler->saveImage(mx::FilePath("memtex:/baked/flipped.png"), rgb, true));
    CHECK(SameRows(Registry::global().find("baked/flipped.png"), rgb, true));
    mx::ImagePtr back = handler->acquireImage(mx::FilePath("memtex:/baked/flipped.png"));
    CHECK(back && back->getWidth() == 9 && back->getHeight() == 7 && back->getChannelCount() == 3);

    // Shared: the version holds the image instead of copying it.
    materialx::ImageLoader::SaveOptions share;
    share.share = true;
    share.colorSpace = "srgb_texture";
    loader->setSaveOptions(share);
    mx::ImagePtr held = MakeImage(16, 16, 4, mx::Image::BaseType::UINT8, 13);
    std::weak_ptr<mx::Image> watch = held;
    ResetStats();
    CHECK(handler->saveImage(mx::FilePath("memtex:/baked/shared.png"), held));
    TexturePtr shared = Registry::global().find("baked/shared.png");
    CHECK(shared && shared->topLevel()->data == held->getResourceBuffer() && GetStats().copies == 0);
    CHECK(shared && shared->desc().colorSpace == "srgb_texture");
    held.reset();
    CHECK(!watch.expired()); // held by the version
    shared.reset();
    Registry::global().remove("baked/shared.png");
    CHECK(watch.expired());
    // A flip still copies.
    mx::ImagePtr flippedShare = MakeImage(4, 4, 1, mx::Image::BaseType::FLOAT, 14);
    CHECK(handler->saveImage(mx::FilePath("memtex:/baked/shared_flip.exr"), flippedShare, true));
    CHECK(SameRows(Registry::global().find("baked/shared_flip.exr"), flippedShare, true));
    loader->setSaveOptions({});

    // Declined: other paths, pinned versions, INT8 images, invalid names.
    CHECK(!loader->saveImage(mx::FilePath("textures/out.png"), rgb, false));
    CHECK(!loader->saveImage(mx::FilePath("memtex:/baked/flipped.png?v=3"), rgb, false));
    CHECK(!loader->saveImage(mx::FilePath("memtex:/baked/int8.png"), MakeImage(2, 2, 1, mx::Image::BaseType::INT8, 1),
                             false));
    CHECK(!loader->saveImage(mx::FilePath("memtex:/baked/bad#name.png"), rgb, false));
    CHECK(!Registry::global().find("baked/int8.png"));
}

void UdimTiles()
{
    // Tiles published under their own names, one per UDIM number.
    Host t1 = Publish("mx/udim.1001.png", 16, 16, 3, PixelType::UInt8, 21);
    Host t2 = Publish("mx/udim.1002.png", 16, 16, 3, PixelType::UInt8, 22);
    Host t3 = Publish("mx/udim.1011.png", 16, 16, 3, PixelType::UInt8, 23);
    mx::DocumentPtr doc = mx::createDocument();
    mx::readFromXmlString(doc, R"(<?xml version="1.0"?>
<materialx version="1.39">
  <image name="tiles" type="color3">
    <input name="file" type="filename" value="memtex:/mx/udim.&lt;UDIM&gt;.png" />
  </image>
</materialx>)");
    mx::NodePtr node = doc->getNode("tiles");
    mx::InputPtr file = node->getInput("file");
    const std::string raw = file->getResolvedValueString();
    CHECK_MSG(raw == "memtex:/mx/udim.<UDIM>.png", "unresolved name: %s", raw.c_str());

    auto handler = mx::ImageHandler::create(materialx::ImageLoader::create());
    struct Tile {
        const char *id;
        Host *host;
    } const tiles[] = {{"1001", &t1}, {"1002", &t2}, {"1011", &t3}};
    for (Tile const &t : tiles) {
        mx::StringResolverPtr resolver = file->createStringResolver();
        resolver->setUdimString(t.id);
        const std::string resolved = file->getResolvedValueString(resolver);
        std::printf("UDIM %s: resolved file name \"%s\"\n", t.id, resolved.c_str());
        mx::ImagePtr image = handler->acquireImage(mx::FilePath(resolved));
        CHECK_MSG(image && image->getWidth() == 16 && image->getResourceBuffer() == t.host->buffer.data(),
                  "tile %s is not the published one", t.id);
    }
    // The token itself names no texture: the loader declines it.
    CHECK(!materialx::ImageLoader::create()->loadImage(mx::FilePath(raw)));
}

} // namespace

int main()
{
    ZeroCopyAndTypes();
    UpdatesAndLifetime();
    FromDocument();
    Saving();
    UdimTiles();
    return test::finish("test_materialx_loader");
}
