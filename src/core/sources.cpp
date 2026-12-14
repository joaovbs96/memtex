// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#include "sources.h"

#include <OpenImageIO/filesystem.h>
#include <OpenImageIO/imageio.h>
#include <OpenImageIO/strutil.h>

#include <algorithm>
#include <cctype>

namespace memtex {

// ---------------------------------------------------------------- ImageSource defaults

ImageSource::~ImageSource() = default;

std::optional<LevelView> ImageSource::view(int) const { return std::nullopt; }

bool ImageSource::read(int, PixelType, std::byte *, int64_t, std::string *error) const
{
    if (error) *error = "the source serves its levels only in place";
    return false;
}

std::span<const std::byte> ImageSource::encoded() const { return {}; }

std::string ImageSource::encodedExtension() const { return {}; }

namespace detail {
namespace {

bool Fail(std::string *error, std::string message)
{
    if (error) *error = std::move(message);
    return false;
}

std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

std::string NameExtension(std::string_view name)
{
    const auto slash = name.find_last_of('/');
    const auto dot = name.find_last_of('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) return {};
    return Lower(std::string(name.substr(dot + 1)));
}

// An OpenImageIO format name ("openexr") or an extension ("exr") as the
// extension OpenImageIO and Hio select readers by.
std::string FormatExtension(std::string const &format)
{
    const std::string f = Lower(format);
    // extension_list: "tiff:tif,tiff,tx,...;openexr:exr,sxr,mxr;..."
    for (auto const &entry : OIIO::Strutil::splitsv(OIIO::get_string_attribute("extension_list"), ";")) {
        const auto colon = entry.find(':');
        if (colon == std::string_view::npos || entry.substr(0, colon) != f) continue;
        auto exts = OIIO::Strutil::splitsv(entry.substr(colon + 1), ",");
        if (!exts.empty()) return std::string(exts.front());
    }
    return f;
}

// ---------------------------------------------------------------- raw pixels

class RawSource final : public ImageSource {
public:
    explicit RawSource(RawImage const &raw) : m_raw(raw) {}

    bool describe(ImageInfo &info, std::string *error) const override
    {
        RawImage const &raw = m_raw;
        if (raw.width <= 0 || raw.height <= 0 || raw.channels < 1 || raw.channels > 4 || !raw.pixels)
            return Fail(error, "raw image needs a size, 1-4 channels and pixels");
        const int64_t tight = static_cast<int64_t>(raw.width) * static_cast<int64_t>(PixelTypeSize(raw.type)) *
                              raw.channels;
        if (raw.rowStride < tight) return Fail(error, "row stride smaller than a row of pixels");
        for (size_t i = 0; i < raw.mips.size(); ++i) {
            LevelView const &m = raw.mips[i];
            int w = 0, h = 0;
            MipLevelSize(raw.width, raw.height, static_cast<int>(i) + 1, w, h);
            const int64_t levelTight =
                static_cast<int64_t>(w) * static_cast<int64_t>(PixelTypeSize(raw.type)) * raw.channels;
            if (m.width != w || m.height != h)
                return Fail(error, "mip level " + std::to_string(i + 1) + " is " + std::to_string(m.width) + "x" +
                                       std::to_string(m.height) + ", expected " + std::to_string(w) + "x" +
                                       std::to_string(h));
            if (!m.data || m.rowStride < levelTight)
                return Fail(error, "mip level " + std::to_string(i + 1) + " has no pixels or a short row stride");
        }
        info = {raw.width, raw.height, raw.channels, raw.type, 1 + static_cast<int>(raw.mips.size())};
        return true;
    }

    std::optional<LevelView> view(int level) const override
    {
        if (level == 0)
            return LevelView{static_cast<const std::byte *>(m_raw.pixels), m_raw.width, m_raw.height,
                             m_raw.rowStride, m_raw.tailPadding};
        if (level < 1 || level > static_cast<int>(m_raw.mips.size())) return std::nullopt;
        return m_raw.mips[level - 1];
    }

private:
    RawImage m_raw;
};

// ---------------------------------------------------------------- encoded bytes

class EncodedSource final : public ImageSource {
public:
    EncodedSource(EncodedImage const &e, std::string extension)
        : m_bytes(static_cast<const std::byte *>(e.bytes), e.size), m_extension(std::move(extension)),
          m_hint("memtex." + m_extension)
    {
    }

    bool describe(ImageInfo &info, std::string *error) const override
    {
        OIIO::Filesystem::IOMemReader reader(m_bytes.data(), m_bytes.size());
        auto in = Open(reader, error);
        if (!in) return false;
        OIIO::ImageSpec const spec = in->spec();
        if (spec.nchannels < 1 || spec.nchannels > 4 || spec.depth > 1)
            return Fail(error, "encoded image must be 2D with 1-4 channels");
        int levels = 1;
        while (in->seek_subimage(0, levels)) {
            int w = 0, h = 0;
            MipLevelSize(spec.width, spec.height, levels, w, h);
            // Not a mip chain past here: every level must have level 0's channels.
            if (in->spec().width != w || in->spec().height != h || in->spec().nchannels != spec.nchannels) break;
            ++levels;
        }
        // Pixel types without a memtex equivalent are read as float.
        info = {spec.width, spec.height, spec.nchannels, FromTypeDesc(spec.format).value_or(PixelType::Float),
                levels};
        in->close();
        return true;
    }

    bool read(int level, PixelType type, std::byte *dst, int64_t rowStride, std::string *error) const override
    {
        OIIO::Filesystem::IOMemReader reader(m_bytes.data(), m_bytes.size());
        auto in = Open(reader, error);
        if (!in) return false;
        const int channels = in->spec().nchannels; // level 0's: dst is sized for it
        if (!in->seek_subimage(0, level)) return Fail(error, "no mip level " + std::to_string(level));
        if (in->spec().nchannels != channels)
            return Fail(error, "mip level " + std::to_string(level) + " has a different channel count");
        if (!in->read_image(0, level, 0, channels, ToTypeDesc(type), dst, OIIO::AutoStride, rowStride))
            return Fail(error, "decode failed: " + in->geterror());
        return true;
    }

    std::span<const std::byte> encoded() const override { return m_bytes; }
    std::string encodedExtension() const override { return m_extension; }

private:
    std::unique_ptr<OIIO::ImageInput> Open(OIIO::Filesystem::IOMemReader &reader, std::string *error) const
    {
        // The hint's extension selects the reader; OpenImageIO probes the
        // bytes with the other readers when it does not match.
        auto in = OIIO::ImageInput::open(m_hint, nullptr, &reader);
        if (!in) Fail(error, "cannot decode the encoded bytes as \"" + m_extension + "\": " + OIIO::geterror());
        return in;
    }

    std::span<const std::byte> m_bytes;
    std::string m_extension;
    std::string m_hint;
};

// ---------------------------------------------------------------- ImageBuf

class ImageBufSource final : public ImageSource {
public:
    explicit ImageBufSource(ImageBufImage const &bufs) : m_levels(bufs.levels)
    {
        // Pixel types without a memtex equivalent are read as float.
        if (!m_levels.empty() && m_levels[0])
            m_type = FromTypeDesc(m_levels[0]->spec().format).value_or(PixelType::Float);
    }

    bool describe(ImageInfo &info, std::string *error) const override
    {
        if (m_levels.empty() || !m_levels[0] || !m_levels[0]->initialized())
            return Fail(error, "image buffer source without a level 0");
        OIIO::ImageSpec const &spec = m_levels[0]->spec();
        if (spec.nchannels < 1 || spec.nchannels > 4 || spec.depth > 1)
            return Fail(error, "image buffers must be 2D with 1-4 channels");
        for (size_t i = 1; i < m_levels.size(); ++i) {
            int w = 0, h = 0;
            MipLevelSize(spec.width, spec.height, static_cast<int>(i), w, h);
            auto const &b = m_levels[i];
            if (!b || !b->initialized() || b->spec().width != w || b->spec().height != h ||
                b->spec().nchannels != spec.nchannels)
                return Fail(error, "image buffer level " + std::to_string(i) + " is not " + std::to_string(w) + "x" +
                                       std::to_string(h) + " with " + std::to_string(spec.nchannels) + " channels");
        }
        info = {spec.width, spec.height, spec.nchannels, m_type, static_cast<int>(m_levels.size())};
        return true;
    }

    std::optional<LevelView> view(int level) const override
    {
        if (level < 0 || level >= static_cast<int>(m_levels.size())) return std::nullopt;
        OIIO::ImageBuf const &buf = *m_levels[level];
        if (!buf.localpixels() || buf.spec().format != ToTypeDesc(m_type) || buf.scanline_stride() <= 0 ||
            buf.pixel_stride() != static_cast<OIIO::stride_t>(buf.spec().pixel_bytes()))
            return std::nullopt;
        LevelView v;
        v.data = static_cast<const std::byte *>(buf.localpixels());
        v.width = buf.spec().width;
        v.height = buf.spec().height;
        v.rowStride = buf.scanline_stride();
        return v;
    }

    bool read(int level, PixelType type, std::byte *dst, int64_t rowStride, std::string *error) const override
    {
        OIIO::ImageBuf const &buf = *m_levels[level];
        if (!buf.get_pixels(buf.roi(), ToTypeDesc(type), dst, OIIO::AutoStride, rowStride))
            return Fail(error, "image buffer read failed: " + buf.geterror());
        return true;
    }

private:
    std::vector<std::shared_ptr<const OIIO::ImageBuf>> m_levels;
    PixelType m_type = PixelType::Float;
};

} // namespace

std::shared_ptr<const ImageSource> MakeSource(TextureDesc &desc, std::string_view name, SourceKind &kind,
                                              std::string *error)
{
    if (auto *raw = std::get_if<RawImage>(&desc.source)) {
        kind = SourceKind::Raw;
        const int64_t px = static_cast<int64_t>(PixelTypeSize(raw->type)) * raw->channels;
        if (raw->rowStride == 0) raw->rowStride = raw->width * px;
        for (auto &m : raw->mips)
            if (m.rowStride == 0) m.rowStride = m.width * px;
        return std::make_shared<RawSource>(*raw);
    }
    if (auto *e = std::get_if<EncodedImage>(&desc.source)) {
        kind = SourceKind::Encoded;
        if (!e->bytes || !e->size) {
            Fail(error, "encoded image without bytes");
            return nullptr;
        }
        std::string ext = e->format.empty() ? NameExtension(name) : FormatExtension(e->format);
        if (ext.empty()) {
            Fail(error, "encoded image without a format and the name has no extension");
            return nullptr;
        }
        return std::make_shared<EncodedSource>(*e, std::move(ext));
    }
    if (auto *b = std::get_if<ImageBufImage>(&desc.source)) {
        kind = SourceKind::ImageBuf;
        return std::make_shared<ImageBufSource>(*b);
    }
    kind = SourceKind::Custom;
    auto custom = std::get<std::shared_ptr<const ImageSource>>(desc.source);
    if (!custom) Fail(error, "null image source");
    return custom;
}

} // namespace detail
} // namespace memtex
