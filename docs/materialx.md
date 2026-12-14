# MaterialX

## In USD

- MaterialX image nodes (`ND_image_*`, `ND_tiledimage_*`, `ND_gltf_image_*`)
  authored in USD resolve `memtex:` paths through Ar like any asset.
- `.mtlx` documents opened through USD keep `memtex:` file names, except where
  a `fileprefix` applies: MaterialX does not treat a URI as absolute and turns
  it into `textures/memtex:/...`. Set `fileprefix=""` on the node or keep
  `memtex:` images out of prefixed scopes.
- For documents in memory, `memtex::materialx::FlattenFilenames(doc)`
  (`memtex.materialx.flatten_filenames`) applies prefixes but leaves `memtex:`
  names, other URIs and absolute paths unprefixed.

## Outside USD

`memtex::materialx::ImageLoader` serves `memtex:` names to a
`MaterialX::ImageHandler` (zero-copy for tight rows):

<!-- snippet: examples/snippets/materialx_image_handler.cpp -->
```cpp
#include <memtex/materialx/image_loader.h>

MaterialX::ImagePtr LoadCam0()
{
    auto handler = MaterialX::ImageHandler::create(memtex::materialx::ImageLoader::create());
    return handler->acquireImage("memtex:/cam0.png");
}
```

- The handler picks loaders by extension: use names with an image extension
  (the loader also answers for `.memtex`). A `?v=` query hides the extension
  from the handler, so a handler serves the current version; `loadImage`
  itself reads pinned URIs too.
- The handler caches by file name: call `clearImageCache()` after an update.

## Saving and baking

`saveImage` to `memtex:/<name>` publishes a new version of `<name>` and
declines other paths. A `TextureBaker` with output path `memtex:/<dir>`
therefore publishes its textures (from the GPU test,
`using namespace memtex; namespace mx = MaterialX;`):

<!-- snippet: tests/test_materialx_bake.cpp -->
```cpp
auto loader = materialx::ImageLoader::create();
materialx::ImageLoader::SaveOptions save;
save.colorSpace = "srgb_texture"; // what an 8-bit baker writes for colour outputs
loader->setSaveOptions(save);
mx::TextureBakerPtr baker = mx::TextureBakerGlsl::create(kSize, kSize, mx::Image::BaseType::UINT8);
baker->getImageHandler()->addLoader(loader);
baker->setOutputImagePath(mx::FilePath("memtex:/baked"));
std::string documentName;
mx::DocumentPtr baked = baker->bakeMaterialToDoc(doc, searchPath, "M_memtex", {}, documentName);
```

- Textures are named by the baker's template, here
  `memtex:/baked/M_memtex_open_pbr_surface_base_color.png`. Uniform outputs
  become constants and are not saved.
- Saved images are copied once (the baker reuses its capture image and asks
  for a flip); `SaveOptions::share` holds the image instead. `SaveOptions` also
  sets colour space, alpha and mips.
- On Windows the baked document has native separators (`memtex:\baked\...`).
  For USD convert them: `FilePath(value).asString(FilePath::FormatPosix)`, or
  `memtex.materialx.posix_names(document)` in Python.

## From Python

`memtex.materialx.register_loader` adds the memtex loader to an
`ImageHandler` of MaterialX's Python bindings, so image nodes read published
arrays and saved images are published
([materialx_openpbr_bake.py](../examples/python/materialx_openpbr_bake.py),
needs a GPU):

<!-- snippet: examples/python/materialx_openpbr_bake.py -->
```python
baker = mx_glsl.TextureBaker.create(size, size, mx_render.BaseType.UINT8)
memtex.materialx.register_loader(baker.getImageHandler(), color_space="srgb_texture")
baker.setOutputImagePath(mx.FilePath("memtex:/baked"))
baked_doc = baker.bakeMaterialToDoc(doc, search_path, "M_example", [], "")
```

The baked base colour is then
`memtex.find("baked/M_example_open_pbr_surface_base_color.png").level(0)`.

Registration uses pybind11's cross-binding conduit (pybind11 2.11.2, 2.12.1,
2.13.6 or later), which only works for the same C++ ABI and MaterialX
version. memtex must be built against the MaterialX of the Python package in
use (`memtex.materialx.MATERIALX_VERSION`); otherwise `register_loader` raises
`RuntimeError` naming both versions. A non-handler object raises `TypeError`.

## Exporting a document

`ExportDocument` writes every `memtex:` texture a document references to an
image file and writes a copy of the document that points at them:

<!-- snippet: examples/snippets/materialx_export.cpp -->
```cpp
#include <memtex/materialx/export.h>

bool SaveLook(MaterialX::DocumentPtr const &baked)
{
    memtex::materialx::DocumentExportOptions options;
    options.documentPath = "out/look/material.mtlx"; // the output document
    options.textureDir = "../maps";                  // relative to its directory, or absolute
    memtex::materialx::DocumentExportResult result = memtex::materialx::ExportDocument(baked, options);
    if (!result.ok) report(result.error);
    return result.ok;
}
```

<!-- snippet: examples/snippets/materialx_export.py -->
```python
import memtex.materialx
result = memtex.materialx.export_document(baked, "out/look/material.mtlx", texture_dir="../maps")
```

- Covers every `filename` input or default, in nodegraphs and nodedefs too,
  after `FlattenFilenames`; Windows backslash forms are accepted.
- File names in the output are relative to it; the output has no `fileprefix`.
  Included files are written inline; the input document is never modified.
  `writeDocument = false` returns the rewritten copy only.
- UDIM names write every published tile and keep the `<UDIM>` token.
- Formats, mips, naming, missing textures and overwrite policy are those of
  [export.md](export.md). Without USD or MaterialX, `memtex::ExportTextures`
  (`memtex/export.h`) writes files for a list of URIs.
- Python: `export_document(document, output_path, *, texture_dir="textures",
  write_document=True, format="auto", mips=False, mip_filter=None,
  overwrite="replace", skip_missing=False)` returns an `ExportResult` and
  raises `memtex.materialx.ExportError`.
