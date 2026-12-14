// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// The ArAsset the "memtex:" resolver returns. GetBuffer() aliases the published
// memory (no copy) and keeps the version alive while any reader holds it.
// Readers that know this type (the Hio plugin) get the version itself, with its
// descriptor and mip levels.

#include "memtex/texture.h"

#include <pxr/pxr.h>
#include <pxr/usd/ar/asset.h>

#if defined(_WIN32)
#if defined(ARMEMTEX_EXPORTS)
#define ARMEMTEX_API __declspec(dllexport)
#else
#define ARMEMTEX_API __declspec(dllimport)
#endif
#else
#define ARMEMTEX_API __attribute__((visibility("default")))
#endif

namespace memtex::usd {

class ARMEMTEX_API Asset final : public PXR_NS::ArAsset {
public:
    explicit Asset(TexturePtr texture);
    ~Asset() override;

    size_t GetSize() const override;
    std::shared_ptr<const char> GetBuffer() const override;
    size_t Read(void *buffer, size_t count, size_t offset) const override;
    std::pair<FILE *, size_t> GetFileUnsafe() const override;
    std::shared_ptr<PXR_NS::ArAsset> GetDetachedAsset() const override;

    TexturePtr const &texture() const { return m_texture; }

private:
    TexturePtr m_texture;
    const std::byte *m_data = nullptr;
    size_t m_size = 0;
};

// The registry the resolver reads (the process-wide one by default).
ARMEMTEX_API Registry &ResolverRegistry();
ARMEMTEX_API void SetResolverRegistry(Registry *registry);

} // namespace memtex::usd
