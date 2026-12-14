#!/usr/bin/env python3
"""Replay Degas color files and compare every hardware pixel with the CLI."""
from pathlib import Path
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from detail_fixture import fixture
from details import metrics, native


def replay(data, mode):
    medium = mode.endswith("-med")
    depth = 2 if medium else 4
    if len(data) != 32034 or int.from_bytes(data[:2], "big") != int(medium):
        raise ValueError("Wrong Degas size or resolution")
    words = np.frombuffer(data, dtype=">u2", count=16, offset=2)
    ste = mode.startswith("ste-")
    if np.any(words & (0xf000 if ste else 0xf888)):
        raise ValueError("Out-of-range palette register")
    channels = (words[:, None] >> [8, 4, 0]) & 15
    if ste:
        # Ascending intensity alternates low and high halves of each nibble.
        levels = np.array([0, 2, 4, 6, 8, 10, 12, 14, 1, 3, 5, 7, 9, 11, 13, 15])
        palette = levels[channels] * 17
    else:
        palette = np.array([0, 36, 73, 109, 146, 182, 219, 255])[channels]
    # Each group of 16 pixels has one big-endian word per plane, low plane first.
    planes = np.frombuffer(data, dtype=np.uint8, offset=34).reshape(200, -1, depth, 2)
    bits = np.unpackbits(planes, axis=-1)
    indices = (bits * (1 << np.arange(depth))[:, None]).sum(axis=2)
    return palette[indices.reshape(200, -1)].astype(np.uint8)


def check(cli, mode):
    width = 320 if mode.endswith("-low") else 640
    source = np.pad(fixture(), ((0, 56), (0, width - 224), (0, 0)), mode="reflect")
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "source.png"
        preview = Path(tmp) / "preview.png"
        output = path.with_suffix(".pi1" if width == 320 else ".pi2")
        Image.fromarray(source).save(path)
        flags = ["--mode", mode, "--no-scale"]
        score = encode(cli, path, output, flags)
        decoded = replay(output.read_bytes(), mode)
        encode(cli, path, preview, flags)
        with Image.open(preview) as image:
            expected = native(np.array(image.convert("RGB")), 200, width)
    errors = metrics(source, decoded)
    print(mode, score, errors)
    np.testing.assert_array_equal(decoded, expected)
    # Before the guarded search the intended palettes scored 40.42,
    # 60.24 and 14.58 respectively. STF Medium tied on this fixture.
    limits = {"stf-low": (42, 14.5, 14), "ste-low": (60.6, 8.9, 4.3),
              "ste-med": (15, 31.5, 4.3)}
    if mode in limits:
        floor, edge, dark = limits[mode]
        if score["s2"] < floor or errors["edge_mae"] > edge or errors["dark_mae"] > dark:
            raise AssertionError(f"{mode} lost score or detail")


if __name__ == "__main__":
    check(Path(sys.argv[1]).resolve(), sys.argv[2])
