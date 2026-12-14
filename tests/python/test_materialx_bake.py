# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""MaterialX's GLSL TextureBaker driven from Python (needs a GPU and
OpenGL): an OpenPBR material whose base_color reads an image published from
numpy is baked into memtex; the baked texture equals the source, the baked
document names it, and USD resolves it in the same process."""

import gc

import pytest

np = pytest.importorskip("numpy")
from pxr import Ar  # noqa: E402  (pxr before other bindings)

mx = pytest.importorskip("MaterialX")
mx_render = pytest.importorskip("MaterialX.PyMaterialXRender")
mx_glsl = pytest.importorskip("MaterialX.PyMaterialXRenderGlsl")

import memtex  # noqa: E402
import memtex.materialx  # noqa: E402

if memtex.materialx.MATERIALX_VERSION != mx.getVersionString():
    pytest.skip("memtex and the MaterialX Python package use different MaterialX versions", allow_module_level=True)

SIZE = 64

DOCUMENT = """<?xml version="1.0"?>
<materialx version="1.39">
  <nodegraph name="NG_base">
    <image name="base_image" type="color3">
      <input name="file" type="filename" value="memtex:/pybake/source.png" colorspace="srgb_texture" />
    </image>
    <output name="base_color_out" type="color3" nodename="base_image" />
  </nodegraph>
  <open_pbr_surface name="SR_memtex" type="surfaceshader">
    <input name="base_color" type="color3" nodegraph="NG_base" output="base_color_out" />
  </open_pbr_surface>
  <surfacematerial name="M_memtex" type="material">
    <input name="surfaceshader" type="surfaceshader" nodename="SR_memtex" />
  </surfacematerial>
</materialx>
"""


def test_bake_open_pbr_from_python():
    y, x = np.mgrid[0:SIZE, 0:SIZE]
    source = np.empty((SIZE, SIZE, 4), np.uint8)
    source[..., 0] = x * 4
    source[..., 1] = y * 4
    source[..., 2] = np.random.default_rng(3).integers(0, 256, (SIZE, SIZE))
    source[..., 3] = 255
    memtex.publish("pybake/source.png", source, color_space="srgb_texture")

    search_path = mx.getDefaultDataSearchPath()
    stdlib = mx.createDocument()
    mx.loadLibraries(mx.getDefaultDataLibraryFolders(), search_path, stdlib)
    doc = mx.createDocument()
    mx.readFromXmlString(doc, DOCUMENT)
    doc.setDataLibrary(stdlib)
    valid, message = doc.validate()
    assert valid, message

    baker = mx_glsl.TextureBaker.create(SIZE, SIZE, mx_render.BaseType.UINT8)
    memtex.materialx.register_loader(baker.getImageHandler(), color_space="srgb_texture")
    baker.setOutputImagePath(mx.FilePath("memtex:/pybake/baked"))
    baked = baker.bakeMaterialToDoc(doc, search_path, "M_memtex", [], "")
    assert baked is not None
    del baker
    gc.collect()

    name = "pybake/baked/M_memtex_open_pbr_surface_base_color.png"
    texture = memtex.find(name)
    assert texture is not None, memtex.names()
    assert texture.color_space == "srgb_texture"
    pixels = texture.level(0)
    assert pixels.shape == (SIZE, SIZE, 4)
    diff = np.abs(pixels[..., :3].astype(int) - source[..., :3].astype(int)).max()
    assert diff <= 1, diff

    # The baked document's image names the published texture (with native
    # separators, as MaterialX's FilePath writes it).
    files = [
        node.getInputValue("file")
        for node in baked.traverseTree()
        if isinstance(node, mx.Node) and node.getCategory() == "image"
    ]
    assert len(files) == 1
    assert mx.FilePath(files[0]).asString(mx.FormatPosix) == memtex.make_uri(name)

    # Names written into baked documents are normalised to memtex:/ with
    # forward slashes, whatever the platform's path joins produced.
    memtex.materialx.posix_names(baked)
    files = [
        node.getInputValue("file")
        for node in baked.traverseTree()
        if isinstance(node, mx.Node) and node.getCategory() == "image"
    ]
    assert files == [memtex.make_uri(name)]
    assert "\\" not in files[0]
    for published in memtex.names():
        assert "\\" not in memtex.make_uri(published)

    # USD in the same process.
    resolver = Ar.GetResolver()
    resolved = resolver.Resolve(memtex.make_uri(name))
    assert resolver.OpenAsset(resolved).GetSize() == SIZE * SIZE * 4
