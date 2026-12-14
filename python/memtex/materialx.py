# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""memtex images in MaterialX driven from Python.

MaterialX's Python bindings (PyMaterialXRender) load images through an
``ImageHandler``; :func:`register_loader` adds the memtex image loader to
one, so image nodes reading ``memtex:/<name>`` get the published pixels
(level 0 shared, no copy, for tight rows) and images saved to
``memtex:/<name>`` (TextureBaker's baked textures, render captures) are
published instead of written to files::

    import MaterialX as mx
    from MaterialX import PyMaterialXRender as mx_render
    import memtex, memtex.materialx

    handler = mx_render.ImageHandler.create(mx_render.StbImageLoader.create())
    memtex.materialx.register_loader(handler)
    image = handler.acquireImage(mx.FilePath("memtex:/albedo.png"))

The handler picks loaders by the file name's extension (``.png``, ``.exr``,
... and ``.memtex`` by default), so published names need one, and it caches
images by file name: call ``clearImageCache()`` after publishing a new
version.

The loader is C++; the handler is a pybind11 object. Registration goes
through pybind11's cross-binding conduit, which hands out the handler's C++
pointer only to a caller built with a compatible C++ ABI and for the same
MaterialX version (MaterialX's namespace carries its version), so a mismatch
raises RuntimeError instead of corrupting anything. A bake on Windows
names its images with backslashes; :func:`posix_names` normalises them
(:func:`export_document` reads both forms). memtex must be built against the
MaterialX version of the MaterialX Python package in use.

:func:`export_document` writes the memtex textures a document references to
files and the document with paths to them, so it loads without memtex::

    result = memtex.materialx.export_document(baked, "out/material.mtlx")
    result.textures[0].authored        # './textures/baked/albedo.png'
"""

import os
from dataclasses import dataclass, field

try:
    from . import _materialx
    from ._materialx import Loader
except ImportError as _error:
    from . import _import_error

    raise _import_error(_error) from _error
from .export import ExportedTexture, ExportError

#: MaterialX version memtex's loader was built with.
MATERIALX_VERSION = _materialx.MATERIALX_VERSION


def _handler_version(handler):
    """MaterialX version of the package that provided ``handler``."""
    import sys

    top = type(handler).__module__.split(".")[0]
    for name in (top, "MaterialX"):
        module = sys.modules.get(name)
        getter = getattr(module, "getVersionString", None)
        if callable(getter):
            try:
                return str(getter())
            except Exception:  # pragma: no cover
                pass
    return "unknown"


def posix_names(document):
    r"""Rewrites the ``memtex:`` file names of a document to forward slashes.

    MaterialX joins paths with the platform's separator, so a document baked
    by a TextureBaker on Windows names its images ``memtex:\dir\a.png``.
    Memtex names always use ``/`` (``memtex:/dir/a.png``); this converts every
    ``filename`` input and value in ``document`` in place and returns the
    number of names changed.
    """
    changed = 0
    for element in document.traverseTree():
        if not hasattr(element, "getValueString") or not hasattr(element, "getType"):
            continue
        if element.getType() != "filename":
            continue
        value = element.getValueString()
        if value[:7].lower() != "memtex:" or "\\" not in value:
            continue
        element.setValueString(value.replace("\\", "/"))
        changed += 1
    return changed


def flatten_filenames(document):
    """Applies the ``fileprefix`` attributes to the ``filename`` values of a
    document, in place, and removes the attributes (like MaterialX's
    ``flattenFilenames``).

    Unlike it, a value that already is complete is left unprefixed: a
    ``memtex:`` name (so ``fileprefix="textures/"`` no longer turns
    ``memtex:/a.png`` into ``textures/memtex:/a.png``), another URI
    (``scheme:`` with two or more letters) and an absolute path. Returns the
    number of values changed. :func:`export_document` does this first.
    """
    import MaterialX as mx

    write = mx.XmlWriteOptions()
    write.writeXIncludeEnable = False
    changed, xml = _materialx.flatten_filenames(mx.writeToXmlString(document, write))
    flat = mx.createDocument()
    mx.readFromXmlString(flat, xml)
    for element in flat.traverseTree():
        if not hasattr(element, "getValueString") or not hasattr(element, "getType"):
            continue
        if element.getType() != "filename" or not element.hasValueString():
            continue
        original = document.getDescendant(element.getNamePath())
        if original is not None and original.getValueString() != element.getValueString():
            original.setValueString(element.getValueString())
    for element in list(document.traverseTree()):
        if element.hasFilePrefix():
            element.removeAttribute("fileprefix")
    return changed


def register_loader(handler, extensions=None, *, color_space="", share=False, alpha="none"):
    """Adds the memtex image loader to a MaterialX ``ImageHandler``.

    handler: a ``MaterialX.PyMaterialXRender.ImageHandler`` (or a subclass,
        such as ``GLTextureHandler``; for a renderer or a TextureBaker, use
        ``getImageHandler()``).
    extensions: file extensions the loader answers for; None for the
        defaults (common image extensions and ``memtex``).
    color_space, alpha, share: how images saved to ``memtex:/`` paths are
        published (see :meth:`Loader.set_save_options`).

    Returns the :class:`Loader` (the handler holds it too). Raises
    RuntimeError when MaterialX's bindings cannot share the handler with
    memtex (another MaterialX version or an incompatible build); the message
    names both versions. Raises TypeError for objects that are not MaterialX
    handlers.
    """
    if handler is None or isinstance(handler, (str, bytes, int, float)):
        raise TypeError(
            "register_loader expects a MaterialX ImageHandler, got %s" % type(handler).__name__
        )
    try:
        loader = _materialx.register_loader(handler, extensions)
    except RuntimeError as error:
        raise RuntimeError(
            "%s (memtex was built with MaterialX %s, the handler comes from MaterialX %s)"
            % (error, MATERIALX_VERSION, _handler_version(handler))
        ) from None
    loader.set_save_options(share=share, color_space=color_space, alpha=alpha)
    return loader


@dataclass
class ExportResult:
    document_path: str  # absolute path of the .mtlx (written unless write_document=False)
    textures: list = field(default_factory=list)  # one per file written; a UDIM set has one entry per tile
    missing: list = field(default_factory=list)  # names left as authored (skip_missing)
    rewritten: int = 0  # file name values rewritten
    xml: str = ""  # the rewritten document


def export_document(document, output_path, *, texture_dir="textures", write_document=True, format="auto",
                    mips=False, mip_filter=None, overwrite="replace", skip_missing=False):
    """Exports a MaterialX document: its ``memtex:`` textures to files and a
    copy of it with file names pointing at them, written to ``output_path``.

    The copy is flattened first (:func:`flatten_filenames`: every
    ``fileprefix`` is applied, except in front of ``memtex:`` names, and
    removed). Every ``filename`` input, in nodegraphs and nodedefs too, that
    is ``memtex:/<name>`` is exported; the ``memtex:\\<name>`` form of a bake
    on Windows is read as the same name. The new value is relative to
    ``output_path``. A ``<UDIM>`` name exports every published tile and keeps
    the token. Other file names keep their value (with any prefix applied).
    ``document`` is not modified (it is read as XML).

    ``texture_dir`` is relative to the directory of ``output_path`` (or
    absolute). ``write_document=False`` writes only the textures and returns
    the rewritten document as ``xml``. ``format``, ``mips``, ``mip_filter``
    and ``overwrite`` are those of :func:`memtex.usd.export_layer`. Missing
    textures raise :class:`ExportError` listing them, before anything is
    written; ``skip_missing=True`` keeps those names as authored and returns
    them in ``missing``.
    """
    import MaterialX as mx

    write = mx.XmlWriteOptions()
    write.writeXIncludeEnable = False
    xml = mx.writeToXmlString(document, write)
    raw = _materialx.export_document(xml, os.fspath(output_path), os.fspath(texture_dir), bool(write_document),
                                     format, bool(mips), mip_filter, overwrite, bool(skip_missing))
    if not raw["ok"]:
        raise ExportError(raw["error"], raw["missing"])
    return ExportResult(raw["document_path"], [ExportedTexture(**t) for t in raw["textures"]], raw["missing"],
                        raw["rewritten"], raw["xml"])


__all__ = ["ExportError", "ExportedTexture", "ExportResult", "Loader", "MATERIALX_VERSION", "export_document",
           "flatten_filenames", "posix_names", "register_loader"]
