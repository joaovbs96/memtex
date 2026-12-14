// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// A MaterialXRender ImageLoader for "memtex:" file names, for renderers that load
// MaterialX images through MaterialX's own ImageHandler instead of USD.
//
//   auto handler = MaterialX::ImageHandler::create(memtex::materialx::ImageLoader::create());
//   handler->addLoader(MaterialX::StbImageLoader::create()); // files
//
// ImageHandler picks loaders by the file name's extension, so the published
// names must end in one of the loader's extensions (by default "memtex" and
// the common image extensions). A version query ("?v=3") hides the extension
// from ImageHandler, so through a handler a name gives its current version;
// loadImage() itself also reads pinned URIs. ImageHandler caches
// images by file name: call clearImageCache() (or release the image) to see a
// newer version.
//
// Level 0 is shared with the published version when its rows are tight (the
// image holds a reference to the version and must not be written to); other
// strides are copied once into the image.
//
// Saving: saveImage() publishes images written to "memtex:/<name>" (no
// version query) as a new version of <name> instead of writing a file, so
// images MaterialX writes (TextureBaker's baked textures, captures) can be
// read back by USD, Storm and MaterialX in the same process. The image is
// copied once by default (writers such as TextureBaker reuse one capture
// image for every output); SaveOptions::share holds the image instead when
// the writer never touches it again. A vertical flip is done in that copy.

#include "memtex/texture.h"

#include <MaterialXRender/ImageHandler.h>

#include <mutex>

#if defined(_WIN32)
#if defined(MEMTEXMATERIALX_EXPORTS)
#define MEMTEXMATERIALX_API __declspec(dllexport)
#else
#define MEMTEXMATERIALX_API __declspec(dllimport)
#endif
#else
#define MEMTEXMATERIALX_API __attribute__((visibility("default")))
#endif

namespace memtex::materialx {

class MEMTEXMATERIALX_API ImageLoader : public MaterialX::ImageLoader {
public:
    // How saveImage() publishes.
    struct SaveOptions {
        // Hold the saved image (no copy) instead of copying its pixels. Only
        // for writers that never change the image after saving it; a
        // vertical flip always copies.
        bool share = false;
        std::string colorSpace; // TextureDesc::colorSpace of saved images
        AlphaMode alpha = AlphaMode::None;
        MipOptions mips;        // inherit the registry defaults by default
    };

    // Reads `registry` (the process-wide registry when null). An empty
    // extension set selects the defaults.
    static std::shared_ptr<ImageLoader> create(Registry *registry = nullptr, MaterialX::StringSet extensions = {});

    explicit ImageLoader(Registry *registry, MaterialX::StringSet extensions);

    // Null for names that are not "memtex:" URIs or not published, so the
    // handler's next loader for the extension gets the file.
    MaterialX::ImagePtr loadImage(const MaterialX::FilePath &filePath) override;

    // Publishes `image` under the name of a "memtex:/<name>" path. False for
    // other paths (the handler's next loader for the extension writes the
    // file), version-pinned URIs, pixel types memtex has no equivalent for
    // (INT8, INT16) and invalid names. Thread-safe.
    bool saveImage(const MaterialX::FilePath &filePath, MaterialX::ConstImagePtr image,
                   bool verticalFlip = false) override;

    void setSaveOptions(SaveOptions options);
    SaveOptions saveOptions() const;
    // Version published by the last successful saveImage() (0: none).
    uint64_t lastSavedVersion() const;

private:
    Registry *m_registry;
    mutable std::mutex m_mutex;
    SaveOptions m_save;
    uint64_t m_lastSaved = 0;
};

} // namespace memtex::materialx
