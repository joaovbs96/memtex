# Python package

`memtex` publishes numpy arrays, buffer-protocol objects and CPU DLPack
tensors without copying them. Build it with `MEMTEX_BUILD_PYTHON` and put
`<build>/bin/<config>/python` or `<install dir>/lib/python` on `PYTHONPATH`
([building](building-testing.md)). memtex is built from source; there is no wheel.

<!-- snippet: examples/snippets/stage_texture.py -->
```python
from pxr import Usd, Sdf, UsdShade   # import pxr before other bindings
import numpy as np
import memtex

stage = Usd.Stage.CreateInMemory()   # or Usd.Stage.Open("scene.usda")
texture = UsdShade.Shader.Define(stage, "/World/Material/Albedo")
texture.CreateIdAttr("UsdUVTexture")

pixels = np.zeros((512, 512, 4), np.uint8)          # (h, w) or (h, w, c), c = 1..4
v = memtex.publish("cam0.png", pixels, color_space="srgb_texture")
texture.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath(memtex.make_uri("cam0.png", v)))
```

## Functions

| Name | Returns | Raises |
|---|---|---|
| `publish(name, pixels, *, mips, copy, color_space, alpha, mip_mode, mip_filter, eager)` | version | `ValueError` (name, shape, channels, mips, options, `copy=False` with a layout that needs a copy), `TypeError` (dtype) |
| `update(name, pixels, ...)` | version | as `publish`; `KeyError` if not published |
| `publish_encoded(name, data, *, format, ...)` | version | `ValueError` |
| `publish_address(name, address, width, height, channels, dtype, *, row_stride, owner, ...)` | version | `ValueError` |
| `bump(name)` | new version of the same memory | `KeyError` |
| `remove(name)` | whether it was published | |
| `find(name_or_uri, version=0)` | `Texture` or `None` | `ValueError` for conflicting versions |
| `list()`, `names()`, `make_uri()`, `parse_uri()` | textures, names, URI, `(name, version)` or `None` | |
| `stats()`, `reset_stats()`, `collect()`, `registry_id()` | counters, queued releases, registry id | |

- dtypes `uint8`, `uint16`, `float16`, `float32`; shapes `(h, w)` or
  `(h, w, c)`, 1-4 channels; `mips` are levels 1..n.
- No copy when channels and pixels are contiguous (any row stride);
  `copy=None` copies other layouts, `copy=False` raises, `copy=True` always
  copies. The version holds the array until its last reader is gone.
- `bump` republishes memory changed in place; readers of the old version see
  the change too, so prefer a new array.
- A `Texture` has `name`, `version`, `uri`, `width`, `height`, `channels`,
  `dtype`, `color_space`, `alpha`, `kind`, `provided_levels`, `level_count`,
  `levels_ready`, `level(i)` (read-only numpy view; `IndexError`, or
  `ValueError` when building fails) and `address(i)`.
- `memtex.usd` and `memtex.materialx`: [export.md](export.md),
  [materialx.md](materialx.md).

## Errors

Python raises rather than returning errors. `find` returns `None` for unknown,
removed or released versions and `parse_uri` `None` for invalid URIs; a
rejected publish leaves the registry unchanged.

## Threads and other bindings

- Every function is thread-safe. A last reference dropped on a thread without
  the GIL is queued, never waited for, and released shortly after or by
  `memtex.collect()`.
- Only plain objects cross between memtex and other extensions, so it loads
  next to OpenUSD's and MaterialX's bindings. Import `pxr` first.
- On Windows the package adds the DLL folders in `MEMTEX_DLL_PATH`, not all of
  `PATH`; `PXR_USD_WINDOWS_DLL_PATH` does the same for USD.
