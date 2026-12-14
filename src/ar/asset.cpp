// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#include "memtex/usd/asset.h"

#include <algorithm>
#include <atomic>
#include <cstring>

namespace memtex::usd {

namespace {
std::atomic<Registry *> g_registry{nullptr};
}

Registry &ResolverRegistry()
{
    Registry *r = g_registry.load(std::memory_order_acquire);
    return r ? *r : Registry::global();
}

void SetResolverRegistry(Registry *registry) { g_registry.store(registry, std::memory_order_release); }

Asset::Asset(TexturePtr texture) : m_texture(std::move(texture))
{
    if (auto bytes = m_texture->encoded(); !bytes.empty()) {
        m_data = bytes.data();
        m_size = bytes.size();
        return;
    }
    // Raw and ImageBuf sources expose level 0 as it sits in memory (rows at
    // the host's stride). Buffers backed by a file are read once by levels(),
    // which keeps that level 0 in the source type (levels()[0] may be a
    // converted copy).
    std::optional<LevelView> top = m_texture->topLevel();
    if (!top) {
        m_texture->levels();
        top = m_texture->topLevel();
    }
    if (top) {
        m_data = top->data;
        m_size = top->spanBytes(m_texture->pixelBytes());
    }
}

Asset::~Asset() = default;

size_t Asset::GetSize() const { return m_size; }

std::shared_ptr<const char> Asset::GetBuffer() const
{
    // Aliasing constructor: shares ownership of the version, points at its bytes.
    return std::shared_ptr<const char>(m_texture, reinterpret_cast<const char *>(m_data));
}

size_t Asset::Read(void *buffer, size_t count, size_t offset) const
{
    if (offset >= m_size) return 0;
    const size_t n = std::min(count, m_size - offset);
    std::memcpy(buffer, m_data + offset, n);
    return n;
}

std::pair<FILE *, size_t> Asset::GetFileUnsafe() const { return {nullptr, 0}; }

// The memory of a published version never changes, so the asset is already
// detached from later updates.
std::shared_ptr<PXR_NS::ArAsset> Asset::GetDetachedAsset() const { return std::make_shared<Asset>(m_texture); }

} // namespace memtex::usd
