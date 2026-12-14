# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""The memtex Python module: publishing arrays without copies, lifetime of the
published arrays, versions, queries and errors."""

import gc
import struct
import threading
import weakref
import zlib

import pytest

np = pytest.importorskip("numpy")
import memtex  # noqa: E402


class Pixels(np.ndarray):
    """An ndarray subclass, so tests can hold a weak reference to it."""


def pattern(h, w, c, dtype, seed=0):
    """(h, w, c) array of `dtype`; c == 0 gives an (h, w) array."""
    rng = np.random.default_rng(seed)
    shape = (h, w, max(c, 1))
    if np.dtype(dtype).kind == "f":
        a = rng.random(shape, dtype=np.float32).astype(dtype)
    else:
        a = rng.integers(0, np.iinfo(dtype).max, shape, dtype=dtype)
    return a[:, :, 0] if c == 0 else a


def address(a):
    return a.__array_interface__["data"][0]


@pytest.fixture(autouse=True)
def clean_registry():
    yield
    for name in memtex.names():
        memtex.remove(name)
    gc.collect()
    memtex.collect()


@pytest.mark.parametrize("dtype", [np.uint8, np.uint16, np.float16, np.float32])
@pytest.mark.parametrize("channels", [0, 1, 2, 3, 4])
def test_zero_copy_dtypes_and_channels(dtype, channels):
    a = pattern(12, 20, channels, dtype, seed=channels)
    memtex.reset_stats()
    version = memtex.publish("zc/img.png", a, color_space="raw")
    t = memtex.find("zc/img.png")
    assert t.version == version
    assert (t.width, t.height, t.channels) == (20, 12, max(channels, 1))
    assert t.dtype == np.dtype(dtype).name
    assert t.color_space == "raw"
    # Level 0 is the array's memory, read back without a copy.
    assert t.address() == address(a)
    level = t.level(0)
    assert address(level) == address(a)
    assert not level.flags.writeable
    np.testing.assert_array_equal(level.reshape(a.shape), a)
    assert memtex.stats()["copies"] == 0
    assert memtex.stats()["allocations"] == 0


def test_buffer_protocol_and_dlpack_inputs():
    a = pattern(8, 8, 4, np.uint8)
    # memoryview: buffer protocol without numpy's array interface.
    memtex.publish("in/memoryview.png", memoryview(a))
    assert memtex.find("in/memoryview.png").address() == address(a)
    # DLPack capsule export of the array.
    memtex.publish("in/dlpack.png", a.__dlpack__())
    assert memtex.find("in/dlpack.png").address() == address(a)
    # A read-only array.
    b = a.copy()
    b.flags.writeable = False
    memtex.publish("in/readonly.png", b)
    assert memtex.find("in/readonly.png").address() == address(b)


def test_row_padding_is_used_in_place():
    big = pattern(10, 32, 4, np.uint8)
    view = big[:, :20]  # rows keep the parent's stride
    memtex.reset_stats()
    memtex.publish("stride/rows.png", view)
    t = memtex.find("stride/rows.png")
    assert t.address() == address(view)
    assert memtex.stats()["copies"] == 0
    np.testing.assert_array_equal(t.level(0), view)


def test_layouts_that_need_a_copy():
    base = pattern(8, 16, 4, np.uint16)
    strided = base[:, ::2]  # pixels not contiguous
    with pytest.raises(ValueError):
        memtex.publish("copy/strided", strided, copy=False)
    memtex.reset_stats()
    memtex.publish("copy/strided", strided)
    t = memtex.find("copy/strided")
    assert t.address() != address(base)
    assert memtex.stats()["copies"] == 1
    np.testing.assert_array_equal(t.level(0), strided)
    # Channel-planar (transposed) layout.
    planar = np.ascontiguousarray(pattern(6, 5, 3, np.float32).transpose(2, 0, 1)).transpose(1, 2, 0)
    memtex.publish("copy/planar", planar)
    np.testing.assert_array_equal(memtex.find("copy/planar").level(0), planar)
    # copy=True copies a layout that could be used in place.
    a = pattern(4, 4, 3, np.uint8)
    memtex.publish("copy/forced", a, copy=True)
    assert memtex.find("copy/forced").address() != address(a)


def test_mutation_is_visible_and_bump_gives_a_new_uri():
    a = pattern(4, 4, 4, np.uint8)
    v1 = memtex.publish("live/a.png", a)
    t1 = memtex.find("live/a.png")
    a[0, 0] = (1, 2, 3, 4)
    # Zero-copy: the published version shows the change...
    assert tuple(t1.level(0)[0, 0]) == (1, 2, 3, 4)
    # ...and a bump publishes the same memory under a new version and URI,
    # so consumers that cache by path reload it.
    v2 = memtex.bump("live/a.png")
    assert v2 > v1
    t2 = memtex.find("live/a.png")
    assert t2.version == v2 and t2.uri == memtex.make_uri("live/a.png", v2)
    assert t2.address() == address(a)
    # The old version stays reachable while held.
    assert memtex.find("live/a.png", v1).version == v1
    assert memtex.find(memtex.make_uri("live/a.png", v1)).version == v1
    del t1
    gc.collect()
    assert memtex.find("live/a.png", v1) is None


def test_update_requires_a_published_name():
    with pytest.raises(KeyError):
        memtex.update("missing.png", pattern(2, 2, 1, np.uint8))
    with pytest.raises(KeyError):
        memtex.bump("missing.png")
    v1 = memtex.publish("upd.png", pattern(2, 2, 1, np.uint8))
    v2 = memtex.update("upd.png", pattern(4, 4, 3, np.uint8, seed=3))
    assert v2 > v1
    assert memtex.find("upd.png").channels == 3


def test_array_lifetime():
    a = pattern(16, 16, 4, np.float32).view(Pixels)
    ref = weakref.ref(a)
    memtex.publish("life/a.exr", a)
    del a
    gc.collect()
    assert ref() is not None  # held by the published version
    # A reader keeps the version (and the array) after removal.
    t = memtex.find("life/a.exr")
    view = t.level(0)
    assert memtex.remove("life/a.exr")
    assert not memtex.remove("life/a.exr")
    assert memtex.find("life/a.exr") is None
    # ... and its "?v=" URI still resolves while the reader holds it.
    assert memtex.find(t.uri) is not None
    assert memtex.find(t.uri).version == t.version
    del t
    gc.collect()
    assert ref() is not None  # the level view still holds it
    del view
    gc.collect()
    assert ref() is None


def test_release_without_the_gil():
    a = pattern(8, 8, 4, np.uint8).view(Pixels)
    ref = weakref.ref(a)
    memtex.publish("life/thread.png", a)
    del a
    # The last reference goes on a thread without the GIL: the release is
    # queued, never waited for, and done under the GIL afterwards.
    queued = memtex._memtex._remove_on_thread("life/thread.png")
    assert queued >= 1
    assert memtex.collect() == 0
    gc.collect()
    assert ref() is None


def test_provided_mips():
    a = pattern(8, 12, 3, np.uint8)
    l1 = pattern(4, 6, 3, np.uint8, seed=1)
    l2 = pattern(2, 3, 3, np.uint8, seed=2)
    memtex.reset_stats()
    memtex.publish("mips/user.png", a, mips=[l1, l2], mip_mode="off")
    t = memtex.find("mips/user.png")
    assert t.provided_levels == 3 and t.level_count == 3
    assert t.address(1) == address(l1) and t.address(2) == address(l2)
    np.testing.assert_array_equal(t.level(2), l2)
    assert memtex.stats()["copies"] == 0
    # fill_missing: the provided levels, then generated ones down to 1x1.
    memtex.publish("mips/fill.png", a, mips=[l1], mip_mode="fill_missing", mip_filter="box")
    t = memtex.find("mips/fill.png")
    assert t.level_count == 4
    assert t.address(1) == address(l1)
    assert t.level(3).shape == (1, 1, 3)
    with pytest.raises(ValueError):
        memtex.publish("mips/bad.png", a, mips=[l2])
    with pytest.raises(ValueError):
        memtex.publish("mips/bad.png", a, mips=[l1.astype(np.uint16)])


def test_generated_mips_and_options():
    a = pattern(16, 16, 4, np.float16)
    memtex.publish("opt/a.exr", a, mip_mode="regenerate", mip_filter="lanczos3", alpha="straight", eager=True)
    t = memtex.find("opt/a.exr")
    assert t.alpha == "straight" and t.level_count == 5
    assert [t.level(i).shape[:2] for i in range(5)] == [(16, 16), (8, 8), (4, 4), (2, 2), (1, 1)]
    assert t.level(4).dtype == np.float16
    with pytest.raises(ValueError):
        memtex.publish("opt/bad", a, mip_filter="nope")
    with pytest.raises(ValueError):
        memtex.publish("opt/bad", a, mip_mode="nope")
    with pytest.raises(ValueError):
        memtex.publish("opt/bad", a, alpha="nope")


def test_errors():
    with pytest.raises(ValueError):
        memtex.publish("/leading-slash", pattern(2, 2, 1, np.uint8))
    with pytest.raises(ValueError):
        memtex.publish("bad?name", pattern(2, 2, 1, np.uint8))
    with pytest.raises(TypeError):
        memtex.publish("bad", pattern(2, 2, 1, np.uint8).astype(np.int32))
    with pytest.raises(TypeError):
        memtex.publish("bad", np.zeros((2, 2, 2), np.float64))
    with pytest.raises(ValueError):
        memtex.publish("bad", np.zeros((2, 2, 5), np.uint8))
    with pytest.raises(ValueError):
        memtex.publish("bad", np.zeros((2, 2, 2, 2), np.uint8))
    assert memtex.names() == []


def make_png(rgb):
    """PNG file bytes of an (h, w, 3) uint8 array."""
    h, w, _ = rgb.shape
    raw = b"".join(b"\x00" + rgb[y].tobytes() for y in range(h))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


def test_encoded_bytes():
    rgb = pattern(5, 7, 3, np.uint8)
    data = bytearray(make_png(rgb))
    memtex.publish_encoded("enc/img.png", data)
    t = memtex.find("enc/img.png")
    assert t.kind == "encoded" and (t.width, t.height, t.channels) == (7, 5, 3)
    np.testing.assert_array_equal(t.level(0), rgb)  # decoded on first use


def test_publish_address_keeps_the_owner():
    a = pattern(4, 6, 2, np.uint16).view(Pixels)
    ref = weakref.ref(a)
    memtex.publish_address("addr/a", address(a), 6, 4, 2, "uint16", owner=a)
    t = memtex.find("addr/a")
    assert t.address() == address(a)
    np.testing.assert_array_equal(t.level(0), a)
    del a, t
    gc.collect()
    assert ref() is not None
    memtex.remove("addr/a")
    gc.collect()
    assert ref() is None


def test_queries_and_uris():
    memtex.publish("q/b.png", pattern(2, 2, 1, np.uint8))
    va = memtex.publish("q/a.png", pattern(2, 2, 1, np.uint8))
    assert memtex.names() == ["q/a.png", "q/b.png"]
    assert sorted(t.name for t in memtex.list()) == ["q/a.png", "q/b.png"]
    assert memtex.make_uri("q/a.png") == "memtex:/q/a.png"
    assert memtex.make_uri("q/a.png", va) == "memtex:/q/a.png?v=%d" % va
    assert memtex.parse_uri("memtex:/q/a.png?v=7") == ("q/a.png", 7)
    assert memtex.parse_uri("file:/q/a.png") is None
    assert memtex.find("memtex:/q/a.png").version == va
    assert memtex.find("q/a.png", va + 1000) is None
    assert "memtex:/q/a.png" in repr(memtex.find("q/a.png"))


def test_concurrent_publishers():
    errors = []

    def work(k):
        try:
            for i in range(200):
                a = pattern(8, 8, 4, np.uint8, seed=i)
                memtex.publish("conc/%d.png" % k, a)
                t = memtex.find("conc/%d.png" % k)
                np.testing.assert_array_equal(t.level(0), t.level(0))
        except Exception as e:  # pragma: no cover
            errors.append(e)

    threads = [threading.Thread(target=work, args=(k,)) for k in range(4)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert not errors
    assert len(memtex.names()) == 4


def test_registry_id_is_stable_in_a_process():
    first = memtex.registry_id()
    assert isinstance(first, int) and first != 0
    assert memtex.registry_id() == first


def test_version_matches_the_project():
    import re

    assert re.fullmatch(r"\d+\.\d+\.\d+", memtex.__version__)


def test_import_error_names_the_variables():
    error = memtex._import_error(ImportError("DLL load failed"))
    text = str(error)
    assert isinstance(error, ImportError)
    assert "MEMTEX_DLL_PATH" in text and "PXR_USD_WINDOWS_DLL_PATH" in text
    assert "DLL load failed" in text
