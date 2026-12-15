"""Verify decoded strokes and local tone at native pixel resolution."""
from pathlib import Path
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from detail_fixture import fixture
from details import metrics, native


def check(cli, folder):
    # Limits are in byte luma. The old ZX and MSX1 scans had gradient
    # errors of 40.15 and 46.25. Check strong edges and 8x8 averages too.
    cases = [
        ("zx-spectrum", 256, 192, 39.5, 59.1, 18.4),
        ("msx1-screen2", 256, 192, 45.5, 64.5, 4.9),
        ("thomson-to7-320x16", 320, 200, 54.0, 73.9, 5.9),
    ]
    path = folder / "strokes.png"
    preview = folder / "preview.png"
    for mode, width, height, gradient, edge, block in cases:
        source = np.tile(fixture(), (2, 2, 1))[:height, :width]
        Image.fromarray(source).save(path)
        score = encode(cli, path, preview, ["--mode", mode, "--no-scale"])
        with Image.open(preview) as image:
            decoded = native(np.array(image.convert("RGB")), height, width)
        errors = metrics(source, decoded)
        print(mode, score, errors)
        if (errors["gradient_mae"] > gradient or errors["edge_mae"] > edge
                or errors["block_mae"] > block):
            raise AssertionError(f"{mode} lost cell detail or local tone")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(tmp))
