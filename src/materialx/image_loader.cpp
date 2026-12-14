// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#include "memtex/materialx/image_loader.h"

#include <MaterialXRender/Image.h>

#include <cstring>

namespace memtex::materialx {

namespace mx = MaterialX;

std::shared_ptr<ImageLoader> ImageLoader::create(Registry *registry, mx::StringSet extensions)
{
    return std::make_shared<ImageLoader>(registry, std::move(extensions));
}

ImageLoader::ImageLoader(Registry *registry, mx::StringSet extensions)
    : m_registry(registry ? registry : &Registry::global())
{
    if (extensions.empty())
        extensions = {"memtex",
                      BMP_EXTENSION,
                      EXR_EXTENSION,
                      HDR_EXTENSION,
                      JPG_EXTENSION,
                      JPEG_EXTENSION,
                      PNG_EXTENSION,
                      TGA_EXTENSION,
                      TIF_EXTENSION,
                      TIFF_EXTENSION,
                      TX_EXTENSION};
    _extensions = std::move(extensions);
}

mx::ImagePtr ImageLoader::loadImage(const mx::FilePath &filePath)
{
    // FilePath splits on separators; the POSIX form gives the URI back. A
    // fileprefix or search path in front of the name is ignored.
    auto uri = ParseUriInPath(filePath.asString(mx::FilePath::FormatPosix));
    if (!uri) return nullptr;
    TexturePtr texture = uri->version ? m_registry->find(uri->name, uri->version) : m_registry->find(uri->name);
    if (!texture) return nullptr;
    std::optional<LevelView> top = texture->topLevel();
    if (!top) {
        texture->levels(); // encoded bytes: decodes level 0 once per version
        top = texture->topLevel();
    }
    if (!top) return nullptr;

    mx::Image::BaseType base = mx::Image::BaseType::UINT8;
    switch (texture->info().type) {
    case PixelType::UInt8: base = mx::Image::BaseType::UINT8; break;
    case PixelType::UInt16: base = mx::Image::BaseType::UINT16; break;
    case PixelType::Half: base = mx::Image::BaseType::HALF; break;
    case PixelType::Float: base = mx::Image::BaseType::FLOAT; break;
    }
    const unsigned channels = static_cast<unsigned>(texture->info().channels);
    mx::ImagePtr image = mx::Image::create(static_cast<unsigned>(top->width), static_cast<unsigned>(top->height),
                                           channels, base);
    const size_t rowBytes = static_cast<size_t>(top->width) * texture->pixelBytes();
    if (top->rowStride == static_cast<int64_t>(rowBytes)) {
        // MaterialX images take a mutable pointer; the deallocator keeps the
        // version alive instead of freeing anything.
        image->setResourceBuffer(const_cast<std::byte *>(top->data));
        image->setResourceBufferDeallocator([texture](void *) { (void)texture; });
    } else {
        image->createResourceBuffer();
        auto *dst = static_cast<std::byte *>(image->getResourceBuffer());
        for (int y = 0; y < top->height; ++y)
            std::memcpy(dst + y * rowBytes, top->data + y * top->rowStride, rowBytes);
        CountCopy(rowBytes * top->height);
    }
    return image;
}

namespace {
std::optional<PixelType> FromBaseType(mx::Image::BaseType base)
{
    switch (base) {
    case mx::Image::BaseType::UINT8: return PixelType::UInt8;
    case mx::Image::BaseType::UINT16: return PixelType::UInt16;
    case mx::Image::BaseType::HALF: return PixelType::Half;
    case mx::Image::BaseType::FLOAT: return PixelType::Float;
    default: return std::nullopt; // INT8, INT16: no memtex pixel type
    }
}
} // namespace

bool ImageLoader::saveImage(const mx::FilePath &filePath, mx::ConstImagePtr image, bool verticalFlip)
{
    auto uri = ParseUriInPath(filePath.asString(mx::FilePath::FormatPosix));
    if (!uri || uri->version || !image || !image->getResourceBuffer()) return false;
    auto type = FromBaseType(image->getBaseType());
    const int width = static_cast<int>(image->getWidth()), height = static_cast<int>(image->getHeight());
    const int channels = static_cast<int>(image->getChannelCount());
    if (!type || width <= 0 || height <= 0 || channels < 1 || channels > 4) return false;
    SaveOptions const options = saveOptions();

    // MaterialX images are tightly packed.
    const size_t rowBytes = static_cast<size_t>(image->getRowStride());
    auto const *src = static_cast<const std::byte *>(image->getResourceBuffer());
    RawImage raw;
    raw.width = width;
    raw.height = height;
    raw.channels = channels;
    raw.type = *type;
    TextureDesc desc;
    if (options.share && !verticalFlip) {
        raw.pixels = src;
        raw.rowStride = static_cast<int64_t>(rowBytes);
        desc.keepAlive = image;
    } else {
        PixelBuffer buffer = AllocatePixels(width, height, channels, *type);
        for (int y = 0; y < height; ++y)
            std::memcpy(buffer.data() + y * buffer.rowStride, src + (verticalFlip ? height - 1 - y : y) * rowBytes,
                        rowBytes);
        CountCopy(rowBytes * height);
        raw.pixels = buffer.data();
        raw.rowStride = buffer.rowStride;
        raw.tailPadding = buffer.tailPadding;
        desc.keepAlive = buffer.memory;
    }
    desc.source = std::move(raw);
    desc.colorSpace = options.colorSpace;
    desc.alpha = options.alpha;
    desc.mips = options.mips;
    const uint64_t version = m_registry->publish(uri->name, std::move(desc));
    if (!version) return false;
    std::lock_guard lock(m_mutex);
    m_lastSaved = version;
    return true;
}

void ImageLoader::setSaveOptions(SaveOptions options)
{
    std::lock_guard lock(m_mutex);
    m_save = std::move(options);
}

ImageLoader::SaveOptions ImageLoader::saveOptions() const
{
    std::lock_guard lock(m_mutex);
    return m_save;
}

uint64_t ImageLoader::lastSavedVersion() const
{
    std::lock_guard lock(m_mutex);
    return m_lastSaved;
}

} // namespace memtex::materialx
