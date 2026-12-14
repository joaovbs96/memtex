# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
# Opens texture.usda after publishing cam0.png and checks that the shader's
# file resolves and opens through the memtex resolver.
import os

from pxr import Ar, Usd, UsdShade  # import pxr before other bindings
import numpy as np
import memtex

memtex.publish("cam0.png", np.full((4, 4, 4), 255, np.uint8), color_space="srgb_texture")
stage = Usd.Stage.Open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "texture.usda"))
shader = UsdShade.Shader.Get(stage, "/Material/Tex")
path = shader.GetInput("file").Get()
print("resolved", path.resolvedPath)
assert path.resolvedPath == "memtex:/cam0.png", path.resolvedPath
asset = Ar.GetResolver().OpenAsset(Ar.ResolvedPath(path.resolvedPath))
assert asset is not None and asset.GetSize() == 4 * 4 * 4
