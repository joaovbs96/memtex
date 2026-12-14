# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""Images in host memory served to USD, Hydra and MaterialX.

Publish a numpy array (or any buffer-protocol object or DLPack tensor) under a
name, then use ``memtex:/<name>`` wherever an image file path goes: USD asset
paths (through the memtex Ar resolver and Hio plugins), MaterialX image nodes
(through :mod:`memtex.materialx`). The array is not copied: the published
version references its memory and keeps it alive until the last reader is
gone.

    import numpy as np, memtex
    pixels = np.zeros((256, 256, 4), np.uint8)
    version = memtex.publish("cam0.png", pixels, color_space="srgb_texture")
    memtex.make_uri("cam0.png", version)   # 'memtex:/cam0.png?v=1'

The module exchanges only plain Python objects (str, int, buffers) with other
extensions, so it works next to USD's and MaterialX's Python bindings.
"""

import os as _os
import sys as _sys


def _dll_search_directories():
    # Python does not search PATH for the DLLs an extension depends on, and
    # adding every PATH entry would let any directory there (another build of
    # OpenImageIO or TBB, a planted DLL) win. The search list is explicit: the
    # memtex libraries (next to the package, or in <prefix>/bin for the install
    # layout <prefix>/lib/python/memtex), then the directories named by
    # MEMTEX_DLL_PATH (the dependencies: OpenImageIO, TBB, OpenUSD, MaterialX).
    here = _os.path.dirname(_os.path.abspath(__file__))
    candidates = [here, _os.path.join(here, "..", ".."), _os.path.join(here, "..", "..", "..", "bin")]
    candidates += _os.environ.get("MEMTEX_DLL_PATH", "").split(_os.pathsep)
    directories = []
    seen = set()
    for path in candidates:
        if not path:
            continue
        path = _os.path.abspath(path)
        key = _os.path.normcase(path)
        if key in seen:
            continue
        seen.add(key)
        directories.append(path)
    return directories


_dll_directories = []
_searched = []
if _sys.platform == "win32":
    _searched = _dll_search_directories()
    for _path in _searched:
        if not _os.path.isdir(_path):
            continue
        try:
            _dll_directories.append(_os.add_dll_directory(_path))
        except OSError:
            pass


def _import_error(error):
    lines = [
        "memtex could not load its native module: %s" % error,
        "",
        "Windows does not search PATH for the DLLs a Python extension needs. Directories searched:",
    ]
    lines += ["  " + p + ("" if _os.path.isdir(p) else "  (missing)") for p in _searched]
    lines += [
        "",
        "Set MEMTEX_DLL_PATH to the directories with memtex.dll and its dependencies (OpenImageIO, TBB;",
        "for the USD and MaterialX parts also OpenUSD's bin and lib and MaterialX's bin), separated by '%s'." % _os.pathsep,
        "OpenUSD's own Python modules read PXR_USD_WINDOWS_DLL_PATH: set it to the same directories",
        "when 'from pxr import ...' fails.",
    ]
    return ImportError("\n".join(lines))


try:
    from ._version import __version__
    from ._memtex import (
        Texture,
        bump,
        collect,
        find,
        list,
        make_uri,
        names,
        parse_uri,
        publish,
        publish_address,
        publish_encoded,
        registry_id,
        remove,
        reset_stats,
        stats,
        update,
    )
except ImportError as _error:
    if _sys.platform != "win32":
        raise
    raise _import_error(_error) from _error

__all__ = [
    "__version__",
    "Texture",
    "bump",
    "collect",
    "find",
    "list",
    "make_uri",
    "names",
    "parse_uri",
    "publish",
    "publish_address",
    "publish_encoded",
    "registry_id",
    "remove",
    "reset_stats",
    "stats",
    "update",
]
