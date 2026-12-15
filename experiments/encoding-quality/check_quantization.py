"""Compare adaptive OCS fitting with its original single-quantizer fallback."""
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from details import native


EXAMPLES = Path(__file__).resolve().parents[2] / "examples"


def check(cli, api, folder):
    preview = folder / "preview.png"
    api_preview = folder / "api.png"

    def render(name, depth, *extra, quantizer="auto", compare_api=False):
        image = EXAMPLES / name
        flags = ["--mode", "lores", "--width", "160", "--height", "112",
                 "--depth", str(depth), "--quantizer", quantizer, *extra]
        score = encode(cli, image, preview, flags)["s2"]
        with Image.open(preview) as png:
            pixels = native(np.array(png.convert("RGB")), 112, 160)
        if compare_api:
            subprocess.run([api, "--apply-tuning", *flags, image, api_preview], check=True)
            with Image.open(api_preview) as png:
                np.testing.assert_array_equal(pixels, np.array(png.convert("RGB")))
        return score, pixels

    # Compare within each build since floating-point choices can change
    # the winning palette. A no-op search must not pass on ties alone.
    gains = []
    for name, depth in [("asterix.png", 3), ("makena.jpg", 4), ("brick.png", 5)]:
        before, _ = render(name, depth, quantizer="ocs-bruteforce")
        after, pixels = render(name, depth, compare_api=True)
        print(name, depth, before, after)
        if after < before or (pixels % 17).any():
            raise AssertionError("Lower score or non-OCS color in the displayed image")
        gains.append(after - before)
    if max(gains) < 1:
        raise AssertionError("No material gain over the original quantizer")

    for choice in ("pnn", "median-cut", "ocs-bruteforce"):
        render("asterix.png", 3, quantizer=choice, compare_api=True)

    # These settings intentionally bypass the search, even on a winning input.
    for flags in [("--dither", "none"), ("--dither", "bayer4x4"),
                  ("--dither-strength", "0"), ("--refine", "0"),
                  ("--reserve-range", "4-5", "0055ff")]:
        _, fixed = render("asterix.png", 3, *flags, quantizer="ocs-bruteforce")
        _, auto = render("asterix.png", 3, *flags)
        np.testing.assert_array_equal(auto, fixed)
    with Image.open(preview) as png:
        if any(index in (4, 5) for _, index in png.getcolors()):
            raise AssertionError("Pixel routed to a reserved pen")

    render("makena.jpg", 4, "--lock-index", "2", "ff00ff", compare_api=True)
    with Image.open(preview) as png:
        palette = png.getpalette()
        if palette[:3] != [0, 0, 0] or palette[6:9] != [255, 0, 255]:
            raise AssertionError("Locked entry moved during palette fitting")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
