// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Exporting a MaterialX document (memtex/materialx/export.h): files with the
// published pixels, file names relative to the output document in nodegraphs,
// nodedefs, under fileprefix attributes, in the backslash form and as UDIM
// sets; the rewritten document loads and resolves without memtex; the input
// document is not modified; missing textures and the overwrite policy.

#include "export_check.h"

#include "memtex/materialx/export.h"

#include <MaterialXCore/Document.h>
#include <MaterialXFormat/XmlIo.h>

#include <filesystem>
#include <set>

using namespace memtex;
namespace mx = MaterialX;
namespace fs = std::filesystem;

namespace {

// Tiles are published as 8 bit rgb, the others as listed.
struct Scene {
    test::Pub albedo, rough, env, baked, prefixed, t1001, t1002, t1011, nested;
};

Scene PublishAll(Registry &registry)
{
    Scene s;
    s.albedo = test::PublishPattern(registry, "mxe/albedo.png", 16, 16, 3, PixelType::UInt8, 1, "srgb_texture");
    s.rough = test::PublishPattern(registry, "mxe/rough.png", 8, 8, 1, PixelType::UInt16, 2, "raw");
    s.env = test::PublishPattern(registry, "mxe/env.exr", 16, 8, 3, PixelType::Float, 3);
    s.baked = test::PublishPattern(registry, "mxe/baked/nrm.png", 8, 8, 3, PixelType::UInt8, 4);
    s.prefixed = test::PublishPattern(registry, "mxe/pre/x.png", 8, 8, 3, PixelType::UInt8, 5);
    s.t1001 = test::PublishPattern(registry, "mxe/tile.1001.png", 8, 8, 3, PixelType::UInt8, 6);
    s.t1002 = test::PublishPattern(registry, "mxe/tile.1002.png", 8, 8, 3, PixelType::UInt8, 7);
    s.t1011 = test::PublishPattern(registry, "mxe/tile.1011.png", 8, 8, 3, PixelType::UInt8, 8);
    s.nested = test::PublishPattern(registry, "mxe/nested.png", 8, 8, 3, PixelType::UInt8, 9);
    return s;
}

// The image nodes of every kind the exporter has to find. The Windows form of
// the baked name is written with backslashes.
const char *kDocument = R"(<?xml version="1.0"?>
<materialx version="1.39">
  <nodedef name="ND_mxe_env" node="mxe_env">
    <input name="map" type="filename" value="memtex:/mxe/env.exr" uniform="true" />
    <output name="out" type="color3" />
  </nodedef>
  <image name="albedo" type="color3">
    <input name="file" type="filename" value="memtex:/mxe/albedo.png" />
  </image>
  <image name="disk" type="color3">
    <input name="file" type="filename" value="textures/on_disk.png" />
  </image>
  <image name="baked" type="color3">
    <input name="file" type="filename" value="memtex:\mxe\baked\nrm.png" />
  </image>
  <image name="tiles" type="color3">
    <input name="file" type="filename" value="memtex:/mxe/tile.&lt;UDIM&gt;.png" />
  </image>
  <nodegraph name="graph">
    <image name="rough" type="float">
      <input name="file" type="filename" value="memtex:/mxe/rough.png" />
    </image>
    <image name="again" type="color3">
      <input name="file" type="filename" value="memtex:/mxe/albedo.png" />
    </image>
  </nodegraph>
  <nodegraph name="prefixed" fileprefix="memtex:/mxe/pre/">
    <image name="image" type="color3">
      <input name="file" type="filename" value="x.png" />
    </image>
    <image name="windows" type="color3" fileprefix="memtex:\mxe\">
      <input name="file" type="filename" value="nested.png" />
    </image>
  </nodegraph>
</materialx>)";

mx::DocumentPtr Load()
{
    mx::DocumentPtr doc = mx::createDocument();
    mx::readFromXmlString(doc, kDocument);
    return doc;
}

std::string Xml(mx::DocumentPtr const &doc)
{
    mx::XmlWriteOptions write;
    write.writeXIncludeEnable = false;
    return mx::writeToXmlString(doc, &write);
}

// Every filename value of a document read back from `file`: resolved names,
// none of them memtex; the existing files they name.
std::set<std::string> ResolvedFiles(fs::path const &file, bool &anyMemtex)
{
    std::set<std::string> found;
    mx::DocumentPtr doc = mx::createDocument();
    mx::readFromXmlFile(doc, mx::FilePath(file.string()));
    anyMemtex = false;
    for (mx::ElementPtr const &element : doc->traverseTree()) {
        mx::ValueElementPtr value = element->asA<mx::ValueElement>();
        if (!value || value->getType() != "filename") continue;
        std::string resolved = value->getResolvedValueString();
        if (resolved.rfind("memtex:", 0) == 0) anyMemtex = true;
        found.insert(resolved);
    }
    return found;
}

mx::InputPtr FindInput(mx::DocumentPtr const &doc, std::string const &path)
{
    mx::ElementPtr e = doc->getDescendant(path);
    return e ? e->asA<mx::Input>() : nullptr;
}

void ExportsDocument(fs::path const &dir)
{
    Registry registry;
    Scene s = PublishAll(registry);
    mx::DocumentPtr input = Load();
    const std::string before = Xml(input);

    materialx::DocumentExportOptions options;
    options.documentPath = (dir / "out" / "look" / "material.mtlx").string();
    options.textureDir = "../maps";
    options.registry = &registry;
    materialx::DocumentExportResult r = materialx::ExportDocument(input, options);
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    if (!r.ok) return;
    CHECK_MSG(Xml(input) == before, "the input document was modified");
    CHECK(fs::exists(r.documentPath));
    CHECK_MSG(r.rewritten == 8, "%d rewritten", r.rewritten); // all but the file on disk
    CHECK_MSG(r.textures.size() == 9, "%zu textures", r.textures.size()); // albedo is shared; three tiles
    CHECK(r.missing.empty());

    const fs::path docDir = dir / "out" / "look";
    for (ExportedTexture const &t : r.textures) {
        CHECK(fs::exists(t.file));
        CHECK_MSG(t.uri.find('\\') == std::string::npos, "%s", t.uri.c_str());
        if (t.uri == "memtex:/mxe/albedo.png") CHECK(test::SameAsFile(t.file, s.albedo));
        if (t.uri == "memtex:/mxe/rough.png") CHECK(test::SameAsFile(t.file, s.rough));
        if (t.uri == "memtex:/mxe/env.exr") CHECK(test::SameAsFile(t.file, s.env));
        if (t.uri == "memtex:/mxe/baked/nrm.png") CHECK(test::SameAsFile(t.file, s.baked));
        if (t.uri == "memtex:/mxe/pre/x.png") CHECK(test::SameAsFile(t.file, s.prefixed));
        if (t.uri == "memtex:/mxe/nested.png") CHECK(test::SameAsFile(t.file, s.nested));
        if (t.uri == "memtex:/mxe/tile.1001.png") CHECK(test::SameAsFile(t.file, s.t1001));
        if (t.uri == "memtex:/mxe/tile.1002.png") CHECK(test::SameAsFile(t.file, s.t1002));
        if (t.uri == "memtex:/mxe/tile.1011.png") CHECK(test::SameAsFile(t.file, s.t1011));
    }

    // The written document: no memtex name or prefix left, every name resolves
    // to an existing file next to it (UDIM: every tile).
    bool anyMemtex = true;
    std::set<std::string> resolved = ResolvedFiles(r.documentPath, anyMemtex);
    CHECK_MSG(!anyMemtex, "a memtex name is left");
    mx::DocumentPtr out = mx::createDocument();
    mx::readFromXmlFile(out, mx::FilePath(r.documentPath));
    CHECK(Xml(out).find("memtex:") == std::string::npos);
    int files = 0, tiles = 0;
    for (std::string const &name : resolved) {
        if (name.find("<UDIM>") != std::string::npos) {
            for (const char *id : {"1001", "1002", "1011"}) {
                std::string tile = name;
                tile.replace(tile.find("<UDIM>"), 6, id);
                CHECK_MSG(fs::exists(docDir / tile), "%s", tile.c_str());
                ++tiles;
            }
        } else if (name == "textures/on_disk.png") {
            ++files; // left as authored
        } else {
            CHECK_MSG(fs::exists(docDir / name), "%s", name.c_str());
            CHECK_MSG(name.rfind("../maps/", 0) == 0, "%s", name.c_str());
            ++files;
        }
    }
    CHECK_MSG(tiles == 3, "%d tiles", tiles);
    CHECK_MSG(files == 7, "%d files", files); // albedo, rough, env, baked, x, nested and the one on disk
    // The prefixed nodes resolve to their own file, not to a prefix + name.
    mx::InputPtr prefixed = FindInput(out, "prefixed/image/file");
    CHECK(prefixed && prefixed->getResolvedValueString() == "../maps/mxe/pre/x.png");
    CHECK(!out->getDescendant("prefixed")->hasFilePrefix());
    mx::InputPtr windows = FindInput(out, "prefixed/windows/file");
    CHECK(windows && windows->getResolvedValueString() == "../maps/mxe/nested.png");
    mx::InputPtr def = FindInput(out, "ND_mxe_env/map");
    CHECK(def && def->getResolvedValueString() == "../maps/mxe/env.exr");
    mx::InputPtr tilesInput = FindInput(out, "tiles/file");
    CHECK(tilesInput && tilesInput->getResolvedValueString() == "../maps/mxe/tile.<UDIM>.png");
    // The Python-visible copy is the document that was written.
    CHECK(r.document && Xml(r.document) == Xml(out));

    // Texture formats.
    for (ExportFormat format : {ExportFormat::Exr, ExportFormat::Tiff, ExportFormat::Png}) {
        materialx::DocumentExportOptions o = options;
        o.documentPath = (dir / "fmt" / "m.mtlx").string();
        o.textureDir = "t";
        o.format = format;
        o.writeDocument = false;
        materialx::DocumentExportResult f = materialx::ExportDocument(input, o);
        CHECK_MSG(f.ok, "%s", f.error.c_str());
        CHECK(f.ok && !fs::exists(f.documentPath) && f.document);
        if (!f.ok) continue;
        const char *ext = format == ExportFormat::Exr ? ".exr" : format == ExportFormat::Tiff ? ".tif" : ".png";
        mx::InputPtr albedo = FindInput(f.document, "albedo/file");
        CHECK(albedo && albedo->getValueString() == std::string("./t/mxe/albedo") + ext);
        if (format != ExportFormat::Png) { // lossless for 8 bit and half/float
            for (ExportedTexture const &t : f.textures)
                if (t.uri == "memtex:/mxe/albedo.png") CHECK(test::SameAsFile(t.file, s.albedo));
        }
    }
}

void MissingAndOverwrite(fs::path const &dir)
{
    Registry registry;
    Scene s = PublishAll(registry);
    mx::DocumentPtr doc = Load();
    mx::NodePtr gone = doc->addNode("image", "gone", "color3");
    gone->addInput("file", "filename")->setValueString("memtex:\\mxe\\never.png");
    mx::NodePtr empty = doc->addNode("image", "emptyudim", "color3");
    empty->addInput("file", "filename")->setValueString("memtex:/mxe/none.<UDIM>.png");
    const std::string before = Xml(doc);

    materialx::DocumentExportOptions options;
    options.documentPath = (dir / "miss" / "m.mtlx").string();
    options.registry = &registry;
    materialx::DocumentExportResult r = materialx::ExportDocument(doc, options);
    CHECK(!r.ok);
    CHECK(r.error.find("memtex:/mxe/never.png") != std::string::npos);
    CHECK(r.error.find("none.<UDIM>.png") != std::string::npos);
    CHECK(r.missing.size() == 2);
    CHECK(!fs::exists(dir / "miss")); // nothing written
    CHECK(Xml(doc) == before);

    options.skipMissing = true;
    r = materialx::ExportDocument(doc, options);
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    CHECK(r.missing.size() == 2);
    mx::DocumentPtr out = mx::createDocument();
    mx::readFromXmlFile(out, mx::FilePath(r.documentPath));
    mx::InputPtr kept = FindInput(out, "gone/file");
    CHECK(kept && kept->getValueString() == "memtex:/mxe/never.png"); // as authored, in the "/" form
    mx::InputPtr albedo = FindInput(out, "albedo/file");
    CHECK(albedo && albedo->getValueString() == "./textures/mxe/albedo.png");

    // Overwrite: Fail names the document and the textures; Keep reuses files.
    options.overwrite = ExportOverwrite::Fail;
    r = materialx::ExportDocument(doc, options);
    CHECK(!r.ok && r.error.find("already exist") != std::string::npos && r.error.find("m.mtlx") != std::string::npos);
    options.overwrite = ExportOverwrite::Keep;
    r = materialx::ExportDocument(doc, options);
    CHECK_MSG(r.ok, "%s", r.error.c_str());
    int kept_count = 0;
    for (ExportedTexture const &t : r.textures) kept_count += t.kept ? 1 : 0;
    CHECK_MSG(kept_count == int(r.textures.size()) && kept_count > 0, "%d kept", kept_count);
}

} // namespace

void Flattening()
{
    mx::DocumentPtr doc = mx::createDocument();
    mx::readFromXmlString(doc, R"(<?xml version="1.0"?>
<materialx version="1.39">
  <nodegraph name="g" fileprefix="textures/">
    <image name="mem" type="color3">
      <input name="file" type="filename" value="memtex:/a.png" />
    </image>
    <image name="rel" type="color3">
      <input name="file" type="filename" value="b.png" />
    </image>
    <image name="abs" type="color3">
      <input name="file" type="filename" value="/data/c.png" />
    </image>
    <image name="drive" type="color3">
      <input name="file" type="filename" value="C:/data/c.png" />
    </image>
    <image name="uri" type="color3">
      <input name="file" type="filename" value="https://host/d.png" />
    </image>
    <image name="own" type="color3" fileprefix="memtex:/dir/">
      <input name="file" type="filename" value="e.png" />
    </image>
    <image name="none" type="color3" fileprefix="">
      <input name="file" type="filename" value="f.png" />
    </image>
  </nodegraph>
</materialx>)");
    auto value = [&](char const *node) {
        return doc->getNodeGraph("g")->getNode(node)->getInput("file")->getValueString();
    };
    const int changed = materialx::FlattenFilenames(doc);
    CHECK(changed == 2);
    CHECK(value("mem") == "memtex:/a.png"); // the edge case: prefix "textures/" in front of a memtex name
    CHECK(value("rel") == "textures/b.png");
    CHECK(value("abs") == "/data/c.png");
    CHECK(value("drive") == "C:/data/c.png");
    CHECK(value("uri") == "https://host/d.png");
    CHECK(value("own") == "memtex:/dir/e.png");
    CHECK(value("none") == "f.png");
    for (mx::ElementPtr const &e : doc->traverseTree()) CHECK(!e->hasFilePrefix());
    CHECK(materialx::FlattenFilenames(doc) == 0);
}

void PrefixInFrontOfMemtexName(fs::path const &dir)
{
    Registry registry;
    test::PublishPattern(registry, "mxe/pf.png", 8, 8, 3, PixelType::UInt8, 11);
    mx::DocumentPtr doc = mx::createDocument();
    mx::readFromXmlString(doc, R"(<?xml version="1.0"?>
<materialx version="1.39" fileprefix="textures/">
  <image name="pf" type="color3">
    <input name="file" type="filename" value="memtex:/mxe/pf.png" />
  </image>
</materialx>)");
    materialx::DocumentExportOptions options;
    options.documentPath = (dir / "prefix" / "m.mtlx").string();
    options.registry = &registry;
    materialx::DocumentExportResult result = materialx::ExportDocument(doc, options);
    CHECK(result.ok);
    CHECK(result.textures.size() == 1);
    CHECK(result.rewritten == 1);
    if (!result.document) return;
    CHECK(!result.document->hasFilePrefix());
    CHECK(result.document->getNode("pf")->getInput("file")->getResolvedValueString().rfind("memtex:", 0) != 0);
}

int main(int argc, char **argv)
{
    const fs::path dir = argc > 1 ? argv[1] : "export_mtlx";
    std::error_code ec;
    fs::remove_all(dir, ec);
    ExportsDocument(dir);
    MissingAndOverwrite(dir);
    Flattening();
    PrefixInFrontOfMemtexName(dir);
    return test::finish("test_materialx_export");
}
