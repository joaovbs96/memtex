// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// memtex._usd: the C++ export of memtex/usd/export.h on a layer found by
// identifier. USD's Python objects (boost.python) and nanobind share no
// types, so memtex/usd.py passes the identifier of the layer (an anonymous
// layer's identifier finds it in the same process).

// Python.h (through nanobind) comes before any standard header.
#include <nanobind/nanobind.h>

#include "export_options.h"
#include "memtex/usd/export.h"

#include <pxr/usd/sdf/layer.h>

#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <stdexcept>

namespace nb = nanobind;
using namespace memtex::usd;

namespace {

nb::dict ExportLayerById(std::string const &identifier, std::string const &outputDir, std::string const &layerPath,
                         std::optional<std::string> layerFormat, std::string const &textureDir,
                         std::string const &format, bool mips, std::optional<std::string> mipFilter,
                         std::string const &overwrite, bool skipMissing)
{
    ExportOptions options;
    options.outputDir = outputDir;
    options.layerPath = layerPath;
    options.layerFormat = layerFormat.value_or("");
    options.textureDir = textureDir;
    options.format = memtex_py::ParseExportFormat(format);
    options.mips = mips;
    options.mipOptions.filter = mipFilter.value_or("");
    options.overwrite = memtex_py::ParseExportOverwrite(overwrite);
    options.skipMissing = skipMissing;
    PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(identifier);
    if (!layer) throw std::invalid_argument("no open layer with identifier '" + identifier + "'");
    ExportResult result;
    {
        nb::gil_scoped_release release;
        result = ExportLayer(layer, options);
    }
    nb::list textures;
    for (ExportedTexture const &t : result.textures) {
        nb::dict d;
        d["uri"] = t.uri;
        d["name"] = t.name;
        d["version"] = t.version;
        d["file"] = t.file;
        d["authored"] = t.authored;
        d["kept"] = t.kept;
        textures.append(d);
    }
    nb::dict out;
    out["ok"] = result.ok;
    out["error"] = result.error;
    out["layer_path"] = result.layerPath;
    out["textures"] = textures;
    out["missing"] = nb::cast(result.missing);
    out["rewritten"] = result.rewritten;
    return out;
}

} // namespace

NB_MODULE(_usd, m)
{
    m.doc() = "memtex stage export (see memtex.usd)";
    m.def("export_layer", &ExportLayerById, nb::arg("identifier"), nb::arg("output_dir"), nb::arg("layer_path"),
          nb::arg("layer_format").none(), nb::arg("texture_dir"), nb::arg("format"), nb::arg("mips"),
          nb::arg("mip_filter").none(), nb::arg("overwrite"), nb::arg("skip_missing"));
}
