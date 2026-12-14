# Publishing and reading textures

C++ programs link `memtex::memtex`; Python: [python.md](python.md).

## Publishing a texture

<!-- snippet: examples/snippets/publish.cpp -->
```cpp
#include <memtex/texture.h>

#include <cstring>
#include <iostream>

int main()
{
    const int w = 64, h = 64;
    // Page-aligned memory with tail padding: every consumer's zero-copy path.
    memtex::PixelBuffer buf = memtex::AllocatePixels(w, h, 4, memtex::PixelType::UInt8);
    std::memset(buf.data(), 0xFF, buf.bytes); // never written again once published

    memtex::RawImage raw;
    raw.width = w;
    raw.height = h;
    raw.channels = 4;
    raw.type = memtex::PixelType::UInt8;
    raw.pixels = buf.data();
    raw.rowStride = buf.rowStride;
    raw.tailPadding = buf.tailPadding;

    memtex::TextureDesc desc;
    desc.source = raw;
    desc.colorSpace = "srgb_texture";
    desc.keepAlive = buf.memory;            // released with the last reader
    desc.mips.mode = memtex::MipMode::FillMissing;

    std::string error;
    uint64_t version = memtex::Registry::global().publish("hello.png", std::move(desc), &error);
    if (!version) { std::cerr << error << "\n"; return 1; }

    memtex::TexturePtr texture = memtex::Registry::global().find("hello.png");
    std::cout << texture->uri() << " " << texture->info().width << "x" << texture->info().height << "\n";
}
```

Other sources:

<!-- snippet: examples/snippets/sources.cpp -->
```cpp
// An encoded image held in memory (a .tx with or without mips, a .png, ...).
memtex::TextureDesc encoded;
encoded.source = memtex::EncodedImage{bytes.data(), bytes.size(), "png"};
registry.publish("encoded.png", std::move(encoded));

// OpenImageIO ImageBufs, level 0 first (optionally more levels).
memtex::TextureDesc buffers;
buffers.source = memtex::ImageBufImage{{level0, level1}};
registry.publish("buffers.png", std::move(buffers));

// Anything else: implement memtex::ImageSource (describe, then view() for
// levels in memory or read() for levels that must be produced).
memtex::TextureDesc custom;
custom.source = std::shared_ptr<const memtex::ImageSource>(std::make_shared<MySource>());
registry.publish("custom.png", std::move(custom));
```

Raw pixels and encoded bytes are not copied: keep them alive while the version
is published, or hand ownership to `TextureDesc::keepAlive`.
`AllocatePixels` gives page-aligned memory with tail padding, which every
consumer can use without a copy.

### Mip levels

`MipOptions::mode`: `Off` (provided levels only), `FillMissing` (registry
default: provided levels, then generated down to 1x1), `Regenerate` (level 0,
then generated), `Inherit` (descriptor default: `Registry::setDefaultMipOptions`).

- `filter`: `box` (default) reproduces `make_texture`'s chain bit for bit on
  x86-64 (within rounding on arm64); any OpenImageIO filter name reproduces
  `maketx --filter`.
- `convertFrom`/`convertTo` reproduce `--colorconvert`, `levelType` `-d`.
- Levels are built lazily, once per version, in parallel with oneTBB
  (`BuildTiming::Eager` builds at once). Concurrent first users join one
  build.

### Colour spaces and alpha

`TextureDesc::colorSpace` (`color_space=`) labels how pixels are encoded
(`srgb_texture`, `lin_rec709`, `raw`; empty is unknown). Pixels are converted
only with `convertFrom`/`convertTo`, and converted levels carry `convertTo`
as their label (`Texture::levelColorSpace()`); generated mips filter the
stored values, as `make_texture` does.

- Hio plugin (raw sources; encoded bytes go to Hio's own readers): 8-bit
  data whose label contains `srgb` (and not `lin`) is sRGB,
  other labels linear. A USD `sourceColorSpace` of `sRGB` or `raw` wins; on
  `auto` the label decides and untagged 8-bit RGB/RGBA is sRGB. 16-bit and
  float data are linear.
- Export, and the OpenImageIO binding for decoded or generated levels, write
  the label as `oiio:ColorSpace`; encoded bytes bound as they are keep their
  file's metadata. `alpha` (`None`, `Straight`, `Premultiplied`) marks
  straight alpha as unassociated on export.

### Copies

- Raw pixels and local `ImageBuf`s are never copied by memtex for provided
  levels; encoded bytes are only decoded where pixels are needed; generated
  levels are built once and shared.
- The Hio path costs one CPU copy (`HioImage::Read` writes into the caller's
  buffer).
- `memtex::GetStats()` counts every copy and allocation. The full table:
  [design.md](design.md#3-copies).

## `memtex:` URIs

- `memtex:/<name>` is the current version; `memtex:/<name>?v=<n>` pins a
  version while any reader holds it (`Texture::uri()` returns this form).
- After `remove(name)`, `memtex:/<name>` stops resolving; held pinned versions
  still resolve.
- Names are opaque and case-sensitive: not percent-decoded, no leading `/`,
  no `?`, `#`, `\` or control characters. The extension does not choose the
  reader. URIs have no authority and are absolute (anchoring leaves them
  unchanged).

## Errors

- `Registry::publish` returns `0` and sets the optional `std::string *` to the
  reason (invalid name, a source that cannot be described, an unknown filter,
  a one-sided colour conversion); the registry is unchanged. It throws only
  `std::bad_alloc`.
- `find` returns an empty `TexturePtr` for unknown, removed or released
  versions; `remove` returns whether the name was published.
- A build that fails on first use leaves `levels()` empty and the reason in
  `buildError()`; the version stays published.
- `ParseUri` returns `std::nullopt`; `CacheBinding::bind` an empty name; the
  exporters a result with `ok == false`. Python raises instead
  ([python.md](python.md#errors)).

## Updates

Publish again under the same name: old readers keep their version, new
lookups get the new one, and `Registry::addListener` callbacks run. Consumers
that cache by asset path (Storm does) need the new version's URI:

<!-- snippet: examples/snippets/update_usd.cpp -->
```cpp
uint64_t v = registry.publish("cam0.png", std::move(desc));
textureShader.GetInput(TfToken("file")).Set(SdfAssetPath(memtex::MakeUri("cam0.png", v)));
```

The edit goes through USD change processing, and a lookup never mixes two
versions. Hosts that own their render index can instead call
`resourceRegistry->ReloadResource(HdResourceTypeTokens->texture, "memtex:/cam0.png")`
(untested).

## OpenImageIO TextureSystem

Bind published textures into an `ImageCache` without copying them:

<!-- snippet: examples/snippets/oiio_texture_system.cpp -->
```cpp
#include <memtex/oiio_cache.h>
#include <OpenImageIO/texture.h>

bool Sample(std::shared_ptr<OIIO::ImageCache> const &imageCache, float s, float t, float result[4])
{
    auto textureSystem = OIIO::TextureSystem::create(false, imageCache);
    memtex::oiio::CacheBinding binding(imageCache);
    memtex::TexturePtr texture = memtex::Registry::global().find("cam0.png");
    OIIO::ustring name = binding.bind(texture); // "memtex@v<n>:/cam0.png": one name per version
    OIIO::TextureOpt options;
    bool ok = textureSystem->texture(name, options, s, t, 0, 0, 0, 0, 4, result);
    binding.unbind(texture); // once no lookup uses the name any more
    return ok;
}
```

Tiles point into host memory. Each bound name is one version; unbind it only
once no lookup uses the name.

## Threads and lifetimes

- Every `Registry` call is thread-safe; a published `Texture` is immutable and
  its readers can run on any thread. `CacheBinding::bind` is thread-safe;
  `unbind` must not race a lookup of that name.
- A custom `ImageSource` must allow concurrent const calls.
- Never write into a published buffer: publish a new one (a ring of 2-3) and
  reuse a buffer after its `onRelease`. Forking is not supported.
- A version lives while anyone holds it (registry, `TexturePtr`, Ar asset, Hio
  image, cache binding, MaterialX image). `remove()` drops only the registry's
  reference.
- `onRelease` runs once, on the thread that drops the last reference, after
  memtex's memory and `keepAlive` are released, with no registry lock held. It
  runs in a destructor and must not throw.
- Listeners run after each `publish`/`remove`, on the calling thread, outside
  the lock (they may call back; guard recursion). Notifications for one name
  from several threads can arrive out of order: call `find`. `removeListener`
  does not wait for a notification in flight, so keep captured objects alive.
  Exceptions are caught and printed. Listeners are C++ only.
