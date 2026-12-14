# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""Per-frame updates: a new array each frame, published as a new version.

    python streaming_updates.py [frames]

Each frame publishes a new numpy array under one name and authors the new
version's URI on a UsdUVTexture, as a host would for a live image source or a
simulation output. The script checks that every frame's URI resolves to that
frame's pixels and that a version no one holds any more is released. It does
not render and measures nothing.
"""

import gc
import sys

from pxr import Ar, Sdf, Usd, UsdShade   # import pxr before other bindings
import numpy as np
import memtex


def main(frames):
    stage = Usd.Stage.CreateInMemory()
    shader = UsdShade.Shader.Define(stage, "/World/Material/Albedo")
    shader.CreateIdAttr("UsdUVTexture")
    file_input = shader.CreateInput("file", Sdf.ValueTypeNames.Asset)

    resolver = Ar.GetResolver()
    versions = []
    for frame in range(frames):
        pixels = np.full((128, 128, 4), frame * 20 % 256, np.uint8)   # this frame's image
        version = memtex.publish("live.png", pixels, color_space="srgb_texture")
        versions.append(version)
        file_input.Set(Sdf.AssetPath(memtex.make_uri("live.png", version)))   # Storm reloads: new URI

        authored = file_input.Get().path
        asset = resolver.OpenAsset(resolver.Resolve(authored))
        assert asset.GetSize() == pixels.nbytes
        assert memtex.find("live.png").level(0)[0, 0, 0] == frame * 20 % 256
        print("frame %d: %s" % (frame, authored))

    # Only the current version is held by the registry; older ones are gone
    # once no reader (Storm, a Python Texture object) holds them.
    del asset, pixels
    gc.collect()
    assert memtex.find("live.png", versions[0]) is None
    assert memtex.find("live.png", versions[-1]) is not None


if __name__ == "__main__":
    main(int(sys.argv[1]) if len(sys.argv) > 1 else 5)
