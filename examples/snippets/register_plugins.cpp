// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Registers the memtex USD plugins from code, then resolves a memtex: path.
// Shown in docs/building-testing.md.
//
// Arguments: <plugin directory>

#include "common_pixels.h"

#include <pxr/base/plug/registry.h>
#include <pxr/usd/ar/resolver.h>

#include <cstdio>

PXR_NAMESPACE_USING_DIRECTIVE

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    const std::string pluginDir = argv[1];
    // [doc]
    PlugRegistry::GetInstance().RegisterPlugins(pluginDir); // "<install dir>/lib/usd"; before the first ArGetResolver()
    // [/doc]
    if (!snippets::PublishSolid("plugins.png", 4, 4, 9)) return 1;
    const std::string resolved = ArGetResolver().Resolve("memtex:/plugins.png");
    std::printf("resolved: '%s'\n", resolved.c_str());
    return resolved == "memtex:/plugins.png" ? 0 : 1;
}
