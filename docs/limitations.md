# Limitations

- Textures live in the publishing process and in host memory: no
  cross-process or GPU sharing; Python takes CPU arrays only.
- Consumers must load textures through Ar and Hio, the MaterialX
  `ImageHandler`, or an OpenImageIO `ImageCache` / `TextureSystem`. Loaders
  that read files directly need their own integration or an
  [export](export.md).
- Tools that read assets as files (`usdz`, localisation) need an export.
- Storm caches by asset path, so an update needs a versioned URI. An in-memory
  `.tx` needs OpenUSD's OpenImageIO Hio plugin.
- Only Storm has been tested as a Hydra delegate.
- MaterialX: `fileprefix` can break `memtex:` names; baked documents have
  native separators on Windows; `memtex.materialx` must match the Python
  package's MaterialX version ([materialx.md](materialx.md)).
- UDIM: publish one name per tile. The OpenImageIO binding names each version
  `memtex@v<n>:/name`, so the host binds tiles itself.
- Internal limits of the OpenImageIO binding and mip parity:
  [design.md](design.md#12-known-limitations).

Tested on Windows (MSVC), Linux (GCC) and macOS (arm64, AppleClang).
