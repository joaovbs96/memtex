// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once

#include "memtex/texture.h"

namespace memtex::detail {

// Readable slack after every buffer this library allocates. Covers the widest
// vector load OpenImageIO may issue past the last texel (OIIO_SIMD_MAX_SIZE_BYTES
// is at most 64).
inline constexpr size_t kTailPadding = 64;

// Page-aligned, zero-padded allocation counted in the stats.
std::shared_ptr<std::byte> AllocateAligned(size_t bytes);

} // namespace memtex::detail
