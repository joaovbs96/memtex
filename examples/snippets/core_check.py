# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
# Checks a core-only build: no OpenUSD needed. Shown in docs/building-testing.md.
# [doc]
import numpy as np
import memtex

version = memtex.publish("hello.png", np.full((64, 64, 4), 255, np.uint8))
texture = memtex.find("hello.png")
print(texture.uri, texture.width, texture.height)     # memtex:/hello.png?v=1 64 64
# [/doc]

assert texture.uri == "memtex:/hello.png?v=%d" % version
assert (texture.width, texture.height) == (64, 64)
