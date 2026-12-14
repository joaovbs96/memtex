// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// The texture file options of the Python exporters, by their string names.
#pragma once

#include "memtex/export.h"

#include <stdexcept>
#include <string>

namespace memtex_py {

inline memtex::ExportFormat ParseExportFormat(std::string const &name)
{
    using memtex::ExportFormat;
    if (name == "auto") return ExportFormat::Auto;
    if (name == "png") return ExportFormat::Png;
    if (name == "exr") return ExportFormat::Exr;
    if (name == "tiff" || name == "tif") return ExportFormat::Tiff;
    if (name == "tx") return ExportFormat::Tx;
    throw std::invalid_argument("format must be 'auto', 'png', 'exr', 'tiff' or 'tx'");
}

inline memtex::ExportOverwrite ParseExportOverwrite(std::string const &name)
{
    using memtex::ExportOverwrite;
    if (name == "replace") return ExportOverwrite::Replace;
    if (name == "keep") return ExportOverwrite::Keep;
    if (name == "fail") return ExportOverwrite::Fail;
    throw std::invalid_argument("overwrite must be 'replace', 'keep' or 'fail'");
}

} // namespace memtex_py
