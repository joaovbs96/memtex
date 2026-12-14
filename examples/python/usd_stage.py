# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""Publish a numpy array and use it as a texture on a USD stage.

Run with OpenUSD's Python modules and the memtex package on PYTHONPATH and
the memtex USD plugins on PXR_PLUGINPATH_NAME:

    python usd_stage.py [output_dir]

The stage only lives in this process's memory together with the texture: a
viewer has to run in the same process to show it (for example usdview's UI
started from a script that publishes first). The script ends by exporting the
stage with memtex.usd.export_stage: that writes the texture to a file and
authors a layer that opens in any other process, without memtex.

Do not save the stage with Layer.Export() or Stage.Export(): the layer would
keep its memtex: paths, which only resolve in this process. Tools that read
assets as files (usdz packaging, asset localisation) also need the exported
layer, not the in-memory one.
"""

import os
import sys
import tempfile

import numpy as np
from pxr import Ar, Gf, Sdf, Usd, UsdGeom, UsdShade, Vt  # import pxr before other bindings

import memtex
import memtex.usd


def gradient(width, height):
    # An sRGB-encoded RGBA gradient, uint8, shape (height, width, 4).
    u = np.linspace(0, 255, width, dtype=np.float32)
    v = np.linspace(0, 255, height, dtype=np.float32)
    rgba = np.empty((height, width, 4), np.uint8)
    rgba[..., 0] = u[None, :]
    rgba[..., 1] = v[:, None]
    rgba[..., 2] = 128
    rgba[..., 3] = 255
    return rgba


def build_stage(texture_uri):
    stage = Usd.Stage.CreateInMemory()
    mesh = UsdGeom.Mesh.Define(stage, "/World/Quad")
    mesh.CreatePointsAttr(Vt.Vec3fArray([(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)]))
    mesh.CreateFaceVertexCountsAttr(Vt.IntArray([4]))
    mesh.CreateFaceVertexIndicesAttr(Vt.IntArray([0, 1, 2, 3]))
    st = UsdGeom.PrimvarsAPI(mesh).CreatePrimvar("st", Sdf.ValueTypeNames.TexCoord2fArray, UsdGeom.Tokens.vertex)
    st.Set(Vt.Vec2fArray([(0, 0), (1, 0), (1, 1), (0, 1)]))

    material = UsdShade.Material.Define(stage, "/World/Material")
    surface = UsdShade.Shader.Define(stage, "/World/Material/Surface")
    surface.CreateIdAttr("UsdPreviewSurface")
    reader = UsdShade.Shader.Define(stage, "/World/Material/St")
    reader.CreateIdAttr("UsdPrimvarReader_float2")
    reader.CreateInput("varname", Sdf.ValueTypeNames.Token).Set("st")
    texture = UsdShade.Shader.Define(stage, "/World/Material/Albedo")
    texture.CreateIdAttr("UsdUVTexture")
    texture.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath(texture_uri))
    texture.CreateInput("sourceColorSpace", Sdf.ValueTypeNames.Token).Set("sRGB")
    texture.CreateInput("st", Sdf.ValueTypeNames.Float2).ConnectToSource(
        reader.CreateOutput("result", Sdf.ValueTypeNames.Float2))
    surface.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).ConnectToSource(
        texture.CreateOutput("rgb", Sdf.ValueTypeNames.Float3))
    material.CreateSurfaceOutput().ConnectToSource(surface.ConnectableAPI(), "surface")
    UsdShade.MaterialBindingAPI.Apply(mesh.GetPrim()).Bind(material)
    return stage, texture


def main():
    pixels = gradient(256, 128)
    # No copy: the published version references `pixels` and keeps it alive.
    version = memtex.publish("examples/albedo.png", pixels, color_space="srgb_texture")
    uri = memtex.make_uri("examples/albedo.png", version)
    stage, texture = build_stage(uri)

    resolved = texture.GetInput("file").Get().resolvedPath
    asset = Ar.GetResolver().OpenAsset(Ar.ResolvedPath(resolved))
    print("authored", uri, "resolves to", resolved, "-", asset.GetSize(), "bytes")

    # Update: publish new pixels, then author the new version's URI so
    # consumers that cache textures by path (Storm does) reload them.
    pixels2 = 255 - pixels
    pixels2[..., 3] = 255
    version2 = memtex.update("examples/albedo.png", pixels2)
    texture.GetInput("file").Set(Sdf.AssetPath(memtex.make_uri("examples/albedo.png", version2)))
    print("updated to", texture.GetInput("file").Get().path)

    for t in memtex.list():
        print("published:", t)

    # Save: write the textures to files and author a layer that points at
    # them. The in-memory stage is not changed.
    output_dir = sys.argv[1] if len(sys.argv) > 1 else tempfile.mkdtemp(prefix="memtex_stage_")
    result = memtex.usd.export_stage(stage, output_dir, "stage.usda")
    print("exported", result.layer_path, "with", len(result.textures), "texture file(s),",
          result.rewritten, "path(s) rewritten")
    exported = Usd.Stage.Open(result.layer_path)
    shader = UsdShade.Shader(exported.GetPrimAtPath("/World/Material/Albedo"))
    path = shader.GetInput("file").Get().path
    print("the exported layer authors", path, "(exists:",
          os.path.exists(os.path.join(os.path.dirname(result.layer_path), path)), ")")


if __name__ == "__main__":
    main()
