// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// memtex.materialx: registers the memtex MaterialXRender image loader with an
// ImageHandler created by MaterialX's Python bindings (pybind11).
//
// The two binding systems share no types. The handler's C++ pointer is
// obtained through pybind11's cross-binding conduit: the documented method
//   _pybind11_conduit_v1_(platform_abi_id, type_info_capsule, b"raw_pointer_ephemeral")
// of every object bound by pybind11 2.11.2, 2.12.1, 2.13.6 or later.
// pybind11 answers with the pointer only when
//   - the platform ABI id equals its own (compiler family, C++ standard
//     library ABI, CRT on Windows, debug/release), so the two modules can call
//     each other's C++ code, and
//   - the requested std::type_info names a type registered with pybind11 that
//     the object is (or derives from). MaterialX's types live in a namespace
//     carrying the MaterialX version (MaterialX_v1_39_5), so the type only
//     matches a MaterialX of the same version.
// Otherwise it returns None and nothing is touched. With the pointer, this
// module calls ImageHandler::addLoader on the handler from its own copy of
// MaterialXRender. That relies on both copies being the same MaterialX
// version built with an ABI-compatible toolchain, which the checks above
// establish; MaterialX's Python modules, each linking MaterialX statically,
// already share objects among themselves on the same terms.

// Python.h (through nanobind) comes before any standard header.
#include <nanobind/nanobind.h>

#include "export_options.h"
#include "memtex/materialx/export.h"
#include "memtex/materialx/image_loader.h"

#include <MaterialXFormat/XmlIo.h>

#include <MaterialXCore/Util.h>

#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <typeinfo>

namespace nb = nanobind;
namespace mx = MaterialX;
using namespace memtex;

// pybind11's PYBIND11_PLATFORM_ABI_ID (pybind11/conduit/pybind11_platform_abi_id.h).
// nanobind computes its compiler / ABI / build-type parts by the same rules.
#define MEMTEX_PYBIND11_PLATFORM_ABI_ID NB_COMPILER_TYPE NB_BUILD_ABI NB_BUILD_TYPE

namespace {

// The C++ pointer of a pybind11-bound object as T, or null with the reason.
template <class T> T *ConduitPointer(nb::handle object, std::string &why)
{
    if (!nb::hasattr(object, "_pybind11_conduit_v1_")) {
        why = "the object has no _pybind11_conduit_v1_ method (not a pybind11 object, or bound by a pybind11 "
              "older than 2.11.2, 2.12.1 or 2.13.6)";
        return nullptr;
    }
    nb::capsule typeInfo(static_cast<const void *>(&typeid(T)), typeid(std::type_info).name());
    nb::object result = object.attr("_pybind11_conduit_v1_")(nb::bytes(MEMTEX_PYBIND11_PLATFORM_ABI_ID),
                                                            typeInfo, nb::bytes("raw_pointer_ephemeral"));
    if (result.is_none()) {
        why = std::string("pybind11 declined to share the C++ object: its platform ABI differs from \"") +
              MEMTEX_PYBIND11_PLATFORM_ABI_ID + "\", or it is not a " + typeid(T).name() +
              " (a different MaterialX version than " + mx::getVersionString() + ")";
        return nullptr;
    }
    void *pointer = PyCapsule_GetPointer(result.ptr(), typeid(T).name());
    if (!pointer) {
        PyErr_Clear();
        why = "unexpected conduit result";
        return nullptr;
    }
    return static_cast<T *>(pointer);
}

// Python handle of a loader registered with a handler: configures how it
// saves. The handler owns the loader as well.
struct PyLoader {
    std::shared_ptr<materialx::ImageLoader> loader;
};

} // namespace

namespace {

// Exports the document given as MaterialX XML (MaterialX's Python objects and
// nanobind share no types).
nb::dict ExportDocumentXml(std::string const &xml, std::string const &documentPath, std::string const &textureDir,
                           bool writeDocument, std::string const &format, bool mips,
                           std::optional<std::string> mipFilter, std::string const &overwrite, bool skipMissing)
{
    materialx::DocumentExportOptions options;
    options.documentPath = documentPath;
    options.textureDir = textureDir;
    options.writeDocument = writeDocument;
    options.format = memtex_py::ParseExportFormat(format);
    options.mips = mips;
    options.mipOptions.filter = mipFilter.value_or("");
    options.overwrite = memtex_py::ParseExportOverwrite(overwrite);
    options.skipMissing = skipMissing;
    mx::DocumentPtr document = mx::createDocument();
    try {
        mx::readFromXmlString(document, xml);
    } catch (std::exception const &e) {
        throw std::invalid_argument(std::string("cannot read the document: ") + e.what());
    }
    materialx::DocumentExportResult result;
    {
        nb::gil_scoped_release release;
        result = materialx::ExportDocument(document, options);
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
    out["document_path"] = result.documentPath;
    out["textures"] = textures;
    out["missing"] = nb::cast(result.missing);
    out["rewritten"] = result.rewritten;
    std::string xmlOut;
    if (result.ok) {
        mx::XmlWriteOptions write;
        write.writeXIncludeEnable = false;
        xmlOut = mx::writeToXmlString(result.document, &write);
    }
    out["xml"] = xmlOut;
    return out;
}

// Flattens the document given as MaterialX XML: the flattened XML.
nb::tuple FlattenXml(std::string const &xml)
{
    mx::DocumentPtr document = mx::createDocument();
    try {
        mx::readFromXmlString(document, xml);
    } catch (std::exception const &e) {
        throw std::invalid_argument(std::string("cannot read the document: ") + e.what());
    }
    const int changed = materialx::FlattenFilenames(document);
    mx::XmlWriteOptions write;
    write.writeXIncludeEnable = false;
    return nb::make_tuple(changed, mx::writeToXmlString(document, &write));
}

} // namespace

NB_MODULE(_materialx, m)
{
    m.doc() = "Registration of the memtex MaterialXRender image loader with MaterialX's Python image handlers";

    m.attr("MATERIALX_VERSION") = mx::getVersionString();
    m.attr("PYBIND11_PLATFORM_ABI_ID") = MEMTEX_PYBIND11_PLATFORM_ABI_ID;

    nb::class_<PyLoader>(m, "Loader", "The memtex image loader registered with a MaterialX ImageHandler.")
        .def(
            "set_save_options",
            [](PyLoader &self, bool share, std::string colorSpace, std::string alpha) {
                materialx::ImageLoader::SaveOptions options;
                options.share = share;
                options.colorSpace = std::move(colorSpace);
                if (alpha == "none") options.alpha = AlphaMode::None;
                else if (alpha == "straight") options.alpha = AlphaMode::Straight;
                else if (alpha == "premultiplied") options.alpha = AlphaMode::Premultiplied;
                else throw nb::value_error("alpha: use none, straight or premultiplied");
                self.loader->setSaveOptions(std::move(options));
            },
            nb::kw_only(), nb::arg("share") = false, nb::arg("color_space") = "", nb::arg("alpha") = "none",
            "How images saved to memtex: paths are published: share=True holds the saved image instead of "
            "copying it (only for writers that never change it afterwards).")
        .def_prop_ro("extensions",
                     [](PyLoader const &self) {
                         auto const &e = self.loader->supportedExtensions();
                         return std::vector<std::string>(e.begin(), e.end());
                     })
        .def_prop_ro("last_saved_version", [](PyLoader const &self) { return self.loader->lastSavedVersion(); });

    m.def(
        "register_loader",
        [](nb::handle handler, std::optional<std::vector<std::string>> extensions) {
            std::string why;
            mx::ImageHandler *native = ConduitPointer<mx::ImageHandler>(handler, why);
            if (!native) {
                if (!nb::hasattr(handler, "_pybind11_conduit_v1_"))
                    throw nb::type_error(("cannot register the memtex loader: " + why).c_str());
                throw std::runtime_error("cannot register the memtex loader: " + why);
            }
            mx::StringSet set;
            if (extensions) set.insert(extensions->begin(), extensions->end());
            auto loader = materialx::ImageLoader::create(nullptr, std::move(set));
            native->addLoader(loader);
            return PyLoader{std::move(loader)};
        },
        nb::arg("handler"), nb::arg("extensions") = nb::none(),
        "Adds the memtex image loader to a MaterialX ImageHandler (or a subclass such as GLTextureHandler) "
        "created by MaterialX's Python bindings. Raises RuntimeError when the bindings cannot share the C++ "
        "handler (another MaterialX version or an incompatible build); TypeError when the object has no pybind11 "
        "conduit (not a MaterialX handler).");

    m.def("flatten_filenames", &FlattenXml, nb::arg("xml"));

    m.def("export_document", &ExportDocumentXml, nb::arg("xml"), nb::arg("document_path"), nb::arg("texture_dir"),
          nb::arg("write_document"), nb::arg("format"), nb::arg("mips"), nb::arg("mip_filter").none(),
          nb::arg("overwrite"), nb::arg("skip_missing"));
}
