// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#include "memtex/mips.h"

#include "memory.h"

#include <OpenImageIO/color.h>
#include <OpenImageIO/filter.h>
#include <OpenImageIO/imagebufalgo.h>
#include <OpenImageIO/imageio.h>
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace memtex {
namespace {

constexpr float kHalfMax = 65504.0f;
constexpr int kRowsPerTask = 16;

// A float level: tight rows (stride in floats), owned or aliasing the input.
struct FloatLevel {
    std::shared_ptr<std::byte> memory; // null when aliasing
    const float *data = nullptr;
    int width = 0, height = 0;
    int64_t stride = 0; // floats per row

    float *mutableData() const { return const_cast<float *>(data); }
};

FloatLevel NewFloatLevel(int width, int height, int channels)
{
    FloatLevel level;
    level.width = width;
    level.height = height;
    level.stride = static_cast<int64_t>(width) * channels;
    level.memory = detail::AllocateAligned(static_cast<size_t>(level.stride) * height * sizeof(float));
    level.data = reinterpret_cast<const float *>(level.memory.get());
    return level;
}

void ParallelRows(int height, auto &&rows)
{
    tbb::parallel_for(tbb::blocked_range<int>(0, height, kRowsPerTask),
                      [&](tbb::blocked_range<int> const &r) { rows(r.begin(), r.end()); });
}

// Converts with OpenImageIO's own routine, so the values equal what
// ImageBuf::copy_pixels and ImageOutput writes produce.
bool Convert(int channels, int width, int height, void const *src, OIIO::TypeDesc srcType, int64_t srcStride,
             void *dst, OIIO::TypeDesc dstType, int64_t dstStride)
{
    const OIIO::stride_t srcPixel = static_cast<OIIO::stride_t>(srcType.size() * channels);
    const OIIO::stride_t dstPixel = static_cast<OIIO::stride_t>(dstType.size() * channels);
    bool ok = true;
    std::atomic<bool> failed = false;
    ParallelRows(height, [&](int y0, int y1) {
        auto const *s = static_cast<std::byte const *>(src) + static_cast<int64_t>(y0) * srcStride;
        auto *d = static_cast<std::byte *>(dst) + static_cast<int64_t>(y0) * dstStride;
        if (!OIIO::convert_image(channels, width, y1 - y0, 1, s, srcType, srcPixel, srcStride, OIIO::AutoStride, d,
                                 dstType, dstPixel, dstStride, OIIO::AutoStride))
            failed = true;
    });
    ok = !failed;
    CountCopy(static_cast<size_t>(width) * height * dstPixel);
    return ok;
}

FloatLevel ToFloat(LevelView const &level, PixelType type, int channels, bool forceCopy)
{
    const size_t pixelBytes = PixelTypeSize(type) * channels;
    if (type == PixelType::Float && !forceCopy && level.rowStride % sizeof(float) == 0) {
        FloatLevel alias;
        alias.data = reinterpret_cast<const float *>(level.data);
        alias.width = level.width;
        alias.height = level.height;
        alias.stride = level.rowStride / static_cast<int64_t>(sizeof(float));
        return alias;
    }
    FloatLevel out = NewFloatLevel(level.width, level.height, channels);
    Convert(channels, level.width, level.height, level.data, ToTypeDesc(type), level.rowStride, out.mutableData(),
            OIIO::TypeFloat, out.stride * static_cast<int64_t>(sizeof(float)));
    (void)pixelBytes;
    return out;
}

// make_texture's resize_block: resize_block_2pass when both source dimensions
// are even, otherwise resize_block_ (interppixel_NDC_clamped + bilerp). The
// arithmetic follows OpenImageIO (Apache-2.0) operation for operation.
void BoxDownsample(FloatLevel const &src, FloatLevel &dst, int channels)
{
    const bool halve = src.width % 2 == 0 && src.height % 2 == 0;
    const float xscale = 1.0f / static_cast<float>(dst.width);
    const float yscale = 1.0f / static_cast<float>(dst.height);
    ParallelRows(dst.height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            float *d = dst.mutableData() + static_cast<int64_t>(y) * dst.stride;
            if (halve) {
                const float *s0 = src.data + static_cast<int64_t>(2 * y) * src.stride;
                const float *s1 = s0 + src.stride;
                for (int x = 0; x < dst.width; ++x) {
                    for (int c = 0; c < channels; ++c) {
                        const int64_t a = static_cast<int64_t>(2 * x) * channels + c;
                        const float top = 0.5f * (s0[a] + s0[a + channels]);
                        const float bottom = 0.5f * (s1[a] + s1[a + channels]);
                        d[static_cast<int64_t>(x) * channels + c] = 0.5f * (top + bottom);
                    }
                }
                continue;
            }
            const float t = (static_cast<float>(y) + 0.5f) * yscale + 0.0f;
            for (int x = 0; x < dst.width; ++x) {
                const float s = (static_cast<float>(x) + 0.5f) * xscale + 0.0f;
                float fx = 0.0f + s * static_cast<float>(src.width);
                float fy = 0.0f + t * static_cast<float>(src.height);
                fx -= 0.5f;
                fy -= 0.5f;
                const float floorX = std::floor(fx), floorY = std::floor(fy);
                const int xt = static_cast<int>(floorX), yt = static_cast<int>(floorY);
                const float xfrac = fx - floorX, yfrac = fy - floorY;
                auto texel = [&](int tx, int ty) {
                    tx = std::clamp(tx, 0, src.width - 1);
                    ty = std::clamp(ty, 0, src.height - 1);
                    return src.data + static_cast<int64_t>(ty) * src.stride + static_cast<int64_t>(tx) * channels;
                };
                const float *p0 = texel(xt, yt), *p1 = texel(xt + 1, yt);
                const float *p2 = texel(xt, yt + 1), *p3 = texel(xt + 1, yt + 1);
                const float s1 = 1.0f - xfrac, t1 = 1.0f - yfrac;
                float *out = d + static_cast<int64_t>(x) * channels;
                for (int c = 0; c < channels; ++c)
                    out[c] = t1 * (p0[c] * s1 + p1[c] * xfrac) + yfrac * (p2[c] * s1 + p3[c] * xfrac);
            }
        }
    });
}

OIIO::ImageBuf WrapFloat(FloatLevel const &level, int channels)
{
    OIIO::ImageSpec spec(level.width, level.height, channels, OIIO::TypeFloat);
    const size_t bytes = (static_cast<size_t>(level.stride) * (level.height - 1) +
                          static_cast<size_t>(level.width) * channels) *
                         sizeof(float);
    auto *origin = reinterpret_cast<std::byte *>(level.mutableData());
    return OIIO::ImageBuf(spec, OIIO::span<std::byte>(origin, bytes), origin,
                          static_cast<OIIO::stride_t>(channels * sizeof(float)),
                          static_cast<OIIO::stride_t>(level.stride * sizeof(float)));
}

// make_texture's setup_filter: the filter's recommended width, scaled up only
// when enlarging.
OIIO::Filter2D *MakeFilter(std::string const &name, int dstWidth, int dstHeight, int srcWidth, int srcHeight)
{
    const float wratio = static_cast<float>(dstWidth) / static_cast<float>(srcWidth);
    const float hratio = static_cast<float>(dstHeight) / static_cast<float>(srcHeight);
    const float w = std::max(1.0f, wratio), h = std::max(1.0f, hratio);
    for (int i = 0, e = OIIO::Filter2D::num_filters(); i < e; ++i) {
        OIIO::FilterDesc d;
        OIIO::Filter2D::get_filterdesc(i, &d);
        if (name == d.name) return OIIO::Filter2D::create(name, w * d.width, h * d.width);
    }
    return nullptr;
}

bool FilterDownsample(FloatLevel const &src, FloatLevel &dst, int channels, std::string const &filterName,
                      std::string *error)
{
    std::unique_ptr<OIIO::Filter2D, void (*)(OIIO::Filter2D *)> filter(
        MakeFilter(filterName, dst.width, dst.height, src.width, src.height), OIIO::Filter2D::destroy);
    if (!filter) {
        if (error) *error = "unknown filter \"" + filterName + "\"";
        return false;
    }
    const OIIO::ImageBuf srcBuf = WrapFloat(src, channels);
    OIIO::ImageBuf dstBuf = WrapFloat(dst, channels);
    std::atomic<bool> failed = false;
    // Rows split across TBB tasks; each task runs OpenImageIO single-threaded.
    // resize computes every destination pixel independently of the ROI, so the
    // split does not change the result.
    ParallelRows(dst.height, [&](int y0, int y1) {
        OIIO::ROI roi(0, dst.width, y0, y1, 0, 1, 0, channels);
        const OIIO::Filter2D *f = filter.get();
        if (!OIIO::ImageBufAlgo::resize(dstBuf, srcBuf, {OIIO::make_pv("filterptr", f)}, roi, 1)) failed = true;
    });
    if (failed && error) *error = "resize failed: " + dstBuf.geterror();
    return !failed;
}

// ImageBufAlgo::clamp(x, x, -HALF_MAX, HALF_MAX, clampalpha01 = true).
void ClampForHalf(FloatLevel &level, int channels, int alphaChannel)
{
    ParallelRows(level.height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            float *row = level.mutableData() + static_cast<int64_t>(y) * level.stride;
            for (int x = 0; x < level.width; ++x)
                for (int c = 0; c < channels; ++c) {
                    float &v = row[static_cast<int64_t>(x) * channels + c];
                    v = c == alphaChannel ? std::clamp(v, 0.0f, 1.0f) : std::clamp(v, -kHalfMax, kHalfMax);
                }
        }
    });
}

bool ColorConvert(FloatLevel &level, int channels, std::string const &from, std::string const &to,
                  std::string *error)
{
    OIIO::ColorConfig config;
    auto processor = config.createColorProcessor(from, to);
    if (!processor) {
        if (error) *error = "cannot convert from \"" + from + "\" to \"" + to + "\": " + config.geterror();
        return false;
    }
    OIIO::ImageBuf buf = WrapFloat(level, channels);
    std::atomic<bool> failed = false;
    ParallelRows(level.height, [&](int y0, int y1) {
        OIIO::ROI roi(0, level.width, y0, y1, 0, 1, 0, channels);
        if (!OIIO::ImageBufAlgo::colorconvert(buf, buf, processor.get(), false, roi, 1)) failed = true;
    });
    CountCopy(static_cast<size_t>(level.width) * level.height * channels * sizeof(float));
    if (failed && error) *error = "colour conversion failed: " + buf.geterror();
    return !failed;
}

// Stores a float working level as a chain level of `type`.
LevelView Store(FloatLevel const &work, int channels, PixelType type, MipChain &chain)
{
    LevelView view;
    view.width = work.width;
    view.height = work.height;
    if (type == PixelType::Float && work.memory) {
        chain.storage.push_back(work.memory);
        view.data = reinterpret_cast<const std::byte *>(work.data);
        view.rowStride = work.stride * static_cast<int64_t>(sizeof(float));
        view.tailPadding = detail::kTailPadding;
        return view;
    }
    const size_t pixelBytes = PixelTypeSize(type) * channels;
    view.rowStride = static_cast<int64_t>(pixelBytes) * work.width;
    auto memory = detail::AllocateAligned(static_cast<size_t>(view.rowStride) * work.height);
    Convert(channels, work.width, work.height, work.data, OIIO::TypeFloat,
            work.stride * static_cast<int64_t>(sizeof(float)), memory.get(), ToTypeDesc(type), view.rowStride);
    view.data = memory.get();
    view.tailPadding = detail::kTailPadding;
    chain.storage.push_back(std::move(memory));
    return view;
}

} // namespace

int MipLevelCount(int width, int height)
{
    int n = 1;
    while (width > 1 || height > 1) {
        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
        ++n;
    }
    return n;
}

void MipLevelSize(int width, int height, int level, int &levelWidth, int &levelHeight)
{
    for (int i = 0; i < level; ++i) {
        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
    }
    levelWidth = width;
    levelHeight = height;
}

bool IsKnownFilter(std::string_view name)
{
    if (name == "box") return true;
    for (int i = 0, e = OIIO::Filter2D::num_filters(); i < e; ++i) {
        OIIO::FilterDesc d;
        OIIO::Filter2D::get_filterdesc(i, &d);
        if (name == d.name) return true;
    }
    return false;
}

bool BuildMipChain(MipChainInput const &input, MipChainOptions const &options, MipChain &chain, std::string *error)
{
    chain = {};
    if (input.levels.empty() || input.channels < 1 || input.channels > 4) {
        if (error) *error = "invalid mip chain input";
        return false;
    }
    const PixelType outType = options.levelType.value_or(input.type);
    const bool convertColor =
        !options.convertFrom.empty() && !options.convertTo.empty() && options.convertFrom != options.convertTo;
    const bool copyTop = convertColor || outType != input.type;
    const int channels = input.channels;
    // A 2- or 4-channel image has its alpha last, as OpenImageIO's default
    // channel names give it.
    const int alphaChannel = channels == 4 ? 3 : (channels == 2 ? 1 : -1);
    chain.type = outType;

    // Levels kept as provided: [0, keep).
    int keep = 1;
    if (!copyTop && !options.regenerate && options.keepProvided) keep = static_cast<int>(input.levels.size());
    for (int i = 0; i < keep; ++i) chain.levels.push_back(input.levels[i]);
    const int total = MipLevelCount(input.levels[0].width, input.levels[0].height);
    if (keep >= total && !copyTop) return true;

    const bool needOwnedWork = convertColor || outType == PixelType::Half;
    FloatLevel work = ToFloat(input.levels[keep - 1], input.type, channels, needOwnedWork);
    if (convertColor && !ColorConvert(work, channels, options.convertFrom, options.convertTo, error)) return false;
    if (outType == PixelType::Half) ClampForHalf(work, channels, alphaChannel);
    if (copyTop) {
        chain.levels[0] = Store(work, channels, outType, chain);
        chain.topConverted = true;
    }

    const bool box = options.filter.empty() || options.filter == "box";
    for (int level = keep; level < total; ++level) {
        FloatLevel next = NewFloatLevel(work.width > 1 ? work.width / 2 : 1, work.height > 1 ? work.height / 2 : 1,
                                        channels);
        if (box)
            BoxDownsample(work, next, channels);
        else if (!FilterDownsample(work, next, channels, options.filter, error))
            return false;
        if (outType == PixelType::Half) ClampForHalf(next, channels, alphaChannel);
        chain.levels.push_back(Store(next, channels, outType, chain));
        work = std::move(next);
    }
    return true;
}

} // namespace memtex
