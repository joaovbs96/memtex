# memtex

In-memory textures for OpenUSD, Hydra and MaterialX: publish an image that
lives in your process's memory under a name, and any consumer in the same
process reads it through the asset path `memtex:/<name>`, as it would read a
file.

- No file is written; raw pixels are never encoded or decoded and are copied
  only where a consumer requires it ([copies](docs/publishing.md#copies)).
- Sources: raw pixels, encoded images in memory, OpenImageIO `ImageBuf`s, or
  your own `ImageSource`. Mip chains match OpenImageIO's `make_texture`.
- USD reads `memtex:` paths through an Ar resolver; Storm and other Hio-based
  Hydra delegates through a Hio plugin; MaterialX through an image loader;
  OpenImageIO `TextureSystem`s through a zero-copy cache binding.
- Immutable, thread-safe versions: publish again to update.
- Exporters write the textures to files and re-author a stage or MaterialX
  document so it opens without memtex.
- C++ and Python (numpy arrays are published without a copy).

Textures stay in the publishing process. memtex is version 0.9.0,
experimental, and built from source only (the `memtex` name on PyPI is a
placeholder).

## Build

Needs CMake 3.22+, a C++20 compiler, OpenImageIO 3.0+ and oneTBB; optionally
OpenUSD built with imaging, MaterialX, and Python 3.10+ with nanobind, numpy
and pytest.

```
cmake -S . -B build -Dpxr_DIR=<OpenUSD install> -DTBB_DIR=<oneTBB cmake dir> \
      -DCMAKE_PREFIX_PATH=<OpenImageIO prefix> -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --config RelWithDebInfo
ctest --test-dir build -C RelWithDebInfo -LE gpu
cmake --install build --config RelWithDebInfo --prefix <install dir>
```

Put `<install dir>/lib/python` and OpenUSD's `lib/python` on `PYTHONPATH` and
`<install dir>/lib/usd` on `PXR_PLUGINPATH_NAME` (on Windows also
`MEMTEX_DLL_PATH`). Core-only builds, per-platform recipes and the full
environment: [docs/building-testing.md](docs/building-testing.md).

## Use

<!-- snippet: examples/snippets/quickstart.py -->
```python
from pxr import Ar                      # import pxr before other bindings
import numpy as np
import memtex

pixels = np.zeros((256, 256, 4), np.uint8)
pixels[..., 0] = 255                    # red
pixels[..., 3] = 255                    # opaque
version = memtex.publish("hello.png", pixels, color_space="srgb_texture")
uri = memtex.make_uri("hello.png", version)
print(uri)                                              # memtex:/hello.png?v=1
print(memtex.find("hello.png").level(0).shape)          # (256, 256, 4)

resolver = Ar.GetResolver()
asset = resolver.OpenAsset(resolver.Resolve(uri))
print(asset.GetSize())                                  # 262144 bytes of pixels
```

Any `UsdUVTexture` with `inputs:file = @memtex:/hello.png@` now reads that
array. To update it, publish again and author the new version's URI
([updates](docs/publishing.md#updates)). C++: [publishing](docs/publishing.md).

## Documentation

- [Overview](docs/overview.md): components, use cases, concepts
- [Building and testing](docs/building-testing.md)
- [Publishing and reading textures](docs/publishing.md)
- [USD, Hydra and Storm](docs/hydra-storm.md), [MaterialX](docs/materialx.md),
  [Python](docs/python.md), [exporting](docs/export.md)
- [Troubleshooting](docs/troubleshooting.md), [limitations](docs/limitations.md)
- [Architecture](docs/design.md), [examples](examples/README.md)
- [Contributing](CONTRIBUTING.md), [security](SECURITY.md)

## Licence

Apache License 2.0 ([LICENSE](LICENSE)); Copyright 2025-2026 João Vítor Silva.
Dependencies keep their own licences: OpenImageIO and oneTBB (Apache-2.0), and
optionally OpenUSD (Tomorrow Open Source Technology License 1.0), MaterialX
(Apache-2.0), nanobind and numpy (BSD-3-Clause).
