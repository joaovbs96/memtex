# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
# A numpy array as the file of a UsdUVTexture. Shown in docs/python.md.
# [doc]
from pxr import Usd, Sdf, UsdShade   # import pxr before other bindings
import numpy as np
import memtex

stage = Usd.Stage.CreateInMemory()   # or Usd.Stage.Open("scene.usda")
texture = UsdShade.Shader.Define(stage, "/World/Material/Albedo")
texture.CreateIdAttr("UsdUVTexture")

pixels = np.zeros((512, 512, 4), np.uint8)          # (h, w) or (h, w, c), c = 1..4
v = memtex.publish("cam0.png", pixels, color_space="srgb_texture")
texture.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath(memtex.make_uri("cam0.png", v)))
# [/doc]

path = texture.GetInput("file").Get()
assert path.path == "memtex:/cam0.png?v=%d" % v, path
assert path.resolvedPath == path.path, path.resolvedPath
print("authored", path.path)
