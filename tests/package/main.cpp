// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Publishes a texture and reads it back through Ar from the installed plugins.

#include <memtex/texture.h>
#include <memtex/usd/asset.h>
#include <memtex/version.h>

#include <pxr/base/plug/registry.h>
#include <pxr/usd/ar/resolver.h>

#include <cstdio>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE

int main()
{
    PlugRegistry::GetInstance().RegisterPlugins(MEMTEX_PLUGIN_DIR);
    std::vector<unsigned char> pixels(4 * 4 * 4, 7);
    memtex::RawImage raw;
    raw.width = raw.height = 4;
    raw.channels = 4;
    raw.pixels = pixels.data();
    memtex::TextureDesc desc;
    desc.source = raw;
    if (!memtex::Registry::global().publish("package/a.png", desc)) return 1;
    ArResolver &resolver = ArGetResolver();
    auto asset = resolver.OpenAsset(resolver.Resolve("memtex:/package/a.png"));
    const bool ok = asset && asset->GetBuffer().get() == reinterpret_cast<const char *>(pixels.data());
    std::printf("installed package: %s\n", ok ? "ok" : "failed");
    return ok ? 0 : 1;
}
