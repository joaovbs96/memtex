# Troubleshooting

## `memtex:` paths do not resolve

- Put the plugin folder (`<prefix>/lib/usd`) on `PXR_PLUGINPATH_NAME`, or call
  `PlugRegistry::GetInstance().RegisterPlugins(...)`, before USD creates its
  resolver (the first stage open or asset resolution). Later registration is
  ignored without an error.
- The texture must be published in the same process; a separate `usdview`
  does not see it.
- `Ar.GetResolver().Resolve("memtex:/name")` is empty when the name is not
  published or the resolver is not memtex's.

## `DLL load failed`, "entry point not found", 0xc0000139

- Another build of OpenUSD, oneTBB, OpenImageIO or MaterialX is first on
  `PATH`. Put the matching folders first, or in `MEMTEX_DLL_PATH` and
  `PXR_USD_WINDOWS_DLL_PATH`.
- Import `pxr` before other packages: PySide6, for example, ships an older
  `msvcp140.dll`.
- memtex must be built against the same libraries as the process.

## Published, but not found (two registries)

Two copies of the memtex core in one process have separate registries. Compare
`memtex.registry_id()` (C++: `Registry::global().id()`) with the id
`TF_DEBUG=MEMTEX_AR` prints, and keep one `memtex` library per process.

## MaterialX

- `register_loader` raises `RuntimeError`: memtex was built against another
  MaterialX than the Python package (`memtex.materialx.MATERIALX_VERSION`).
- `textures/memtex:/...`: a `fileprefix` applied to a `memtex:` name. Set
  `fileprefix=""`, keep `memtex:` images out of prefixed scopes, or flatten
  with `FlattenFilenames` ([materialx.md](materialx.md#in-usd)).

## The texture does not update

Consumers cache by asset path: author the new version's URI
([updates](publishing.md#updates)). MaterialX's `ImageHandler` needs
`clearImageCache()`. A pinned URI always shows its version, and stops
resolving when no reader holds it.

## `usdz` packaging or localisation fails

These tools read assets as files. Export first ([export.md](export.md)).
