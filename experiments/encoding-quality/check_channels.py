#!/usr/bin/env python3
"""Regression check for diffusion palette fitting on native small lettering."""
from pathlib import Path
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from detail_fixture import fixture, region_errors
from details import metrics, native


def check(cli):
    source = fixture()
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "source.png"
        preview = Path(tmp) / "preview.png"
        Image.fromarray(source).save(path)
        score = encode(cli, path, preview, ["--mode", "lores", "--depth", "3", "--no-scale"])
        with Image.open(preview) as image:
            decoded = native(np.array(image.convert("RGB")), *source.shape[:2])
    errors = metrics(source, decoded)
    regions = region_errors(decoded)
    # Before the channel sweep S2 was 41.53, with 18.25 strong-edge
    # error, 6.83 dark-pair error and 16.61 checker error.
    print(score, errors, regions)
    return (score["s2"] >= 42.5 and errors["edge_mae"] <= 18 and
            errors["dark_mae"] <= 6.75 and errors["block_mae"] <= 1.81 and
            regions["digits"] <= 14.6 and regions["checker"] <= 16.5 and
            regions["horizontal"] <= 15.1 and regions["vertical"] <= 13.9)


if __name__ == "__main__":
    sys.exit(0 if check(Path(sys.argv[1]).resolve()) else 1)
