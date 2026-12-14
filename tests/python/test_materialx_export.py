# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""Exporting the memtex textures of a MaterialX document to files
(memtex.materialx.export_document): files with the published pixels, relative
names in nodegraphs, under fileprefix attributes, in the backslash form and
as UDIM sets, the input document untouched, the output loading without
memtex, missing textures and the overwrite policy."""

import gc
import os

import pytest

np = pytest.importorskip("numpy")
mx = pytest.importorskip("MaterialX")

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


def pattern(h, w, c, dtype, seed):
    rng = np.random.default_rng(seed)
    if dtype == np.uint8:
        return rng.integers(0, 256, (h, w, c), dtype=np.uint8)
    if dtype == np.uint16:
        return rng.integers(0, 65536, (h, w, c), dtype=np.uint16)
    return (rng.random((h, w, c), dtype=np.float32) * 4 - 0.5).astype(dtype)


DOCUMENT = r"""<?xml version="1.0"?>
<materialx version="1.39">
  <nodedef name="ND_mxe_env" node="mxe_env">
    <input name="map" type="filename" value="memtex:/mxe/env.exr" uniform="true" />
    <output name="out" type="color3" />
  </nodedef>
  <image name="albedo" type="color3">
    <input name="file" type="filename" value="memtex:/mxe/albedo.png" />
  </image>
  <image name="disk" type="color3">
    <input name="file" type="filename" value="textures/on_disk.png" />
  </image>
  <image name="baked" type="color3">
    <input name="file" type="filename" value="memtex:\mxe\baked\nrm.png" />
  </image>
  <image name="tiles" type="color3">
    <input name="file" type="filename" value="memtex:/mxe/tile.&lt;UDIM&gt;.png" />
  </image>
  <nodegraph name="graph">
    <image name="rough" type="float">
      <input name="file" type="filename" value="memtex:/mxe/rough.png" />
    </image>
  </nodegraph>
  <nodegraph name="prefixed" fileprefix="memtex:/mxe/pre/">
    <image name="image" type="color3">
      <input name="file" type="filename" value="x.png" />
    </image>
  </nodegraph>
</materialx>"""

NAMES = {
    "mxe/albedo.png": (8, 8, 3, np.uint8),
    "mxe/rough.png": (8, 8, 1, np.uint16),
    "mxe/env.exr": (8, 16, 3, np.float32),
    "mxe/baked/nrm.png": (8, 8, 3, np.uint8),
    "mxe/pre/x.png": (8, 8, 3, np.uint8),
    "mxe/tile.1001.png": (8, 8, 3, np.uint8),
    "mxe/tile.1002.png": (8, 8, 3, np.uint8),
    "mxe/tile.1011.png": (8, 8, 3, np.uint8),
}


@pytest.fixture
def scene():
    data = {}
    for seed, (name, (h, w, c, dtype)) in enumerate(NAMES.items()):
        data[name] = pattern(h, w, c, dtype, seed)
        memtex.publish(name, data[name])
    doc = mx.createDocument()
    mx.readFromXmlString(doc, DOCUMENT)
    return doc, data


def file_pixels(path):
    """Pixels of an image file, decoded by OpenImageIO through memtex."""
    with open(path, "rb") as f:
        raw = f.read()
    ext = os.path.splitext(path)[1].lstrip(".")
    memtex.publish_encoded("mxe/readback", np.frombuffer(raw, np.uint8), format=ext)
    pixels = np.array(memtex.find("mxe/readback").level(0))
    memtex.remove("mxe/readback")
    return pixels


def xml(doc):
    options = mx.XmlWriteOptions()
    options.writeXIncludeEnable = False
    return mx.writeToXmlString(doc, options)


def test_export_document_files_and_names(tmp_path, scene):
    doc, data = scene
    before = xml(doc)
    out = tmp_path / "look" / "material.mtlx"
    result = memtex.materialx.export_document(doc, out, texture_dir="../maps")
    assert xml(doc) == before  # the input is untouched
    assert result.rewritten == 6
    assert len(result.textures) == 8  # three tiles, the others once
    assert result.missing == []
    assert os.path.isfile(result.document_path)

    for texture in result.textures:
        assert os.path.isfile(texture.file)
        assert "\\" not in texture.uri
        name = texture.uri[len("memtex:/"):]
        assert np.array_equal(file_pixels(texture.file), data[name]), name

    # The output loads with nothing published: every name is a file next to it.
    for name in list(memtex.names()):
        memtex.remove(name)
    gc.collect()
    memtex.collect()
    written = mx.createDocument()
    mx.readFromXmlFile(written, str(out))
    assert "memtex:" not in xml(written)
    assert written.getDescendant("prefixed").hasFilePrefix() is False
    values = {}
    for element in written.traverseTree():
        if hasattr(element, "getType") and element.getType() == "filename":
            values[element.getNamePath()] = element.getResolvedValueString()
    assert values["prefixed/image/file"] == "../maps/mxe/pre/x.png"
    assert values["baked/file"] == "../maps/mxe/baked/nrm.png"
    assert values["graph/rough/file"] == "../maps/mxe/rough.png"
    assert values["ND_mxe_env/map"] == "../maps/mxe/env.exr"
    assert values["disk/file"] == "textures/on_disk.png"
    assert values["tiles/file"] == "../maps/mxe/tile.<UDIM>.png"
    for path, value in values.items():
        if path == "disk/file":
            continue
        for tile in ("1001", "1002", "1011") if "<UDIM>" in value else (None,):
            name = value.replace("<UDIM>", tile) if tile else value
            assert os.path.isfile(os.path.join(out.parent, name)), name


def test_export_document_formats(tmp_path, scene):
    doc, data = scene
    result = memtex.materialx.export_document(doc, tmp_path / "m.mtlx", format="tiff", write_document=False)
    assert not (tmp_path / "m.mtlx").exists()
    assert 'value="./textures/mxe/albedo.tif"' in result.xml
    assert np.array_equal(file_pixels(str(tmp_path / "textures" / "mxe" / "albedo.tif")), data["mxe/albedo.png"])


def test_export_document_missing_and_overwrite(tmp_path, scene):
    doc, _ = scene
    gone = doc.addNode("image", "gone", "color3")
    gone.addInput("file", "filename").setValueString("memtex:\\mxe\\never.png")
    out = tmp_path / "miss" / "m.mtlx"
    with pytest.raises(memtex.materialx.ExportError) as error:
        memtex.materialx.export_document(doc, out)
    assert "memtex:/mxe/never.png" in str(error.value)
    assert error.value.missing == ["memtex:/mxe/never.png"]
    assert not (tmp_path / "miss").exists()  # nothing written

    result = memtex.materialx.export_document(doc, out, skip_missing=True)
    assert result.missing == ["memtex:/mxe/never.png"]
    written = mx.createDocument()
    mx.readFromXmlFile(written, str(out))
    assert written.getDescendant("gone/file").getValueString() == "memtex:/mxe/never.png"

    with pytest.raises(memtex.materialx.ExportError, match="already exist"):
        memtex.materialx.export_document(doc, out, skip_missing=True, overwrite="fail")
    kept = memtex.materialx.export_document(doc, out, skip_missing=True, overwrite="keep")
    assert kept.textures and all(t.kept for t in kept.textures)
    with pytest.raises(ValueError):
        memtex.materialx.export_document(doc, out, format="bmp")


def test_flatten_filenames():
    doc = mx.createDocument()
    mx.readFromXmlString(
        doc,
        """<?xml version="1.0"?>
<materialx version="1.39">
  <nodegraph name="g" fileprefix="textures/">
    <image name="mem" type="color3"><input name="file" type="filename" value="memtex:/a.png" /></image>
    <image name="rel" type="color3"><input name="file" type="filename" value="b.png" /></image>
    <image name="abs" type="color3"><input name="file" type="filename" value="/data/c.png" /></image>
  </nodegraph>
</materialx>""",
    )
    assert memtex.materialx.flatten_filenames(doc) == 1

    def value(name):
        return doc.getNodeGraph("g").getNode(name).getInput("file").getValueString()

    assert value("mem") == "memtex:/a.png"
    assert value("rel") == "textures/b.png"
    assert value("abs") == "/data/c.png"
    assert not any(e.hasFilePrefix() for e in doc.traverseTree())
    assert memtex.materialx.flatten_filenames(doc) == 0
