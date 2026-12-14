# Overview

memtex hands images that live in an application's memory to USD, Hydra and
MaterialX consumers in the same process, through the asset path
`memtex:/<name>`. How each piece works inside: [design.md](design.md).

## Components

| Component | What | Needs | Option |
|---|---|---|---|
| `memtex` (core) | Versioned registry, sources, mips, OpenImageIO `ImageCache` binding, `ExportTextures` | OpenImageIO, oneTBB | always |
| `arMemtex` | Ar URI resolver for `memtex:`, zero-copy assets | OpenUSD | `MEMTEX_BUILD_USD` |
| `hioMemtex` | `HioImage` for pixels in memory (Storm, Hio-based delegates) | OpenUSD with imaging | `MEMTEX_BUILD_USD` |
| `memtexUsd` | Stage and layer export | OpenUSD | `MEMTEX_BUILD_USD` |
| `memtexMaterialX` | MaterialX `ImageLoader` and document export | MaterialX of the exact version in use | `MEMTEX_BUILD_MATERIALX` |
| `memtex` Python package | numpy, buffer and CPU DLPack publishing; `memtex.usd`, `memtex.materialx` | Python 3.10+, nanobind | `MEMTEX_BUILD_PYTHON` |

Your own GPU renderer can upload `Texture::levels()` directly.

```mermaid
flowchart LR
    app["Application<br/>publish()"] --> reg[("Registry<br/>memtex:/name?v=n")]
    reg --> ar["arMemtex<br/>Ar resolver"] --> stages["USD stages"]
    ar --> hio["hioMemtex"] --> storm["Storm, Hio-based delegates"]
    reg --> loader["memtexMaterialX<br/>ImageLoader"] <--> mx["MaterialX ImageHandler,<br/>TextureBaker"]
    reg --> oiio["CacheBinding"] --> ts["OpenImageIO TextureSystem"]
    reg --> exp["Exporters"] --> files["Image files and a layer<br/>or .mtlx without memtex"]
```

## Use cases

- Painting, baking, colour correction or editing tools that preview each edit
  in Storm or MaterialX without saving files.
- Preprocessing textures in host code (channel packing, conversion,
  generation) before MaterialX reads them.
- Baking procedural MaterialX graphs with `TextureBaker` straight into memtex.
- Images that are not files: from a database, network, archive or encrypted
  store, or on read-only file systems.
- Synthetic textures for tests.
- Per-frame updates (model outputs, live feeds, simulations): publish a new
  version each frame and author its URI
  ([streaming_updates.py](../examples/python/streaming_updates.py)). Each
  update is a new version and a USD edit, and Storm keeps one GPU texture per
  URI until it collects them.

memtex is not GPU texture sharing, not cross-process, not storage (nothing
survives the process; use [export](export.md)), not an image processing
library, and not an asset management system (it resolves only `memtex:`).

## Concepts

- **Registry.** `Registry::global()` (Python: module functions) holds textures
  by name. `publish(name, ...)` returns a version (1, 2, ...); `find(name)`
  returns the current one; `remove(name)` drops the name.
- **URIs.** `memtex:/<name>` is the current version; `memtex:/<name>?v=<n>`
  pins one. Names are case-sensitive and are not file paths.
- **Versions.** A version never changes. Readers that hold an old version keep
  it; consumers that cache by path (Storm) need the new URI authored.
- **Sources.** Raw pixels (uint8, uint16, half, float, 1-4 channels, any row
  stride) are used in place; encoded bytes are decoded only where needed.
- **Colour space.** A label for how pixels are encoded (`srgb_texture`,
  `lin_rec709`, `raw`); memtex converts only when asked.
- **Mips.** Provided levels are used as they are; missing ones are generated
  lazily, once per version.
- **Lifetime.** A version lives while anyone holds it. The host must not
  write into a published buffer ([threads and lifetimes](publishing.md#threads-and-lifetimes)).
