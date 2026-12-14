#!/usr/bin/env python3
"""Regression checks for regular palette and diffusion fits on native lettering."""
from pathlib import Path
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from detail_fixture import fixture, region_contrast, region_errors
from details import metrics, native


def check(cli):
    source = fixture()
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "source.png"
        preview = Path(tmp) / "preview.png"
        Image.fromarray(source).save(path)

        def render(mode, depth):
            score = encode(cli, path, preview, ["--mode", mode, "--depth", str(depth), "--no-scale"])
            with Image.open(preview) as image:
                decoded = native(np.array(image.convert("RGB")), *source.shape[:2])
            errors = metrics(source, decoded)
            regions = region_errors(decoded)
            print(mode, depth, score, errors, regions)
            return score["s2"], errors, regions, region_contrast(decoded)

        # Fixed black and white. Before patch selection S2 was -56.17,
        # edge error 135.01 and seam error 86.77.
        s2, errors, regions, _ = render("lores", 1)
        if (s2 < -55.7 or errors["edge_mae"] > 134 or errors["seam_mae"] > 83
                or regions["digits"] > 120):
            raise AssertionError("Monochrome diffusion lost stroke detail")

        # Four inks scored 6.99 before matching patch color, with
        # 2.75 block error and 11.93 return on the flat side of edges.
        s2, errors, regions, _ = render("lores", 2)
        if (s2 < 7.5 or errors["dark_mae"] > 4.5 or errors["block_mae"] > 2.6
                or errors["edge_return"] > 11.8 or regions["digits"] > 33
                or regions["checker"] > 39.5):
            raise AssertionError("Four-color palette refit lost detail")

        # Before the channel sweep S2 was 41.53, with 18.25 strong-edge
        # error, 6.83 dark-pair error and 16.61 checker error.
        s2, errors, regions, _ = render("lores", 3)
        if (s2 < 42.5 or errors["edge_mae"] > 18 or errors["dark_mae"] > 6.75
                or errors["block_mae"] > 1.81 or regions["digits"] > 14.6
                or regions["checker"] > 16.5 or regions["horizontal"] > 15.1
                or regions["vertical"] > 13.9):
            raise AssertionError("Eight-color channel fit lost detail")

        # The previous Hires fit flattened 58.5% of the dark digit steps.
        s2, errors, regions, contrast = render("hires", 4)
        dark = contrast["dark_digits"]
        if (s2 < 60.7 or errors["edge_mae"] > 8.2 or errors["dark_mae"] > 5.1
                or errors["edge_return"] > 2.6 or errors["seam_mae"] > 6.4
                or regions["horizontal"] > 7 or regions["vertical"] > 6.5
                or regions["checker"] > 7.2 or dark["flat_fraction"] > 0.56
                or abs(dark["decoded"] - dark["source"]) > 0.4):
            raise AssertionError("Hires diffusion lost fine strokes")

        def crop_errors(name, depth):
            examples = Path(__file__).resolve().parents[2] / "examples"
            with Image.open(examples / name) as image:
                x, y = (image.width - 224) // 2, (image.height - 144) // 2
                crop = image.crop((x, y, x + 224, y + 144)).convert("RGB")
            crop.save(path)
            score = encode(cli, path, preview, ["--mode", "lores", "--depth", str(depth),
                                                "--no-scale"])
            with Image.open(preview) as image:
                decoded = native(np.array(image.convert("RGB")), crop.height, crop.width)
            return score["s2"], metrics(np.array(crop), decoded)

        # A mixed pattern gained 1.82 S2 by suppressing overshoot here,
        # but flattened the actual steps (contrast loss 13.55 -> 48.93).
        _, errors = crop_errors("ramps.png", 1)
        if errors["loss"] > 14 or errors["gradient_mae"] > 53:
            raise AssertionError("Monochrome ramp steps lost contrast")

        # Without the return guard the higher-scoring pattern raises
        # mean return from 73.09 to 77.18 across 63 adjacent pairs.
        _, errors = crop_errors("grungy.png", 1)
        if errors["edge_return"] > 74 or errors["seam_mae"] > 136:
            raise AssertionError("Monochrome edge or patch boundary regression")

        # The luma-only search tied at 12.62 with 8.62 dark-pair error.
        s2, errors = crop_errors("space3.png", 3)
        if (s2 < 13.2 or errors["edge_mae"] > 21.3 or errors["dark_mae"] > 8.3
                or errors["edge_return"] > 6.2 or errors["seam_mae"] > 14):
            raise AssertionError("Eight-color diffusion lost shadow or edge detail")


if __name__ == "__main__":
    check(Path(sys.argv[1]).resolve())
