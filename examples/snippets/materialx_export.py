# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
# Writes the memtex textures a MaterialX document references to files and a
# copy of the document that points at them. Shown in docs/materialx.md.
# Exits with 5 (skipped) without the MaterialX Python package.
import os
import sys

import numpy as np
import memtex

try:
    import MaterialX as mx
except ImportError:
    print("MaterialX Python package not found: skipped")
    sys.exit(5)

memtex.publish("baked/albedo.png", np.full((8, 8, 4), 120, np.uint8), color_space="srgb_texture")
baked = mx.createDocument()
mx.readFromXmlString(baked, """<?xml version="1.0"?>
<materialx version="1.39">
  <image name="albedo" type="color3">
    <input name="file" type="filename" value="memtex:/baked/albedo.png" />
  </image>
</materialx>""")

# [doc]
import memtex.materialx
result = memtex.materialx.export_document(baked, "out/look/material.mtlx", texture_dir="../maps")
# [/doc]

print(result.document_path, [t.authored for t in result.textures])
assert os.path.isfile(os.path.join("out", "look", "material.mtlx"))
assert os.path.isfile(os.path.join("out", "maps", "baked", "albedo.png"))
