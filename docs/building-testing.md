# Building and testing

## Requirements

| Dependency | Version | For |
|---|---|---|
| CMake | 3.22+ | building |
| C++ compiler | C++20 (MSVC 2022, GCC 11+, AppleClang) | building |
| OpenImageIO | 3.0+ (tested 3.1) | core |
| oneTBB | tested 2022.2 | core |
| OpenUSD | built with imaging, tested 26.08 | USD plugins |
| MaterialX | the version OpenUSD was built with, tested 1.39.5 | MaterialX loader |
| Python, nanobind | 3.10+, tested 3.11 and nanobind 3.1.0 | Python package |
| numpy, pytest | recent | Python package and tests |

Platforms: Windows x64, Linux x86-64, macOS arm64. The plugins and bindings
must be built against the same OpenUSD, MaterialX, OpenImageIO and oneTBB as
the process that loads them (not the pip `usd-core`).

## Build, test, install

```
cmake -S . -B build -Dpxr_DIR=<OpenUSD install> -DTBB_DIR=<oneTBB cmake dir> \
      -DCMAKE_PREFIX_PATH=<OpenImageIO prefix> -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --config RelWithDebInfo
ctest --test-dir build -C RelWithDebInfo -LE gpu   # CPU tests
ctest --test-dir build -C RelWithDebInfo -L gpu    # Storm and MaterialX baking (GPU)
cmake --install build --config RelWithDebInfo --prefix <install dir>
```

- Add `-DMaterialX_DIR`, `-DOpenSubdiv_DIR`, `-Dnanobind_DIR`,
  `-DPython3_ROOT_DIR` or `-DPython_EXECUTABLE` (the Python OpenUSD was built
  for) when they are not found. To keep these paths off the command line, list
  the install prefixes in `CMAKE_PREFIX_PATH` or put the cache variables in a
  `CMakeUserPresets.json` (git-ignored).
- `MEMTEX_RUNTIME_DIRS` lists dependency library folders the tests need when
  they are not in a system location (build-tree binaries carry no RPATH to
  them).
- Missing optional pieces are skipped with a status line: check the configure
  output.

| Option | Default | Meaning |
|---|---|---|
| `MEMTEX_BUILD_USD` | ON | Ar and Hio plugins, `memtexUsd` |
| `MEMTEX_BUILD_MATERIALX` | ON | MaterialX loader (off when MaterialX is not found) |
| `MEMTEX_BUILD_PYTHON` | ON | Python package (off without Python 3.10+ or nanobind) |
| `MEMTEX_BUILD_TESTS` | ON | Tests |
| `MEMTEX_BUILD_GPU_TESTS` | ON with Storm | Storm render tests |
| `MEMTEX_USD_PYTHON_DIR` | `<OpenUSD>/lib/python` | OpenUSD's `pxr` for the Python tests |

## Core and Python only

```
python -m venv .venv
. .venv/bin/activate              # Linux and macOS
# .venv\Scripts\Activate.ps1      # Windows (PowerShell)
python -m pip install nanobind numpy pytest
cmake -S . -B build -DCMAKE_PREFIX_PATH=<OpenImageIO and oneTBB prefix> \
      -DPython_EXECUTABLE=<path to the venv's python> \
      -DMEMTEX_BUILD_USD=OFF -DMEMTEX_BUILD_MATERIALX=OFF -DCMAKE_BUILD_TYPE=RelWithDebInfo
```

Then, with `<build>/bin/<config>/python` on `PYTHONPATH`:

<!-- snippet: examples/snippets/core_check.py -->
```python
import numpy as np
import memtex

version = memtex.publish("hello.png", np.full((64, 64, 4), 255, np.uint8))
texture = memtex.find("hello.png")
print(texture.uri, texture.width, texture.height)     # memtex:/hello.png?v=1 64 64
```

## Getting the dependencies

- Linux: OpenImageIO 3.x is packaged in Fedora 44+ (`OpenImageIO-devel
  tbb-devel`) and Debian testing; elsewhere build it from source. GCC 11+.
- macOS: `brew install cmake ninja openimageio tbb`, with
  `-DCMAKE_PREFIX_PATH=$(brew --prefix)`.
- Windows: Visual Studio 2022; build OpenImageIO from source, take oneTBB from
  its release binaries; configure with `-G "Visual Studio 17 2022" -A x64`.
- OpenUSD with the plugins: use OpenUSD's own script with oneTBB (its default
  TBB has no CMake package):

```
python <OpenUSD source>/build_scripts/build_usd.py --python --imaging --materialx --onetbb \
       --no-usdview --no-examples --no-tutorials --no-tests --no-docs <usd install>
cmake -S . -B build -Dpxr_DIR=<usd install> -DTBB_DIR=<usd install>/lib/cmake/TBB \
      -DMaterialX_DIR=<usd install>/lib/cmake/MaterialX \
      -DOpenSubdiv_DIR=<usd install>/lib/cmake/OpenSubdiv \
      -DCMAKE_PREFIX_PATH=<OpenImageIO prefix> -DCMAKE_BUILD_TYPE=RelWithDebInfo
```

Add `--usdview` (and PySide6) to view textures in
[usdview](hydra-storm.md#usdview).

## The install tree and the plugin path

```
bin/      memtex, arMemtex, hioMemtex, memtexUsd, memtexMaterialX (Windows DLLs)
lib/      libraries (Linux; import libraries on Windows), cmake/memtex/, python/memtex/
lib/usd/  plugInfo.json, arMemtex/resources/plugInfo.json, hioMemtex/resources/plugInfo.json
include/memtex/
```

`lib` may be `lib64`. Linux and macOS binaries carry relative RPATHs; Windows
needs `MEMTEX_DLL_PATH`. A build tree uses `<build>/bin/<config>/usd` and
`<build>/bin/<config>/python`. USD must find the plugins before its first
`ArGetResolver()` call:

```
# Linux and macOS
export PYTHONPATH=<install dir>/lib/python:<OpenUSD>/lib/python
export PXR_PLUGINPATH_NAME=<install dir>/lib/usd

# Windows PowerShell
$env:PYTHONPATH = "<install dir>\lib\python;<OpenUSD>\lib\python"
$env:PXR_PLUGINPATH_NAME = "<install dir>\lib\usd"
$env:MEMTEX_DLL_PATH = "<install dir>\bin;<OpenUSD>\lib;<OpenUSD>\bin;<OpenImageIO>\bin;<oneTBB>\bin"
$env:PXR_USD_WINDOWS_DLL_PATH = $env:MEMTEX_DLL_PATH
```

Or register the folder in code:

<!-- snippet: examples/snippets/register_plugins.cpp -->
```cpp
PlugRegistry::GetInstance().RegisterPlugins(pluginDir); // "<install dir>/lib/usd"; before the first ArGetResolver()
```

## Using the installed package

<!-- snippet: tests/package/CMakeLists.txt -->
```cmake
find_package(memtex CONFIG REQUIRED)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE memtex::memtex memtex::arMemtex)
```

Targets: `memtex::memtex`, `memtex::arMemtex`, `memtex::memtexUsd`,
`memtex::memtexMaterialX`.

## Tests

- C++ tests are programs in `tests/`; Python tests are pytest modules in
  `tests/python/`; `examples/python/` scripts run as `example_*`.
- `gpu`-labelled tests render with Storm or bake with MaterialX; run them when
  you change the Hio plugin or anything Storm reads.
- Code blocks in the docs are copies of the `[doc]` regions of files in
  `examples/snippets/` (and a few tests); `test_python_doc_snippets` checks
  them.

## Versioning and compatibility

- Semantic versioning: the headers in `include/memtex/` and the Python
  packages keep source compatibility within a major version; everything else
  is internal. There is no binary compatibility: rebuild against each release.
  The CMake package accepts the same major version.
- The core exposes OpenImageIO types, so the application must use the same
  OpenImageIO.
- Keep one copy of the memtex core per process: two copies have separate
  registries ([troubleshooting](troubleshooting.md)).
