// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// Images compared against OpenImageIO's make_texture.

#include "memtex/texture.h"

#include <optional>
#include <string>

namespace test {

struct MipCase {
    char const *id;
    int width, height, channels;
    memtex::PixelType type;
    char const *filter;                       // maketx:filtername
    char const *convertFrom = "";             // maketx:incolorspace
    char const *convertTo = "";               // maketx:outcolorspace
    std::optional<memtex::PixelType> levelType; // configspec.format (maketx -d)
};

using memtex::PixelType;

inline MipCase const kMipCases[] = {
    // Box (make_texture's default), power-of-two, odd and non-power-of-two sizes.
    {"box_u8_256x256_c4", 256, 256, 4, PixelType::UInt8, "box"},
    {"box_u8_301x177_c3", 301, 177, 3, PixelType::UInt8, "box"},
    {"box_u8_129x67_c1", 129, 67, 1, PixelType::UInt8, "box"},
    {"box_u8_64x1_c2", 64, 1, 2, PixelType::UInt8, "box"},
    {"box_u8_1000x6_c3", 1000, 6, 3, PixelType::UInt8, "box"},
    {"box_u16_333x222_c3", 333, 222, 3, PixelType::UInt16, "box"},
    {"box_f16_120x90_c3", 120, 90, 3, PixelType::Half, "box"},
    {"box_f32_200x120_c2", 200, 120, 2, PixelType::Float, "box"},
    {"box_f32_97x255_c4", 97, 255, 4, PixelType::Float, "box"},
    {"box_f32_1x37_c1", 1, 37, 1, PixelType::Float, "box"},
    // High-quality filters, each level from the previous float level.
    {"lanczos3_u8_301x177_c3", 301, 177, 3, PixelType::UInt8, "lanczos3"},
    {"lanczos3_f32_256x128_c4", 256, 128, 4, PixelType::Float, "lanczos3"},
    {"blackmanharris_f32_97x255_c4", 97, 255, 4, PixelType::Float, "blackman-harris"},
    {"mitchell_u8_256x256_c4", 256, 256, 4, PixelType::UInt8, "mitchell"},
    {"gaussian_f32_200x120_c2", 200, 120, 2, PixelType::Float, "gaussian"},
    {"catmullrom_u16_333x222_c3", 333, 222, 3, PixelType::UInt16, "catmull-rom"},
    {"triangle_u8_129x67_c1", 129, 67, 1, PixelType::UInt8, "triangle"},
    // Colour conversion of uint8 sRGB data (maketx --colorconvert), and type changes.
    {"srgb2lin_u8_160x96_c3_half", 160, 96, 3, PixelType::UInt8, "box", "sRGB", "linear", PixelType::Half},
    {"srgb2lin_u8_160x96_c4_u8", 160, 96, 4, PixelType::UInt8, "box", "sRGB", "linear", std::nullopt},
    {"u8_to_float_box_77x50_c3", 77, 50, 3, PixelType::UInt8, "box", "", "", PixelType::Float},
};

// TIFF has no half pixels (OpenImageIO writes them as float), so chains of
// half levels are compared with an OpenEXR .exr written by make_texture.
inline bool UsesExr(MipCase const &c) { return c.levelType.value_or(c.type) == PixelType::Half; }
inline std::string ReferenceName(MipCase const &c) { return std::string(c.id) + (UsesExr(c) ? ".exr" : ".tx"); }

inline uint32_t CaseSeed(MipCase const &c) { return static_cast<uint32_t>(c.width * 131 + c.height * 17 + c.channels); }

} // namespace test
