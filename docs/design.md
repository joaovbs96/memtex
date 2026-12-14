# memtex architecture

For contributors: how each piece works. memtex depends on no particular render
delegate. Claims here are covered by tests in `tests/`.

## 1. Components

| Component | What | Depends on |
|---|---|---|
| `memtex` | descriptors, registry, mips, `ImageCache` binding, `ExportTextures` | OpenImageIO, oneTBB |
| `arMemtex` | Ar URI resolver, zero-copy `ArAsset` | `memtex`, `ar` |
| `hioMemtex` | `HioImage` for pixels in memory (extension `memtex`) | `memtex`, `arMemtex`, `hio` |
| `memtexUsd` | `ExportStage`, `ExportLayer` | `memtex`, `arMemtex`, `sdf`, `usd` |
| `memtexMaterialX` | `ImageLoader`, `ExportDocument`, `FlattenFilenames` | `memtex`, MaterialXRender, MaterialXFormat |
| Python package | `_memtex`, `_usd`, `_materialx` (nanobind) | `memtex`, Python, nanobind |

Each plugin has its own resource folder, because USD registers only one of
two plugins that share a `Root`/`ResourcePath`:

```
<plugin dir>/plugInfo.json                       {"Includes": ["*/resources/"]}
<plugin dir>/arMemtex/resources/plugInfo.json    ArMemtexResolver, "uriSchemes": ["memtex"]
<plugin dir>/hioMemtex/resources/plugInfo.json   HioMemtex_Image, "imageTypes": ["memtex"]
```

## 2. Sources

`TextureDesc` holds a variant: `RawImage`, `EncodedImage`, `ImageBufImage` or
a custom `ImageSource`. Inside the library every kind is an `ImageSource`
(`src/core/sources.cpp`): `describe` (once, at publish), `view(level)` (in
place), `read(level, ...)` (into library memory) and `encoded()` (bytes for
readers with their own decoders). `publish` validates the name, description,
strides, filter and colour conversion up front; build-time failures go to
`Texture::buildError()`.

## 3. Copies

A copy is a pass that writes pixels; GPU uploads are separate.

| Input | OpenImageIO binding | Own GPU upload | Hio (Storm) |
|---|---|---|---|
| Raw, stride in whole pixels, >= 64 B tail padding | 0 | 0 | 1 row copy |
| Raw, odd stride | 1 tight copy of the level | 0 | 1 |
| Raw, no tail padding | last row band only | 0 | 1 |
| Generated mips | built once per version, shared | shared | shared |
| Colour or type conversion | 1 converted level 0 | same | same |
| Encoded `.tx` with mips | 0 copies of the bytes, 1 decode per tile | 1 decode per level | Hio's readers decode |
| `ImageBuf`, local pixels | like raw | 0 | 1 |
| `ImageBuf` on a cache, custom `read()` | 1 read into owned levels | same | same |
| MaterialX `ImageHandler` | level 0 shared for tight rows, else 1 copy | | |

The remaining copies come from APIs: `HioImage::Read` writes into the caller's
buffer; decoding is a copy; OpenImageIO ignores strides with
`add_tile(copy = false)`; evicted zero-copy tiles are re-read as copies.

## 4. OpenImageIO binding

- `ImageCache::add_file` with a stub `ImageInput`; the entry id travels in the
  `memtex:entry` config attribute.
- Tiles are row bands (`tile_width = rowStride / pixelBytes`, 64 rows), each a
  slice of the host buffer added with `add_tile(copy = false)`. The last band
  needs 64 B past the last texel (SIMD loads), else it is copied.
- One cache name per version, `memtex@v<n>:/<name>`; a rebind after unbind gets
  `memtex@v<n>.<k>:/<name>`. The stub looks up live entries by id, so a stale
  name fails cleanly.

## 5. Mips and `make_texture` parity

- `make_texture` builds every level from the previous float level. `box` is a
  2x2 average for even sizes, else a clamped bilinear sample; other filters
  use `Filter2D` and `ImageBufAlgo::resize`. Half output clamps to +-HALF_MAX.
- memtex reimplements box exactly (TBB over rows) and calls `resize` per row
  band for other filters, which is exact because each output pixel is
  independent. Conversions use `convert_image`.
- `test_mip_parity` compares every level byte for byte and thousands of
  `TextureSystem` lookups against `make_texture` files written by a separate
  process.
- Not reproduced: sharpening, highlight compensation, lat-long modes,
  constant/opaque/monochrome detection, `nchannels`, `fixnan`, power-of-two
  resize, data windows.
- 8-bit sRGB data is filtered encoded unless `convertFrom`/`convertTo` is set
  (parity needs the same OCIO config).

## 6. Threads

- TBB, not OpenImageIO's pool: work nests into host arenas, and
  `tbb::collaborative_call_once` lets waiting threads help a build.
- Registry: `std::shared_mutex` and one hash map; `publish` swaps the current
  pointer under a unique lock. Consumers hold `TexturePtr`s and take no
  registry lock on hot paths.
- `BuildTiming::Eager` or `prefetch()` enqueues the build on the registry's
  arena.

## 7. Versions and lifetime

Versions come from one counter (below 2^53, so `ArTimestamp(version)` is
exact). A version owns its descriptor, `keepAlive`, levels and decoded data;
readers hold it through `TexturePtr`. `test_concurrency` checks that no read
sees another version's pixels and every version is released once.

## 8. Ar resolver

`AR_DEFINE_RESOLVER` with `"uriSchemes": ["memtex"]`. It implements
`_CreateIdentifier` (scheme case, anchors ignored), `_Resolve`,
`_GetExtension` (`memtex` for raw sources, the format's extension for encoded
ones), `_GetAssetInfo`, `_GetModificationTimestamp` (the version) and
`_OpenAsset`; no writes.

## 9. Hio plugin

Selected through the resolver's extension, so any name works. Opens through Ar
(with a registry fallback when another resolver wraps assets). Formats:
`UNorm8[srgb]`, `UInt16`, `Float16`, `Float32`, 1-4 channels. `Read` handles
strides, flips, crops and nearest downsampling. `mip > 0` opens only when the
version has that level, so Storm stops asking and builds its own; level 0
triggers a build only when it is not in memory or the mip options convert it.

## 10. Storm

`HdStTextureUtils::GetAllMipImages` opens mip 0, 1, ... until an open fails.
Exactly halving levels are uploaded as they are. Storm keys textures by path
(`HdSt_TextureObjectRegistry`), so updates author a pinned URI; opening each
mip by that URI keeps a load from mixing versions.

## 11. MaterialX

- In USD networks the `file` input is an `SdfAssetPath`, resolved like any
  asset. In usdMtlx, MaterialX's `flattenFilenames` prefixes any name without
  a drive letter or leading `/`, before memtex sees it, so this cannot be
  repaired in the plugin.
- `ImageLoader` rebuilds URIs from `FilePath`'s POSIX form. `saveImage`
  accepts only `memtex:/<name>` and publishes a `RawImage` (copied and flipped,
  or held with `share`); other paths fall through to file loaders.
- Python registration: `ImageHandler` selects loaders by a protected
  extension set Python cannot fill, so the C++ loader is attached through
  pybind11's `_pybind11_conduit_v1_` with pybind11's platform ABI id and the
  `MaterialX::ImageHandler` type. pybind11 returns the pointer only for a
  matching ABI and type (MaterialX's namespace carries its version). Only
  CPython objects cross between the binding systems.

## 12. Known limitations

1. Evicted zero-copy tiles come back as copies; use a separate `ImageCache` or
   a large `max_memory_MB`.
2. The binding relies on undocumented OpenImageIO behaviour (`copy = false`
   ignores strides; tiles wider than the image work); tests guard it.
3. The 64 B tail padding is inferred from `OIIO_SIMD_MAX_SIZE_BYTES`.
4. Unbinding during a lookup leaves a dangling tile pointer.
5. Level 0 of a half source is not clamped to +-HALF_MAX.
6. Float parity assumes no FMA contraction (the build passes
   `-ffp-contract=off`). arm64 OpenImageIO packages usually contract, so the
   tests accept 2 codes / 1e-5 relative there and require bit equality on
   x86-64.

## 13. Python

- Arrays arrive as nanobind `ndarray`s (buffer protocol or DLPack, CPU only).
  Contiguous layouts become a `RawImage` over the array memory, held by
  `keepAlive`; others are copied once into page-aligned memory or refused.
- The `keepAlive` deleter drops references at once with the GIL held;
  otherwise it queues them and schedules `Py_AddPendingCall`, so a renderer
  thread never blocks on the GIL. After `atexit` releases are leaked.
- Mip builds and decodes in `Texture.level()` release the GIL.
- `bump` republishes the descriptor; a source with `onRelease` keeps the old
  version as its `keepAlive`.
- The extension and the USD plugins must load the same `memtex` library to
  share one registry.
