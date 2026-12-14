# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""Writes the memtex textures a USD stage references to files.

For the "save scene" case: a stage whose asset paths name ``memtex:/``
textures is exported as a layer whose paths point at real image files, so it
opens without memtex (in another process, on another machine)::

    from pxr import Usd
    import memtex, memtex.usd

    result = memtex.usd.export_stage(stage, "out/shot", "shot.usda")
    result.textures[0].authored        # './textures/cam0.png'

Every asset-valued attribute is covered (UsdUVTexture ``inputs:file``,
DomeLight ``inputs:texture:file``, any other shader input), single values,
arrays and time samples. Each texture version found is written once under
``<output_dir>/<texture_dir>`` and the paths in the output layer are relative
to it. The source stage and layers are not modified: ``export_stage`` writes
the flattened stage, ``export_layer`` one layer's own opinions (sublayers and
references are not followed and keep their paths). Paths that are not
``memtex:`` paths stay as authored.
"""

from dataclasses import dataclass, field

try:
    from . import _usd
except ImportError as _error:
    from . import _import_error

    raise _import_error(_error) from _error
from .export import ExportedTexture, ExportError

__all__ = ["ExportError", "ExportedTexture", "ExportResult", "export_layer", "export_stage"]


@dataclass
class ExportResult:
    layer_path: str
    textures: list = field(default_factory=list)
    missing: list = field(default_factory=list)  # paths left as authored (skip_missing)
    rewritten: int = 0  # asset paths rewritten in the layer


def export_layer(layer, output_dir, layer_path="scene.usda", *, layer_format=None, texture_dir="textures",
                 format="auto", mips=False, mip_filter=None, overwrite="replace", skip_missing=False):
    """Exports an ``Sdf.Layer`` (its own opinions) to ``output_dir/layer_path``.

    ``layer_path`` is relative to ``output_dir`` or absolute; its extension
    picks the file format unless ``layer_format`` ("usda", "usdc") is given.
    ``format``: "auto" (png for 8 and 16 bit textures, exr for half and
    float), "png" (half and float are quantised to 8 bit), "exr", "tiff" or
    "tx" (tiled, mip-mapped TIFF from OpenImageIO's make_texture). ``mips``
    writes the mip chain in exr files (tx always has one; png and tiff cannot
    hold it); ``mip_filter`` names the OpenImageIO filter of a regenerated
    chain (tx, exr). ``overwrite``: "replace" (default), "keep" (reuse an
    existing texture file) or "fail" (raise before writing when a file
    exists). Missing textures raise :class:`ExportError` listing them, before
    anything is written; ``skip_missing=True`` leaves those paths as authored
    and returns them in ``missing``. An output path that names a layer open
    in this process (``Sdf.Layer.Find``) raises :class:`ExportError` before
    anything is written.
    """
    return _result(_usd.export_layer(layer.identifier, str(output_dir), str(layer_path), layer_format,
                                     str(texture_dir), format, bool(mips), mip_filter, overwrite,
                                     bool(skip_missing)))


def export_stage(stage, output_dir, layer_path="scene.usda", **options):
    """Exports the composed ``Usd.Stage`` as one flattened layer. Takes the
    options of :func:`export_layer`."""
    flat = stage.Flatten()  # a new anonymous layer; the stage is untouched
    return export_layer(flat, output_dir, layer_path, **options)


def _result(raw):
    if not raw["ok"]:
        raise ExportError(raw["error"], raw["missing"])
    return ExportResult(raw["layer_path"], [ExportedTexture(**t) for t in raw["textures"]], raw["missing"],
                        raw["rewritten"])
