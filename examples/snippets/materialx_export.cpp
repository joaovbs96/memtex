// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Writes the memtex textures a MaterialX document references to files and a
// copy of the document that points at them. Shown in docs/materialx.md.

#include "common_pixels.h"

#include <MaterialXCore/Document.h>
#include <MaterialXFormat/XmlIo.h>

#include <cstdio>
#include <filesystem>

void report(std::string const &error) { std::fprintf(stderr, "export failed: %s\n", error.c_str()); }

// [doc]
#include <memtex/materialx/export.h>

bool SaveLook(MaterialX::DocumentPtr const &baked)
{
    memtex::materialx::DocumentExportOptions options;
    options.documentPath = "out/look/material.mtlx"; // the output document
    options.textureDir = "../maps";                  // relative to its directory, or absolute
    memtex::materialx::DocumentExportResult result = memtex::materialx::ExportDocument(baked, options);
    if (!result.ok) report(result.error);
    return result.ok;
}
// [/doc]

int main()
{
    if (!snippets::PublishSolid("baked/albedo.png", 8, 8, 120)) return 1;
    MaterialX::DocumentPtr doc = MaterialX::createDocument();
    MaterialX::readFromXmlString(doc, R"(<?xml version="1.0"?>
<materialx version="1.39">
  <image name="albedo" type="color3">
    <input name="file" type="filename" value="memtex:/baked/albedo.png" />
  </image>
</materialx>)");
    if (!SaveLook(doc)) return 1;
    const bool ok = std::filesystem::exists("out/look/material.mtlx") && std::filesystem::exists("out/maps/baked/albedo.png");
    std::printf("exported: %s\n", ok ? "ok" : "files missing");
    return ok ? 0 : 1;
}
