# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""Exporting the memtex textures of a stage to files (memtex.usd): files with
the published pixels, relative asset paths in the output layer, the source
stage untouched, the output opening without memtex textures, missing textures
and the overwrite policy."""

import gc
import os

import pytest

np = pytest.importorskip("numpy")
from pxr import Sdf, Usd, UsdGeom, UsdLux, UsdShade  # noqa: E402  (pxr before other bindings)

import memtex  # noqa: E402
import memtex.usd  # noqa: E402


@pytest.fixture(autouse=True)
def clean_registry():
    yield
    for name in memtex.names():
        memtex.remove(name)
    gc.collect()
    memtex.collect()


def pattern(h, w, c, dtype, seed):
    rng = np.random.default_rng(seed)
    if dtype == np.uint8:
        a = rng.integers(0, 256, (h, w, c), dtype=np.uint8)
        opaque = 255
    elif dtype == np.uint16:
        a = rng.integers(0, 65536, (h, w, c), dtype=np.uint16)
        opaque = 65535
    else:
        a = (rng.random((h, w, c), dtype=np.float32) * 4 - 0.5).astype(dtype)
        opaque = 1
    if c == 4:
        # Readers (OpenImageIO's default) premultiply files that hold straight
        # alpha: an opaque alpha keeps the read-back pixels comparable.
        a[..., 3] = opaque
    return a


def make_stage(uris):
    stage = Usd.Stage.CreateInMemory()
    UsdGeom.Mesh.Define(stage, "/World/Quad")
    tex = UsdShade.Shader.Define(stage, "/World/Mat/Tex")
    tex.CreateIdAttr("UsdUVTexture")
    tex.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath(uris["albedo"]))
    dome = UsdLux.DomeLight.Define(stage, "/World/Dome")
    dome.CreateTextureFileAttr().Set(Sdf.AssetPath(uris["env"]))
    other = stage.DefinePrim("/World/Other")
    other.CreateAttribute("custom:maps", Sdf.ValueTypeNames.AssetArray).Set(
        Sdf.AssetPathArray([uris["mask"], "textures/disk.png", uris["albedo"]]))
    return stage


@pytest.fixture
def scene():
    data = {
        "albedo": pattern(16, 32, 4, np.uint8, 1),
        "env": pattern(8, 16, 4, np.float32, 2),
        "mask": pattern(8, 8, 1, np.uint16, 3),
    }
    for key, name in (("albedo", "ex/albedo.png"), ("env", "ex/env.exr"), ("mask", "ex/mask.png")):
        memtex.publish(name, data[key])
    uris = {"albedo": "memtex:/ex/albedo.png", "env": "memtex:/ex/env.exr", "mask": "memtex:/ex/mask.png"}
    return make_stage(uris), data


def file_pixels(path):
    """Pixels of an image file, decoded by OpenImageIO through memtex."""
    with open(path, "rb") as f:
        data = f.read()
    ext = os.path.splitext(path)[1].lstrip(".")
    memtex.publish_encoded("ex/readback", np.frombuffer(data, np.uint8), format=ext)
    pixels = np.array(memtex.find("ex/readback").level(0))
    memtex.remove("ex/readback")
    return pixels


@pytest.mark.parametrize("fmt, ext, exact_env", [("tiff", "tif", True), ("exr", "exr", True), ("tx", "tx", True),
                                                  ("auto", None, True)])
def test_export_stage_writes_files_and_relative_paths(tmp_path, scene, fmt, ext, exact_env):
    stage, data = scene
    before = stage.GetRootLayer().ExportToString()
    out = tmp_path / fmt
    result = memtex.usd.export_stage(stage, out, "shots/shot.usda", texture_dir="maps", format=fmt)
    assert len(result.textures) == 3
    assert result.rewritten == 4
    assert os.path.isfile(result.layer_path)
    assert stage.GetRootLayer().ExportToString() == before  # the source is untouched

    albedo_ext = ext or "png"
    env_ext = ext or "exr"
    albedo = out / "maps" / "ex" / f"albedo.{albedo_ext}"
    assert np.array_equal(file_pixels(str(out / "maps" / "ex" / f"env.{env_ext}")), data["env"])
    if fmt == "exr":
        # OpenEXR has no integer pixel types: 8 and 16 bit textures are stored as half.
        assert albedo.is_file() and (out / "maps" / "ex" / "mask.exr").is_file()
    else:
        assert np.array_equal(file_pixels(str(albedo)), data["albedo"])
        assert np.array_equal(file_pixels(str(out / "maps" / "ex" / f"mask.{albedo_ext}")), data["mask"])

    text = open(result.layer_path).read()
    assert "memtex:" not in text
    # The output opens with no memtex texture published: plain files.
    for name in memtex.names():
        memtex.remove(name)
    gc.collect()
    memtex.collect()
    opened = Usd.Stage.Open(result.layer_path)
    file_input = UsdShade.Shader(opened.GetPrimAtPath("/World/Mat/Tex")).GetInput("file").Get()
    assert file_input.path == f"../maps/ex/albedo.{albedo_ext}"
    assert os.path.samefile(file_input.resolvedPath, albedo)
    dome = UsdLux.DomeLight(opened.GetPrimAtPath("/World/Dome")).GetTextureFileAttr().Get()
    assert os.path.isfile(dome.resolvedPath)
    maps = opened.GetPrimAtPath("/World/Other").GetAttribute("custom:maps").Get()
    assert maps[1].path == "textures/disk.png"  # not a memtex path: as authored
    assert maps[0].path.startswith("../maps/ex/mask.")
    assert maps[2].path == file_input.path


def test_export_layer_usdc_and_mips(tmp_path, scene):
    stage, data = scene
    result = memtex.usd.export_layer(stage.GetRootLayer(), tmp_path, "scene.usdc", format="exr", mips=True)
    assert result.layer_path.endswith("scene.usdc")
    texture = memtex.find("ex/albedo.png")
    assert texture.level_count > 1
    # The written exr is mip-mapped: it holds the texture's whole chain.
    written = next(t for t in result.textures if t.name == "ex/albedo.png")
    with open(written.file, "rb") as f:
        memtex.publish_encoded("ex/readback", np.frombuffer(f.read(), np.uint8), format="exr")
    assert memtex.find("ex/readback").provided_levels == texture.level_count
    memtex.remove("ex/readback")
    assert Sdf.Layer.FindOrOpen(result.layer_path) is not None


def test_pinned_versions_and_name_collisions(tmp_path):
    a = pattern(4, 4, 4, np.uint8, 1)
    b = pattern(4, 4, 4, np.uint8, 2)
    v1 = memtex.publish("c/x.png", a)
    first = memtex.find("c/x.png")  # a pinned version resolves while held
    memtex.publish("c/x.png", b)
    memtex.publish("c/x.exr", pattern(4, 4, 4, np.uint8, 3))
    stage = Usd.Stage.CreateInMemory()
    prim = stage.DefinePrim("/P")
    for i, uri in enumerate(["memtex:/c/x.png", memtex.make_uri("c/x.png", v1), "memtex:/c/x.exr"]):
        prim.CreateAttribute(f"custom:t{i}", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath(uri))
    result = memtex.usd.export_stage(stage, tmp_path, format="png")
    files = {t.uri: t.file for t in result.textures}
    assert len(set(files.values())) == 3
    assert np.array_equal(file_pixels(files["memtex:/c/x.png"]), b)
    assert np.array_equal(file_pixels(files[memtex.make_uri("c/x.png", v1)]), a)
    del first


def test_missing_textures(tmp_path, scene):
    stage, _ = scene
    stage.GetPrimAtPath("/World/Other").CreateAttribute("custom:gone", Sdf.ValueTypeNames.Asset).Set(
        Sdf.AssetPath("memtex:/ex/never.png"))
    with pytest.raises(memtex.usd.ExportError) as info:
        memtex.usd.export_stage(stage, tmp_path / "a")
    assert info.value.missing == ["memtex:/ex/never.png"]
    assert "memtex:/ex/never.png" in str(info.value)
    assert not (tmp_path / "a").exists()  # nothing written

    result = memtex.usd.export_stage(stage, tmp_path / "b", skip_missing=True)
    assert result.missing == ["memtex:/ex/never.png"]
    opened = Usd.Stage.Open(result.layer_path)
    assert opened.GetPrimAtPath("/World/Other").GetAttribute("custom:gone").Get().path == "memtex:/ex/never.png"


def test_overwrite_policy(tmp_path, scene):
    stage, data = scene
    result = memtex.usd.export_stage(stage, tmp_path, format="png")
    albedo = tmp_path / "textures" / "ex" / "albedo.png"
    with pytest.raises(memtex.usd.ExportError, match="already exist"):
        memtex.usd.export_stage(stage, tmp_path, format="png", overwrite="fail")
    albedo.write_bytes(b"keep me")
    kept = memtex.usd.export_stage(stage, tmp_path, format="png", overwrite="keep")
    assert albedo.read_bytes() == b"keep me"
    assert any(t.kept for t in kept.textures)
    memtex.usd.export_stage(stage, tmp_path, format="png")
    assert np.array_equal(file_pixels(str(albedo)), data["albedo"])
    with pytest.raises(ValueError):
        memtex.usd.export_stage(stage, tmp_path, format="bmp")


def test_export_refuses_an_open_layer(tmp_path, scene):
    stage, data = scene
    held = Sdf.Layer.CreateNew(str(tmp_path / "held.usda"))
    held.comment = "held"
    before = sorted(p.name for p in tmp_path.iterdir())
    with pytest.raises(memtex.usd.ExportError, match="is open"):
        memtex.usd.export_stage(stage, tmp_path, "held.usda")
    assert held.comment == "held" and not held.rootPrims
    # Refused before any texture is written.
    assert sorted(p.name for p in tmp_path.iterdir()) == before
    assert not (tmp_path / "textures").exists()
    with pytest.raises(memtex.usd.ExportError, match="unknown layer format"):
        memtex.usd.export_stage(stage, tmp_path / "fmt", layer_format="nope")
    assert not (tmp_path / "fmt").exists()
