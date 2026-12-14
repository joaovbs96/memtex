// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// The built-in input kinds as ImageSource implementations.

#include "memtex/texture.h"

namespace memtex::detail {

// Wraps the descriptor's source. Raw and ImageBuf sources normalise their
// descriptor in place (default strides). Returns null and sets *error for a
// source that cannot be used; `name` supplies the format of encoded bytes
// without one.
std::shared_ptr<const ImageSource> MakeSource(TextureDesc &desc, std::string_view name, SourceKind &kind,
                                              std::string *error);

} // namespace memtex::detail
