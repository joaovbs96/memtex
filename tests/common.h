// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once

#include "memtex/texture.h"

#include <OpenImageIO/half.h>

#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace test {

inline int &failures()
{
    static int n = 0;
    return n;
}

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                             \
            ++test::failures();                                                                                        \
        }                                                                                                              \
    } while (0)

#define CHECK_MSG(cond, ...)                                                                                           \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s: ", __FILE__, __LINE__, #cond);                             \
            std::fprintf(stderr, __VA_ARGS__);                                                                         \
            std::fprintf(stderr, "\n");                                                                                \
            ++test::failures();                                                                                        \
        }                                                                                                              \
    } while (0)

inline int finish(char const *name)
{
    if (failures()) {
        std::fprintf(stderr, "%s: %d check(s) failed\n", name, failures());
        return 1;
    }
    std::printf("%s: all checks passed\n", name);
    return 0;
}

// Comparison against OpenImageIO's results (make_texture, TextureSystem).
//
// memtex builds with -ffp-contract=off. On x86-64 OpenImageIO's arithmetic is
// not contracted either, so mip levels and lookups match bit for bit, and the
// tests require that. On other targets (arm64 compilers fuse multiply-add by
// default, and a package manager's OpenImageIO is built with it) the same
// filters round differently in the last place: integer levels differ by a
// code value or two and float results by about 1e-6 relative. There the tests
// accept u8/u16/half level values within 2 codes, float values within 1e-5
// relative, and lookups within 1e-5 relative.
#if defined(__x86_64__) || defined(_M_X64)
inline constexpr bool kBitExactPlatform = true;
#else
inline constexpr bool kBitExactPlatform = false;
#endif

inline bool SameValue(float a, float b)
{
    if (kBitExactPlatform) return std::memcmp(&a, &b, sizeof(float)) == 0;
    return std::fabs(a - b) <= 1e-5f * std::fmax(1.0f, std::fmax(std::fabs(a), std::fabs(b)));
}

inline bool SameLookup(float const *a, float const *b, int channels)
{
    for (int k = 0; k < channels; ++k)
        if (!SameValue(a[k], b[k])) return false;
    return true;
}

// Number of differing values between two runs of `count` values of `type`.
inline size_t CountLevelMismatches(std::byte const *a, std::byte const *b, size_t count, memtex::PixelType type)
{
    size_t bad = 0;
    if (kBitExactPlatform) {
        const size_t n = count * memtex::PixelTypeSize(type);
        for (size_t i = 0; i < n; ++i) bad += a[i] != b[i];
        return bad;
    }
    for (size_t i = 0; i < count; ++i) {
        switch (type) {
        case memtex::PixelType::UInt8: {
            bad += std::abs(int(a[i]) - int(b[i])) > 2;
            break;
        }
        case memtex::PixelType::UInt16:
        case memtex::PixelType::Half: {
            uint16_t x, y;
            std::memcpy(&x, a + 2 * i, 2);
            std::memcpy(&y, b + 2 * i, 2);
            bad += std::abs(int(x) - int(y)) > 2;
            break;
        }
        case memtex::PixelType::Float: {
            float x, y;
            std::memcpy(&x, a + 4 * i, 4);
            std::memcpy(&y, b + 4 * i, 4);
            bad += !SameValue(x, y);
            break;
        }
        }
    }
    return bad;
}

inline uint32_t Hash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

// Deterministic test pattern: gradients, a sharp edge and noise, so filters
// see both smooth regions and high frequencies. Float data leaves [0, 1].
inline float PatternValue(int x, int y, int c, int w, int h, uint32_t seed)
{
    const float u = (x + 0.5f) / w, v = (y + 0.5f) / h;
    const float noise = (Hash(seed * 7919u + (uint32_t(y) * 65537u + uint32_t(x)) * 4u + uint32_t(c)) & 0xffff) /
                        65535.0f;
    const float edge = ((x / 7 + y / 5) & 1) ? 0.8f : 0.1f;
    switch (c) {
    case 0: return 0.5f * u + 0.3f * noise + 0.2f * edge;
    case 1: return 0.6f * v + 0.4f * noise;
    case 2: return 0.5f * edge + 0.5f * noise * u;
    default: return 0.25f + 0.75f * noise * v; // alpha-like
    }
}

inline std::vector<std::byte> MakePattern(int w, int h, int c, memtex::PixelType type, uint32_t seed,
                                          int64_t rowStride = 0)
{
    const size_t px = memtex::PixelTypeSize(type) * c;
    if (!rowStride) rowStride = static_cast<int64_t>(w * px);
    std::vector<std::byte> data(static_cast<size_t>(rowStride) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int k = 0; k < c; ++k) {
                float f = PatternValue(x, y, k, w, h, seed);
                std::byte *p = data.data() + y * rowStride + x * px + k * memtex::PixelTypeSize(type);
                switch (type) {
                case memtex::PixelType::UInt8: {
                    uint8_t v = static_cast<uint8_t>(std::lround(std::fmin(1.0f, f) * 255.0f));
                    std::memcpy(p, &v, 1);
                    break;
                }
                case memtex::PixelType::UInt16: {
                    uint16_t v = static_cast<uint16_t>(std::lround(std::fmin(1.0f, f) * 65535.0f));
                    std::memcpy(p, &v, 2);
                    break;
                }
                case memtex::PixelType::Half: {
                    half v = half(f * 3.0f - 0.25f);
                    std::memcpy(p, &v, 2);
                    break;
                }
                case memtex::PixelType::Float: {
                    float v = k == 3 ? f : f * 4.0f - 0.5f;
                    std::memcpy(p, &v, 4);
                    break;
                }
                }
            }
    return data;
}

} // namespace test
