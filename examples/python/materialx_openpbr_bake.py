# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""An OpenPBR material whose base_color comes from a numpy array, baked with
MaterialX's Python bindings into memtex.

    python materialx_openpbr_bake.py [size]

Needs the MaterialX Python package of the MaterialX version memtex was built
with, and an OpenGL-capable GPU (TextureBaker renders with GLSL). Nothing is
written to disk: the source texture is read from the array, and the baked
textures are published under memtex:/baked/... for USD, Storm or MaterialX
in the same process.
"""

import sys

import numpy as np

import memtex
import memtex.materialx

try:
    import MaterialX as mx
    from MaterialX import PyMaterialXRender as mx_render
    from MaterialX import PyMaterialXRenderGlsl as mx_glsl
except ImportError:
    print("MaterialX Python package not found: skipped")
    sys.exit(5)

DOCUMENT = """<?xml version="1.0"?>
<materialx version="1.39">
  <nodegraph name="NG_albedo">
    <image name="albedo" type="color3">
      <input name="file" type="filename" value="memtex:/examples/albedo.png" colorspace="srgb_texture" />
    </image>
    <multiply name="tint" type="color3">
      <input name="in1" type="color3" nodename="albedo" />
      <input name="in2" type="color3" value="1.0, 0.85, 0.7" />
    </multiply>
    <output name="base_color_out" type="color3" nodename="tint" />
  </nodegraph>
  <open_pbr_surface name="SR_example" type="surfaceshader">
    <input name="base_color" type="color3" nodegraph="NG_albedo" output="base_color_out" />
    <input name="specular_roughness" type="float" value="0.35" />
  </open_pbr_surface>
  <surfacematerial name="M_example" type="material">
    <input name="surfaceshader" type="surfaceshader" nodename="SR_example" />
  </surfacematerial>
</materialx>
"""


def checker(size, tiles=8):
    # An sRGB checkerboard with a gradient, uint8 RGBA.
    y, x = np.mgrid[0:size, 0:size]
    on = ((x * tiles // size) + (y * tiles // size)) % 2 == 0
    rgba = np.empty((size, size, 4), np.uint8)
    rgba[..., 0] = np.where(on, 230, 40)
    rgba[..., 1] = (x * 255 // max(size - 1, 1)).astype(np.uint8)
    rgba[..., 2] = np.where(on, 60, 200)
    rgba[..., 3] = 255
    return rgba


def main():
    size = int(sys.argv[1]) if len(sys.argv) > 1 else 256

    # 1. Publish the source texture straight from numpy (no copy, no file).
    albedo = checker(size)
    memtex.publish("examples/albedo.png", albedo, color_space="srgb_texture")

    # 2. The material: OpenPBR with base_color = image("memtex:/...") * tint.
    search_path = mx.getDefaultDataSearchPath()
    stdlib = mx.createDocument()
    mx.loadLibraries(mx.getDefaultDataLibraryFolders(), search_path, stdlib)
    doc = mx.createDocument()
    mx.readFromXmlString(doc, DOCUMENT)
    doc.setDataLibrary(stdlib)
    valid, message = doc.validate()
    if not valid:
        raise SystemExit(message)

    # 3. Bake. The baker's image handler gets the memtex loader: it reads the
    #    memtex: image node and publishes the textures saved to memtex:/baked.
    # [doc]
    baker = mx_glsl.TextureBaker.create(size, size, mx_render.BaseType.UINT8)
    memtex.materialx.register_loader(baker.getImageHandler(), color_space="srgb_texture")
    baker.setOutputImagePath(mx.FilePath("memtex:/baked"))
    baked_doc = baker.bakeMaterialToDoc(doc, search_path, "M_example", [], "")
    # [/doc]
    del baker  # releases its OpenGL context

    # 4. The baked document references the published textures.
    print(mx.writeToXmlString(baked_doc))
    for name in memtex.names():
        if name.startswith("baked/"):
            texture = memtex.find(name)
            pixels = texture.level(0)  # numpy view of the published memory
            print(texture, "mean RGB", pixels[..., :3].reshape(-1, 3).mean(axis=0).round(1))

    # The graph decodes the sRGB image, tints it in linear space, and the
    # 8-bit baker encodes sRGB again: do the same with numpy and compare.
    def to_linear(c):
        c = c / 255.0
        return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)

    def to_srgb(c):
        return 255.0 * np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(c, 1 / 2.4) - 0.055)

    expected = to_srgb(to_linear(albedo[..., :3].astype(np.float64)) * np.array([1.0, 0.85, 0.7]))
    base = memtex.find("baked/M_example_open_pbr_surface_base_color.png").level(0)[..., :3]
    print("baked base_color vs numpy: max difference %.2f (8-bit steps)" % np.abs(base - expected).max())


if __name__ == "__main__":
    main()
