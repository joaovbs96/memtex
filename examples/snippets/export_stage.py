# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
# Writes the memtex textures of a stage to files and a layer that points at
# them. Shown in docs/export.md.
import os

from pxr import Sdf, Usd, UsdShade  # import pxr before other bindings
import numpy as np
import memtex

stage = Usd.Stage.CreateInMemory()
texture = UsdShade.Shader.Define(stage, "/World/Material/Albedo")
texture.CreateIdAttr("UsdUVTexture")
memtex.publish("albedo.png", np.full((8, 8, 4), 200, np.uint8), color_space="srgb_texture")
texture.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath("memtex:/albedo.png"))

# [doc]
import memtex.usd
result = memtex.usd.export_stage(stage, "out/shot", "shot.usda", format="auto")
# [/doc]

print(result.layer_path, [t.authored for t in result.textures])
assert os.path.isfile(os.path.join("out", "shot", "shot.usda"))
assert [t.authored for t in result.textures] == ["./textures/albedo.png"]
assert os.path.isfile(os.path.join("out", "shot", "textures", "albedo.png"))
