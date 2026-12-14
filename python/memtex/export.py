# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""Types shared by the exporters :mod:`memtex.usd` and :mod:`memtex.materialx`."""

from dataclasses import dataclass

__all__ = ["ExportError", "ExportedTexture"]


class ExportError(RuntimeError):
    """The export failed before writing the output. ``missing`` lists the
    ``memtex:`` paths that are not published (when that was the cause)."""

    def __init__(self, message, missing=()):
        super().__init__(message)
        self.missing = list(missing)


@dataclass
class ExportedTexture:
    uri: str  # the memtex: path as authored
    name: str
    version: int
    file: str  # absolute path written (or kept)
    authored: str  # the path written to the output, relative to it
    kept: bool  # an existing file was reused (overwrite="keep")
