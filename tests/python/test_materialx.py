# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""memtex images in MaterialX's Python bindings (pybind11): registering the
memtex loader with a PyMaterialXRender ImageHandler, zero-copy loads of
arrays published from Python, saving images into memtex, updates, refusals."""

import gc

import pytest

np = pytest.importorskip("numpy")
mx = pytest.importorskip("MaterialX")
mx_render = pytest.importorskip("MaterialX.PyMaterialXRender")

import memtex  # noqa: E402
import memtex.materialx  # noqa: E402

if memtex.materialx.MATERIALX_VERSION != mx.getVersionString():
    pytest.skip(
        "memtex was built with MaterialX %s, the MaterialX Python package is %s"
        % (memtex.materialx.MATERIALX_VERSION, mx.getVersionString()),
        allow_module_level=True,
    )


@pytest.fixture(autouse=True)
def clean_registry():
    yield
    for name in memtex.names():
        memtex.remove(name)
    gc.collect()
    memtex.collect()


def new_handler():
    handler = mx_render.ImageHandler.create(mx_render.StbImageLoader.create())
    loader = memtex.materialx.register_loader(handler)
    return handler, loader


@pytest.mark.parametrize(
    "dtype,base",
    [
        (np.uint8, mx_render.BaseType.UINT8),
        (np.uint16, mx_render.BaseType.UINT16),
        (np.float16, mx_render.BaseType.HALF),
        (np.float32, mx_render.BaseType.FLOAT),
    ],
)
def test_loads_published_arrays_without_copies(dtype, base):
    a = (np.random.default_rng(1).random((6, 10, 4)) * 200).astype(dtype)
    memtex.publish("mx/img.png", a)
    handler, _ = new_handler()
    image = handler.acquireImage(mx.FilePath("memtex:/mx/img.png"))
    assert (image.getWidth(), image.getHeight(), image.getChannelCount()) == (10, 6, 4)
    assert image.getBaseType() == base
    assert image.getResourceBuffer() == a.__array_interface__["data"][0]
    if dtype == np.uint8:
        expected = a[2, 3] / 255.0
    elif dtype == np.uint16:
        expected = a[2, 3] / 65535.0
    else:
        expected = a[2, 3].astype(np.float32)
    texel = image.getTexelColor(3, 2)
    assert np.allclose([texel[i] for i in range(4)], expected, atol=1e-3)


def test_image_holds_the_array():
    class Pixels(np.ndarray):
        pass

    import weakref

    a = np.zeros((4, 4, 3), np.uint8).view(Pixels)
    ref = weakref.ref(a)
    memtex.publish("mx/held.png", a)
    del a
    handler, _ = new_handler()
    image = handler.acquireImage(mx.FilePath("memtex:/mx/held.png"))
    memtex.remove("mx/held.png")
    gc.collect()
    assert ref() is not None  # the MaterialX image holds the version
    handler.clearImageCache()
    del image, handler
    gc.collect()
    memtex.collect()
    assert ref() is None


def test_updates_need_a_cache_refresh():
    memtex.publish("mx/cam.png", np.full((2, 2, 3), 10, np.uint8))
    handler, _ = new_handler()
    first = handler.acquireImage(mx.FilePath("memtex:/mx/cam.png"))
    b = np.full((2, 2, 3), 200, np.uint8)
    memtex.update("mx/cam.png", b)
    # The handler caches by file name until told otherwise.
    assert handler.acquireImage(mx.FilePath("memtex:/mx/cam.png")).getResourceBuffer() == first.getResourceBuffer()
    handler.clearImageCache()
    assert handler.acquireImage(mx.FilePath("memtex:/mx/cam.png")).getResourceBuffer() == b.ctypes.data


def test_saving_publishes():
    handler, loader = new_handler()
    image = mx_render.Image.create(5, 3, 4, mx_render.BaseType.FLOAT)
    image.createResourceBuffer()
    for y in range(3):
        for x in range(5):
            image.setTexelColor(x, y, mx.Color4(x, y, 0.5, 1))
    assert handler.saveImage(mx.FilePath("memtex:/mx/saved.exr"), image, False)
    t = memtex.find("mx/saved.exr")
    assert t.version == loader.last_saved_version
    level = t.level(0)
    assert level.shape == (3, 5, 4) and level.dtype == np.float32
    assert tuple(level[2, 4]) == (4, 2, 0.5, 1)
    assert t.address() != image.getResourceBuffer()  # copied: the writer may reuse its image
    # A vertical flip, as TextureBaker asks for.
    assert handler.saveImage(mx.FilePath("memtex:/mx/flipped.exr"), image, True)
    assert tuple(memtex.find("mx/flipped.exr").level(0)[0, 4]) == (4, 2, 0.5, 1)
    # share=True holds the image instead of copying it.
    loader.set_save_options(share=True, color_space="lin_rec709")
    assert handler.saveImage(mx.FilePath("memtex:/mx/shared.exr"), image, False)
    shared = memtex.find("mx/shared.exr")
    assert shared.address() == image.getResourceBuffer() and shared.color_space == "lin_rec709"
    # Pinned URIs are not saved to.
    assert not handler.saveImage(mx.FilePath("memtex:/mx/saved.exr?v=1"), image, False)


def test_registration_refusals():
    with pytest.raises(TypeError, match="_pybind11_conduit_v1_"):
        memtex.materialx.register_loader(object())
    # A pybind11 object of another type: pybind11 declines to share it.
    with pytest.raises(RuntimeError, match="declined"):
        memtex.materialx.register_loader(mx.createDocument())


def test_custom_extensions():
    # (Subclassed handlers, such as a TextureBaker's GLTextureHandler, need
    # an OpenGL context even to be created: the GPU bake test covers them.)
    handler = mx_render.ImageHandler.create(mx_render.StbImageLoader.create())
    loader = memtex.materialx.register_loader(handler, ["memtex"])
    assert loader.extensions == ["memtex"]
    a = np.zeros((2, 2, 1), np.float32)
    memtex.publish("mx/raw.memtex", a)
    memtex.publish("mx/raw.png", a)
    assert handler.acquireImage(mx.FilePath("memtex:/mx/raw.memtex")).getResourceBuffer() == a.ctypes.data
    # .png is not among them: the file loader gets it and finds no file.
    assert handler.acquireImage(mx.FilePath("memtex:/mx/raw.png")).getResourceBuffer() != a.ctypes.data


# ---------------------------------------------------------------- errors


def test_register_rejects_wrong_object_types():
    for bad in (None, "handler", 3, object(), mx.FilePath("a.png")):
        with pytest.raises((TypeError, RuntimeError)):
            memtex.materialx.register_loader(bad)
    with pytest.raises(TypeError):
        memtex.materialx.register_loader(object())


def test_register_without_conduit_is_a_type_error():
    class NoConduit:
        pass

    with pytest.raises(TypeError, match="conduit"):
        memtex.materialx.register_loader(NoConduit())


def test_register_other_materialx_version_names_both_and_registers_nothing():
    # Simulated: a second MaterialX package cannot be installed here. The fake
    # handler's conduit declines (returns None) the way pybind11 does for a
    # type of another MaterialX namespace, and its module reports a version.
    import sys
    import types

    fake_module = types.ModuleType("FakeMaterialX")
    fake_module.getVersionString = lambda: "9.9.9"
    sys.modules["FakeMaterialX"] = fake_module
    calls = []

    class FakeHandler:
        __module__ = "FakeMaterialX.PyMaterialXRender"

        def _pybind11_conduit_v1_(self, *args):
            calls.append(args)
            return None

    try:
        with pytest.raises(RuntimeError) as info:
            memtex.materialx.register_loader(FakeHandler())
    finally:
        del sys.modules["FakeMaterialX"]
    message = str(info.value)
    assert memtex.materialx.MATERIALX_VERSION in message
    assert "9.9.9" in message
    assert len(calls) == 1


def test_failed_registration_registers_nothing():
    class Fake:
        def _pybind11_conduit_v1_(self, *args):
            return None

    before = memtex.names()
    with pytest.raises(RuntimeError):
        memtex.materialx.register_loader(Fake())
    assert memtex.names() == before


def test_posix_names_rewrites_backslashes():
    doc = mx.createDocument()
    node = doc.addNode("image", "img", "color3")
    node.addInput("file", "filename").setValueString("memtex:\\a\\b\\c.png")
    other = doc.addNode("image", "img2", "color3")
    other.addInput("file", "filename").setValueString("textures\\keep.png")
    assert memtex.materialx.posix_names(doc) == 1
    assert node.getInput("file").getValueString() == "memtex:/a/b/c.png"
    assert other.getInput("file").getValueString() == "textures\\keep.png"
