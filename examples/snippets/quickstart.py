# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
# Publishes a numpy array and resolves it the way a USD consumer does.
# Shown in README.md.
# [doc]
from pxr import Ar                      # import pxr before other bindings
import numpy as np
import memtex

pixels = np.zeros((256, 256, 4), np.uint8)
pixels[..., 0] = 255                    # red
pixels[..., 3] = 255                    # opaque
version = memtex.publish("hello.png", pixels, color_space="srgb_texture")
uri = memtex.make_uri("hello.png", version)
print(uri)                                              # memtex:/hello.png?v=1
print(memtex.find("hello.png").level(0).shape)          # (256, 256, 4)

resolver = Ar.GetResolver()
asset = resolver.OpenAsset(resolver.Resolve(uri))
print(asset.GetSize())                                  # 262144 bytes of pixels
# [/doc]

assert uri == "memtex:/hello.png?v=%d" % version
assert memtex.find("hello.png").level(0).shape == (256, 256, 4)
assert asset.GetSize() == 256 * 256 * 4
