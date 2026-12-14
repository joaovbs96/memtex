# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""memtex textures published from Python, read through OpenUSD's Python
bindings in the same process: Ar resolution and assets, UsdUVTexture and
MaterialX image shaders on a stage, versioned updates, and MaterialX's own
Python bindings loaded next to both."""

import gc
import os
import tempfile

import pytest

np = pytest.importorskip("numpy")
from pxr import Ar, Sdf, Usd, UsdGeom, UsdShade  # noqa: E402  (pxr before other bindings)

import memtex  # noqa: E402


def rgba(h, w, seed):
    return np.random.default_rng(seed).integers(0, 256, (h, w, 4), dtype=np.uint8)


def read_asset(path):
    resolver = Ar.GetResolver()
    resolved = resolver.Resolve(path)
    if not resolved:
        return None
    asset = resolver.OpenAsset(resolved)
    return None if asset is None else bytes(asset.GetBuffer())


@pytest.fixture(autouse=True)
def clean_registry():
    yield
    for name in memtex.names():
        memtex.remove(name)
    gc.collect()
    memtex.collect()


def test_ar_resolves_published_arrays():
    a = rgba(16, 32, 1)
    v = memtex.publish("usd/ar.png", a, color_space="srgb_texture")
    resolver = Ar.GetResolver()
    assert str(resolver.Resolve("memtex:/usd/ar.png")) == "memtex:/usd/ar.png"
    assert resolver.GetExtension("memtex:/usd/ar.png") == "memtex"
    assert read_asset("memtex:/usd/ar.png") == a.tobytes()
    assert read_asset(memtex.make_uri("usd/ar.png", v)) == a.tobytes()
    assert not resolver.Resolve("memtex:/usd/missing.png")
    # memtex: paths are absolute: anchoring to a layer leaves them unchanged.
    anchor = resolver.CreateIdentifier("scenes/shot.usda")
    assert resolver.CreateIdentifier("memtex:/usd/ar.png", Ar.ResolvedPath(anchor)) == "memtex:/usd/ar.png"


def make_stage(file_path):
    stage = Usd.Stage.CreateInMemory()
    UsdGeom.Mesh.Define(stage, "/World/Quad")
    material = UsdShade.Material.Define(stage, "/World/Mat")
    surface = UsdShade.Shader.Define(stage, "/World/Mat/Surface")
    surface.CreateIdAttr("UsdPreviewSurface")
    texture = UsdShade.Shader.Define(stage, "/World/Mat/Tex")
    texture.CreateIdAttr("UsdUVTexture")
    texture.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath(file_path))
    texture.CreateInput("sourceColorSpace", Sdf.ValueTypeNames.Token).Set("auto")
    rgb = texture.CreateOutput("rgb", Sdf.ValueTypeNames.Float3)
    surface.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).ConnectToSource(rgb)
    material.CreateSurfaceOutput().ConnectToSource(surface.ConnectableAPI(), "surface")
    return stage, texture


def resolved_file(texture):
    return texture.GetInput("file").Get().resolvedPath


def test_uv_texture_on_a_stage_and_versioned_updates():
    a = rgba(8, 8, 2)
    memtex.publish("usd/albedo.png", a)
    stage, texture = make_stage("memtex:/usd/albedo.png")
    assert resolved_file(texture) == "memtex:/usd/albedo.png"
    assert read_asset(resolved_file(texture)) == a.tobytes()

    # The stage also round-trips through a .usda layer on disk.
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "shot.usda")
        stage.GetRootLayer().Export(path)
        reopened = Usd.Stage.Open(path)
        tex = UsdShade.Shader(reopened.GetPrimAtPath("/World/Mat/Tex"))
        assert resolved_file(tex) == "memtex:/usd/albedo.png"
        del tex, reopened

    # Update: publish new pixels and author the new version's URI, so
    # consumers that cache by path load it.
    old = memtex.find("usd/albedo.png")
    b = rgba(8, 8, 3)
    v2 = memtex.update("usd/albedo.png", b)
    texture.GetInput("file").Set(Sdf.AssetPath(memtex.make_uri("usd/albedo.png", v2)))
    assert read_asset(resolved_file(texture)) == b.tobytes()
    # A pinned URI of the old version resolves while someone holds it.
    assert read_asset(old.uri) == a.tobytes()
    old_uri = old.uri
    del old
    gc.collect()
    assert read_asset(old_uri) is None


def test_bump_after_mutation_reaches_ar():
    a = rgba(4, 4, 4)
    v1 = memtex.publish("usd/live.png", a)
    a[:] = 7
    v2 = memtex.bump("usd/live.png")
    assert v2 != v1
    assert read_asset(memtex.make_uri("usd/live.png", v2)) == bytes([7]) * a.size


def test_materialx_image_shader_in_usd():
    a = rgba(8, 4, 5)
    memtex.publish("usd/mx_base.png", a, color_space="srgb_texture")
    stage = Usd.Stage.CreateInMemory()
    image = UsdShade.Shader.Define(stage, "/Mat/NG/image")
    image.CreateIdAttr("ND_image_color3")
    image.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath("memtex:/usd/mx_base.png"))
    assert image.GetInput("file").Get().resolvedPath == "memtex:/usd/mx_base.png"
    assert read_asset("memtex:/usd/mx_base.png") == a.tobytes()


def test_materialx_python_bindings_in_the_same_process():
    mx = pytest.importorskip("MaterialX")
    a = rgba(4, 4, 6)
    v = memtex.publish("usd/mx_doc.png", a)
    doc = mx.createDocument()
    image = doc.addNode("image", "base_image", "color3")
    image.setInputValue("file", memtex.make_uri("usd/mx_doc.png", v), "filename")
    uri = image.getInputValue("file")
    assert memtex.find(uri).version == v
    assert read_asset(uri) == a.tobytes()
