# Examples

Python examples. They need the memtex package on `PYTHONPATH` and the
environment of [the plugin path](../docs/building-testing.md#the-install-tree-and-the-plugin-path).
Each runs as a test (`example_*`).

| Example | Shows | Needs |
|---|---|---|
| `python/publish_arrays.py` | dtypes, zero-copy publishing, mips, versions, lifetime, `bump` | numpy |
| `python/usd_stage.py` | an array as a `UsdUVTexture`, an update, and `export_stage` | OpenUSD, memtex USD plugins |
| `python/streaming_updates.py` | a new array and URI every frame | OpenUSD, memtex USD plugins |
| `python/materialx_openpbr_bake.py` | an OpenPBR material baked with `TextureBaker` into memtex | MaterialX Python of memtex's version, an OpenGL GPU |

```
python examples/python/publish_arrays.py
python examples/python/usd_stage.py [output_dir]
python examples/python/streaming_updates.py [frames]
python examples/python/materialx_openpbr_bake.py [size]
```

Only `usd_stage.py` writes files (to `output_dir`, or a temporary folder).

`snippets/` holds complete files for the code shown in the README and
`docs/`, and a few more, each built or run as a test (`snippet_*`).
