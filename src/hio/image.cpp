// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// HioImage plugin for memtex textures (extension "memtex": the resolver reports
// it for every source whose pixels are in memory, whatever the name ends with).
//
// Opens through Ar, so the asset is the version the resolver picked; serves
// mip > 0 only when the version has (or will build) that level, and fails
// otherwise, which makes Storm stop asking and build mips on the GPU.

#include "memtex/usd/asset.h"

#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/tf/type.h>
#include <pxr/imaging/hio/image.h>
#include <pxr/usd/ar/resolvedPath.h>
#include <pxr/usd/ar/resolver.h>

#include <algorithm>
#include <cstring>

PXR_NAMESPACE_OPEN_SCOPE

class HioMemtex_Image final : public HioImage {
public:
    using Base = HioImage;

    bool Read(StorageSpec const &storage) override { return ReadCropped(0, 0, 0, 0, storage); }
    bool ReadCropped(int cropTop, int cropBottom, int cropLeft, int cropRight, StorageSpec const &storage) override;
    bool Write(StorageSpec const &, VtDictionary const &) override { return false; }

    std::string const &GetFilename() const override { return m_filename; }
    int GetWidth() const override { return m_level.width; }
    int GetHeight() const override { return m_level.height; }
    HioFormat GetFormat() const override;
    int GetBytesPerPixel() const override { return static_cast<int>(m_pixelBytes); }
    int GetNumMipLevels() const override { return m_levelCount; }
    bool IsColorSpaceSRGB() const override { return m_srgb; }
    bool GetMetadata(TfToken const &, VtValue *) const override { return false; }
    bool GetSamplerMetadata(HioAddressDimension, HioAddressMode *) const override { return false; }

protected:
    bool _OpenForReading(std::string const &filename, int subimage, int mip, SourceColorSpace sourceColorSpace,
                         bool suppressErrors) override;
    bool _OpenForWriting(std::string const &) override { return false; }

private:
    std::string m_filename;
    memtex::TexturePtr m_texture;
    memtex::LevelView m_level;
    memtex::PixelType m_type = memtex::PixelType::UInt8;
    size_t m_pixelBytes = 0;
    int m_channels = 0;
    int m_levelCount = 0;
    bool m_srgb = false;
};

TF_REGISTRY_FUNCTION(TfType)
{
    using Image = HioMemtex_Image;
    TfType t = TfType::Define<Image, TfType::Bases<Image::Base>>();
    t.SetFactory<HioImageFactory<Image>>();
}

namespace {
enum class Encoding { Unknown, Srgb, Linear };

// The colour space names a host gives: anything that says sRGB (and not
// linear) is sRGB-encoded; any other name ("raw", "lin_rec709", "acescg",
// ...) is not.
Encoding EncodingOf(std::string const &colorSpace)
{
    if (colorSpace.empty()) return Encoding::Unknown;
    const std::string cs = TfStringToLower(colorSpace);
    return TfStringContains(cs, "srgb") && !TfStringContains(cs, "lin") ? Encoding::Srgb : Encoding::Linear;
}
} // namespace

bool HioMemtex_Image::_OpenForReading(std::string const &filename, int subimage, int mip,
                                      SourceColorSpace sourceColorSpace, bool suppressErrors)
{
    m_filename = filename;
    if (subimage != 0) return false;
    std::shared_ptr<ArAsset> asset = ArGetResolver().OpenAsset(ArResolvedPath(filename));
    if (auto mem = std::dynamic_pointer_cast<memtex::usd::Asset>(asset)) m_texture = mem->texture();
    if (!m_texture) {
        // Another resolver wrapped the asset: look the name up directly.
        if (auto uri = memtex::ParseUriInPath(filename)) {
            memtex::Registry &registry = memtex::usd::ResolverRegistry();
            m_texture = uri->version ? registry.find(uri->name, uri->version) : registry.find(uri->name);
        }
    }
    if (!m_texture) {
        if (!suppressErrors) TF_RUNTIME_ERROR("memtex: \"%s\" is not published", filename.c_str());
        return false;
    }
    m_channels = m_texture->info().channels;
    m_levelCount = m_texture->levelCount();
    if (mip < 0 || mip >= m_levelCount) return false; // Storm then builds the mips itself.

    std::optional<memtex::LevelView> top = (mip == 0 && !m_texture->convertsTopLevel())
                                               ? m_texture->topLevel()
                                               : std::optional<memtex::LevelView>();
    if (top) {
        m_level = *top;
        m_type = m_texture->info().type;
    } else {
        // Builds the chain once per version (lazy, shared with other consumers).
        auto levels = m_texture->levels();
        if (mip >= static_cast<int>(levels.size())) return false;
        m_level = levels[mip];
        m_type = m_texture->levelType();
    }
    m_pixelBytes = memtex::PixelTypeSize(m_type) * m_channels;
    // As Hio's file readers do: SRGB and Raw requests win; with Auto, the
    // host's colour space decides, and untagged 8-bit RGB / RGBA counts as
    // sRGB (Hio's guess for image files without a gamma hint).
    const Encoding encoding = EncodingOf(top ? m_texture->desc().colorSpace : m_texture->levelColorSpace());
    const bool autoSrgb = encoding == Encoding::Srgb ||
                          (encoding == Encoding::Unknown && (m_channels == 3 || m_channels == 4));
    m_srgb = m_type == memtex::PixelType::UInt8 &&
             (sourceColorSpace == HioImage::SRGB || (sourceColorSpace == HioImage::Auto && autoSrgb));
    return true;
}

HioFormat HioMemtex_Image::GetFormat() const
{
    static const HioFormat u8[] = {HioFormatUNorm8, HioFormatUNorm8Vec2, HioFormatUNorm8Vec3, HioFormatUNorm8Vec4};
    static const HioFormat u8s[] = {HioFormatUNorm8srgb, HioFormatUNorm8Vec2srgb, HioFormatUNorm8Vec3srgb,
                                    HioFormatUNorm8Vec4srgb};
    static const HioFormat u16[] = {HioFormatUInt16, HioFormatUInt16Vec2, HioFormatUInt16Vec3, HioFormatUInt16Vec4};
    static const HioFormat f16[] = {HioFormatFloat16, HioFormatFloat16Vec2, HioFormatFloat16Vec3,
                                    HioFormatFloat16Vec4};
    static const HioFormat f32[] = {HioFormatFloat32, HioFormatFloat32Vec2, HioFormatFloat32Vec3,
                                    HioFormatFloat32Vec4};
    const int i = std::clamp(m_channels, 1, 4) - 1;
    switch (m_type) {
    case memtex::PixelType::UInt8: return m_srgb ? u8s[i] : u8[i];
    case memtex::PixelType::UInt16: return u16[i];
    case memtex::PixelType::Half: return f16[i];
    case memtex::PixelType::Float: return f32[i];
    }
    return HioFormatInvalid;
}

// One row copy per output row (the copy HioImage's API requires: Storm owns
// the destination). A smaller target, as Storm asks for under a texture
// memory budget, is filled by nearest sampling.
bool HioMemtex_Image::ReadCropped(int cropTop, int cropBottom, int cropLeft, int cropRight,
                                  StorageSpec const &storage)
{
    if (!storage.data || storage.width <= 0 || storage.height <= 0) return false;
    // No format conversion: the target must have this image's texel layout
    // (sRGB and linear variants of the same layout are fine).
    if (HioGetDataSizeOfFormat(storage.format) != HioGetDataSizeOfFormat(GetFormat())) return false;
    const int srcW = m_level.width - cropLeft - cropRight;
    const int srcH = m_level.height - cropTop - cropBottom;
    if (srcW <= 0 || srcH <= 0) return false;
    const size_t px = m_pixelBytes;
    const size_t dstRow = static_cast<size_t>(storage.width) * px;
    auto *dst = static_cast<std::byte *>(storage.data);
    for (int y = 0; y < storage.height; ++y) {
        const int sy = cropTop + static_cast<int>(static_cast<int64_t>(y) * srcH / storage.height);
        const std::byte *srcRow = m_level.data + static_cast<int64_t>(sy) * m_level.rowStride;
        std::byte *out = dst + static_cast<size_t>(storage.flipped ? storage.height - 1 - y : y) * dstRow;
        if (storage.width == srcW) {
            std::memcpy(out, srcRow + cropLeft * px, dstRow);
        } else {
            for (int x = 0; x < storage.width; ++x) {
                const int sx = cropLeft + static_cast<int>(static_cast<int64_t>(x) * srcW / storage.width);
                std::memcpy(out + x * px, srcRow + sx * px, px);
            }
        }
    }
    memtex::CountCopy(dstRow * storage.height);
    return true;
}

PXR_NAMESPACE_CLOSE_SCOPE
