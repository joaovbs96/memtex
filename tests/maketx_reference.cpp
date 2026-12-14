// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Writes make_texture's output for every case in cases.h, as TIFF .tx files.
// Runs as its own process (a CTest fixture) with OpenImageIO limited to one
// thread and exits without static destruction: make_texture has been seen to
// hang inside IlmThread when the process tears down its thread pools. TIFF
// output keeps OpenEXR (and IlmThread) out of the reference entirely.

#include "cases.h"
#include "common.h"

#include <OpenImageIO/imagebufalgo.h>

#include <cstdlib>
#include <filesystem>
#include <sstream>

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: memtex_maketx_reference <output dir>\n");
        return 2;
    }
    const std::filesystem::path outDir = argv[1];
    std::filesystem::create_directories(outDir);
    OIIO::attribute("threads", 1);
    // No OpenEXR thread pool at all for the half-level (OpenEXR) references.
    OIIO::attribute("exr_threads", -1);
    int failed = 0;
    for (test::MipCase const &c : test::kMipCases) {
        auto pixels = test::MakePattern(c.width, c.height, c.channels, c.type, test::CaseSeed(c));
        OIIO::ImageSpec spec(c.width, c.height, c.channels, memtex::ToTypeDesc(c.type));
        OIIO::ImageBuf src(spec, OIIO::span<std::byte>(pixels.data(), pixels.size()));
        OIIO::ImageSpec config;
        config.attribute("maketx:filtername", c.filter);
        config.attribute("maketx:fileformatname", test::UsesExr(c) ? "openexr" : "tiff");
        if (*c.convertFrom) {
            config.attribute("maketx:incolorspace", c.convertFrom);
            config.attribute("maketx:outcolorspace", c.convertTo);
        }
        if (c.levelType) config.set_format(memtex::ToTypeDesc(*c.levelType));
        const std::string out = (outDir / test::ReferenceName(c)).string();
        std::stringstream log;
        if (!OIIO::ImageBufAlgo::make_texture(OIIO::ImageBufAlgo::MakeTxTexture, src, out, config, &log)) {
            std::fprintf(stderr, "%s: make_texture failed: %s %s\n", c.id, OIIO::geterror().c_str(),
                         log.str().c_str());
            ++failed;
            continue;
        }
        std::printf("wrote %s\n", out.c_str());
    }
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(failed ? 1 : 0);
}
