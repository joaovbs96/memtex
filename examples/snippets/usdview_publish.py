# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
# Publishes a texture and opens usdview in the same process. Shown in
# docs/hydra-storm.md. Run it with --no-ui to build the stage without opening
# the window.
# [doc]
import sys
import tempfile

from pxr import Sdf, Usd, UsdGeom, UsdShade   # import pxr before other bindings
import numpy as np
import memtex

# A gradient, published under a name: nothing is written to disk for it.
ramp = np.linspace(0, 255, 256, dtype=np.uint8)
pixels = np.zeros((256, 256, 4), np.uint8)
pixels[..., 0] = ramp[None, :]
pixels[..., 1] = ramp[:, None]
pixels[..., 3] = 255
version = memtex.publish("ramp.png", pixels, color_space="srgb_texture")

# A quad with a UsdPreviewSurface that reads memtex:/ramp.png.
path = tempfile.mkdtemp() + "/scene.usda"
stage = Usd.Stage.CreateNew(path)
mesh = UsdGeom.Mesh.Define(stage, "/World/Quad")
mesh.CreatePointsAttr([(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)])
mesh.CreateFaceVertexCountsAttr([4])
mesh.CreateFaceVertexIndicesAttr([0, 1, 2, 3])
st = UsdGeom.PrimvarsAPI(mesh).CreatePrimvar("st", Sdf.ValueTypeNames.TexCoord2fArray,
                                             UsdGeom.Tokens.vertex)
st.Set([(0, 0), (1, 0), (1, 1), (0, 1)])

material = UsdShade.Material.Define(stage, "/World/Material")
surface = UsdShade.Shader.Define(stage, "/World/Material/Surface")
surface.CreateIdAttr("UsdPreviewSurface")
reader = UsdShade.Shader.Define(stage, "/World/Material/St")
reader.CreateIdAttr("UsdPrimvarReader_float2")
reader.CreateInput("varname", Sdf.ValueTypeNames.String).Set("st")
texture = UsdShade.Shader.Define(stage, "/World/Material/Albedo")
texture.CreateIdAttr("UsdUVTexture")
texture.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath(memtex.make_uri("ramp.png")))
texture.CreateInput("st", Sdf.ValueTypeNames.Float2).ConnectToSource(reader.CreateOutput("result", Sdf.ValueTypeNames.Float2))
surface.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).ConnectToSource(
    texture.CreateOutput("rgb", Sdf.ValueTypeNames.Float3))
material.CreateSurfaceOutput().ConnectToSource(surface.CreateOutput("surface", Sdf.ValueTypeNames.Token))
UsdShade.MaterialBindingAPI.Apply(mesh.GetPrim()).Bind(material)
stage.GetRootLayer().Save()

# usdview runs in this process, so it reads the registry that was just filled.
if "--no-ui" not in sys.argv:
    from pxr.Usdviewq import Launcher
    sys.argv = ["usdview", path]
    Launcher().Run()
# [/doc]

assert stage.GetPrimAtPath("/World/Material/Albedo")
assert memtex.find("ramp.png").version == version
