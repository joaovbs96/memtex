# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""Storm renders of a texture published from Python (needs a GPU and OpenGL).

A UsdUVTexture reading memtex:/... is rendered offscreen with
UsdAppUtils.FrameRecorder (as usdrecord does) and compared with the same
stage reading a PNG file of the same pixels. The array is then changed in
place and bumped to a new version: the render shows the change."""

import os
import struct
import sys
import tempfile
import zlib

import pytest

np = pytest.importorskip("numpy")
from pxr import Gf, Sdf, Usd, UsdAppUtils, UsdGeom, UsdShade, Vt  # noqa: E402  (pxr before PySide6)

import memtex  # noqa: E402

QtGui = pytest.importorskip("PySide6.QtGui")
from PySide6.QtCore import QSize  # noqa: E402
from PySide6.QtOpenGL import QOpenGLFramebufferObject, QOpenGLFramebufferObjectFormat  # noqa: E402
from PySide6.QtWidgets import QApplication  # noqa: E402

SIZE = 64


def make_png(rgba):
    h, w, _ = rgba.shape
    raw = b"".join(b"\x00" + rgba[y].tobytes() for y in range(h))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


@pytest.fixture(scope="module")
def gl_context():
    # An offscreen OpenGL context, current for the whole module.
    app = QApplication.instance() or QApplication(sys.argv)
    surface = QtGui.QOffscreenSurface()
    surface.create()
    context = QtGui.QOpenGLContext()
    if not context.create() or not context.makeCurrent(surface):
        pytest.skip("no OpenGL context")
    fbo = QOpenGLFramebufferObject(QSize(1, 1), QOpenGLFramebufferObjectFormat())
    fbo.bind()
    yield
    del fbo
    context.doneCurrent()
    del context, surface, app


def make_stage():
    stage = Usd.Stage.CreateInMemory()
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
    camera = UsdGeom.Camera.Define(stage, "/Camera")
    camera.CreateFocalLengthAttr(50.0)
    camera.CreateHorizontalApertureAttr(20.955)
    camera.CreateVerticalApertureAttr(20.955)
    camera.AddTranslateOp().Set(Gf.Vec3d(0, 0, 5))

    mesh = UsdGeom.Mesh.Define(stage, "/Quad")
    mesh.CreatePointsAttr(Vt.Vec3fArray([(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)]))
    mesh.CreateFaceVertexCountsAttr(Vt.IntArray([4]))
    mesh.CreateFaceVertexIndicesAttr(Vt.IntArray([0, 1, 2, 3]))
    st = UsdGeom.PrimvarsAPI(mesh).CreatePrimvar("st", Sdf.ValueTypeNames.TexCoord2fArray, UsdGeom.Tokens.vertex)
    st.Set(Vt.Vec2fArray([(0, 0), (1, 0), (1, 1), (0, 1)]))

    material = UsdShade.Material.Define(stage, "/Mat")
    surface = UsdShade.Shader.Define(stage, "/Mat/Surface")
    surface.CreateIdAttr("UsdPreviewSurface")
    surface.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(0, 0, 0))
    surface.CreateInput("roughness", Sdf.ValueTypeNames.Float).Set(1.0)
    reader = UsdShade.Shader.Define(stage, "/Mat/St")
    reader.CreateIdAttr("UsdPrimvarReader_float2")
    reader.CreateInput("varname", Sdf.ValueTypeNames.Token).Set("st")
    texture = UsdShade.Shader.Define(stage, "/Mat/Tex")
    texture.CreateIdAttr("UsdUVTexture")
    texture.CreateInput("st", Sdf.ValueTypeNames.Float2).ConnectToSource(
        reader.CreateOutput("result", Sdf.ValueTypeNames.Float2))
    texture.CreateInput("sourceColorSpace", Sdf.ValueTypeNames.Token).Set("auto")
    surface.CreateInput("emissiveColor", Sdf.ValueTypeNames.Color3f).ConnectToSource(
        texture.CreateOutput("rgb", Sdf.ValueTypeNames.Float3))
    material.CreateSurfaceOutput().ConnectToSource(surface.ConnectableAPI(), "surface")
    UsdShade.MaterialBindingAPI.Apply(mesh.GetPrim()).Bind(material)
    return stage, camera, texture.CreateInput("file", Sdf.ValueTypeNames.Asset)


def render(recorder, stage, camera, path):
    assert recorder.Record(stage, camera, Usd.TimeCode.Default(), path)
    with open(path, "rb") as f:
        data = f.read()
    # Decode the written image through memtex (encoded bytes, read back as
    # pixels), then drop it again.
    memtex.publish_encoded("storm/render.png", data)
    pixels = np.array(memtex.find("storm/render.png").level(0))
    memtex.remove("storm/render.png")
    return pixels


def test_storm_renders_python_published_textures(gl_context):
    rng = np.random.default_rng(7)
    pixels = rng.integers(0, 256, (SIZE, SIZE, 4), dtype=np.uint8)
    pixels[..., 3] = 255
    stage, camera, file_input = make_stage()
    recorder = UsdAppUtils.FrameRecorder("HdStormRendererPlugin", True)
    recorder.SetImageWidth(128)
    recorder.SetPrimaryCameraPrimPath(camera.GetPath())
    with tempfile.TemporaryDirectory() as tmp:
        try:
            def render_with(path):
                file_input.Set(Sdf.AssetPath(path))
                return render(recorder, stage, camera, os.path.join(tmp, "out.png"))

            def write_png(name, rgba):
                path = os.path.join(tmp, name)
                with open(path, "wb") as f:
                    f.write(make_png(rgba))
                return path.replace("\\", "/")

            v1 = memtex.publish("storm/tex.png", pixels)
            from_memtex = render_with(memtex.make_uri("storm/tex.png", v1))
            from_file = render_with(write_png("tex1.png", pixels))
            assert from_memtex.shape[:2] == (128, 128)
            assert from_memtex[..., :3].std() > 10, "the texture is not visible in the render"
            np.testing.assert_array_equal(from_memtex, from_file)

            # Change the array in place and publish its memory again: the new
            # version's URI makes Storm reload, and the render shows the change.
            pixels[: SIZE // 2] = (255, 0, 0, 255)
            v2 = memtex.bump("storm/tex.png")
            changed = render_with(memtex.make_uri("storm/tex.png", v2))
            changed_file = render_with(write_png("tex2.png", pixels))
            assert not np.array_equal(changed, from_memtex)
            np.testing.assert_array_equal(changed, changed_file)
        finally:
            del recorder
            memtex.remove("storm/tex.png")
