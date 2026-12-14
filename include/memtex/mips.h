// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// Mip chain generation that reproduces OpenImageIO's make_texture.
//
// make_texture keeps a float working copy of each level and builds the next
// level from it (never from level 0, never from the quantised output):
// - filter "box" (the default): resize_block -- a 2x2 average when both
//   source dimensions are even, otherwise a clamped bilinear sample at the
//   destination texel centre;
// - any other filter: ImageBufAlgo::resize with Filter2D::create(name,
//   width, width), width being the filter's recommended width.
// Each level is then converted to the output type (quantised for integer
// types); half output clamps the float working level to +-HALF_MAX first.

#include "memtex/texture.h"

namespace memtex {

struct MipChainInput {
    std::vector<LevelView> levels; // provided levels, level 0 first (>= 1)
    int channels = 0;
    PixelType type = PixelType::UInt8;
};

struct MipChainOptions {
    std::string filter = "box";
    std::string convertFrom, convertTo; // colour conversion of level 0
    std::optional<PixelType> levelType; // empty: the input type
    bool regenerate = false;            // rebuild every level below 0
    bool keepProvided = true;           // false: only level 0 is used
};

struct MipChain {
    PixelType type = PixelType::UInt8;
    std::vector<LevelView> levels;
    // Memory of the levels this build created (provided levels stay in place).
    std::vector<std::shared_ptr<std::byte>> storage;
    bool topConverted = false; // level 0 is a converted copy, not the input
};

// Builds the full chain down to 1x1. Parallel within each level (TBB); safe to
// call from inside a host TBB arena.
MEMTEX_API bool BuildMipChain(MipChainInput const &input, MipChainOptions const &options, MipChain &chain,
                              std::string *error = nullptr);

} // namespace memtex
