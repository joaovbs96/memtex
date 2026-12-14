# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""Publishing arrays with memtex: dtypes, channels, mips, versions, lifetime.

    python publish_arrays.py
"""

import gc
import weakref

import numpy as np

import memtex


class Image(np.ndarray):
    """ndarray subclass, only so this example can watch it with a weakref."""


def main():
    # Any (height, width) or (height, width, channels) array of uint8,
    # uint16, float16 or float32 with 1-4 channels. Anything with the buffer
    # protocol or DLPack works too (memoryview, torch CPU tensors, ...).
    hdr = np.random.default_rng(0).random((512, 512, 3), dtype=np.float32).view(Image)
    watch = weakref.ref(hdr)
    v1 = memtex.publish("examples/sky.exr", hdr, color_space="lin_rec709", mip_mode="fill_missing")
    t = memtex.find("examples/sky.exr")
    print(t, "zero-copy:", t.address() == hdr.ctypes.data)

    # Mip levels are built on first use (box filter = OpenImageIO
    # make_texture's default chain), once per version.
    print("levels:", [t.level(i).shape for i in range(t.level_count)])

    # Host mips: levels 1..n, each half the previous size.
    base = np.zeros((64, 64, 4), np.uint8)
    mips = [np.full((64 >> i, 64 >> i, 4), 40 * i, np.uint8) for i in range(1, 7)]
    memtex.publish("examples/tiles.png", base, mips=mips, mip_mode="off")
    print("host mips:", memtex.find("examples/tiles.png").level_count)

    # Versions: each publish makes a new immutable version and URI. Readers
    # holding an old version keep it.
    v2 = memtex.update("examples/sky.exr", np.ones((16, 16), np.float16))
    print("current:", memtex.find("examples/sky.exr").uri, "old still held:", memtex.find("examples/sky.exr", v1))

    # The array lives while any version references it.
    del hdr
    gc.collect()
    print("array alive while version", v1, "is held:", watch() is not None)
    del t
    gc.collect()
    print("array alive after the last reader:", watch() is not None)

    # In-place changes are visible to readers right away (same memory); a
    # bump publishes the same memory as a new version so path-keyed caches
    # reload. Prefer publishing a new array when readers may be active.
    live = np.zeros((8, 8, 4), np.uint8)
    memtex.publish("examples/live.png", live)
    live[...] = 255
    print("bumped to", memtex.make_uri("examples/live.png", memtex.bump("examples/live.png")))

    print("names:", memtex.names())
    print("copies made by memtex:", memtex.stats()["copies"], "(v2 =", v2, ")")


if __name__ == "__main__":
    main()
