# Exporting a stage

`memtexUsd` writes every `memtex:` texture a stage references to an image file
and authors a layer that points at those files, so the scene opens without
memtex (another process, machine, `usdz` packaging or localisation).

<!-- snippet: examples/snippets/export_stage.cpp -->
```cpp
#include <memtex/usd/export.h>

bool SaveShot(UsdStageRefPtr const &stage)
{
    memtex::usd::ExportOptions options;
    options.outputDir = "out/shot";
    options.layerPath = "shot.usda";            // relative to outputDir, or absolute
    options.format = memtex::usd::ExportFormat::Auto; // png (8/16 bit) or exr (half/float)
    memtex::usd::ExportResult result = memtex::usd::ExportStage(stage, options);
    if (!result.ok) report(result.error);
    return result.ok;
}
```

<!-- snippet: examples/snippets/export_stage.py -->
```python
import memtex.usd
result = memtex.usd.export_stage(stage, "out/shot", "shot.usda", format="auto")
```

- **Covered:** every asset and asset-array attribute, defaults and time
  samples. Other paths stay as authored.
- **Source untouched:** `ExportStage` writes the flattened stage,
  `ExportLayer` one layer's own opinions. An output path that names a layer
  open in the process (a source layer, or one still held) fails the export
  before anything is written.
- **Paths:** `<outputDir>/<textureDir>/<name>.<ext>` (`textureDir` defaults to
  `textures`), referenced relative to the layer. Each version is written once;
  pinned versions get `_v<N>` names. Names are sanitised and stay under the
  output folder.
- **Formats:** `Auto` (png for 8/16 bit, exr for half/float), `Png`, `Exr`,
  `Tiff`, `Tx` (`make_texture`). Lossless formats of the texture's type
  reproduce level 0 exactly. The colour space is written as `oiio:ColorSpace`;
  straight alpha is stored unassociated.
- **Mips:** `options.mips` writes the whole chain into `Exr` (`Tx` always has
  one), generating levels a texture without mips lacks; `mipOptions` takes the
  publishing fields.
- **Missing textures** fail the export before anything is written;
  `skipMissing` keeps those paths and lists them in `result.missing`.
- **Overwrite:** `Replace` (default), `Keep` or `Fail`.

Python: `export_stage(stage, output_dir, layer_path="scene.usda", ...)` and
`export_layer(layer, ...)` take `texture_dir`, `format`, `mips`, `mip_filter`,
`overwrite`, `skip_missing` and `layer_format`, return an `ExportResult` and
raise `memtex.usd.ExportError`.
