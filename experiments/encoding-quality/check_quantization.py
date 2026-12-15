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

    # The previous automatic result on maui.jpg gained 0.21 and 0.09
    # over the OCS seed at 8 and 16 colors. Require a larger gain with
    # an actual ink change on at least one of these two depths.
    improved = False
    for depth in (3, 4):
        before, old = render("maui.jpg", depth, quantizer="ocs-bruteforce")
        with Image.open(preview) as png:
            original = png.getpalette()
        after, new = render("maui.jpg", depth, compare_api=True)
        with Image.open(preview) as png:
            changed = png.getpalette() != original
        print("small palette", depth, before, after, changed)
        if after < before or (new % 17).any():
            raise AssertionError("Low-color search regressed or left the OCS grid")
        if after >= before + 1 and changed and not np.array_equal(old, new):
            improved = True
    if not improved:
        raise AssertionError("No gain from changing the small palette")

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


def check_color_steps(cli, api, folder):
    """Check RGB step error at native resolution, including partial tiles."""
    y, x = np.indices((111, 157))
    red = x * 3 % 256
    stripes = np.stack([red, 100 + (x + y) // 5 % 2 * 67 - red * 0.29, y * 2], axis=-1)
    checker = np.stack([x * 255 // 156, y * 255 // 110, (x // 4 + y // 4) % 2 * 48 + 120], axis=-1)
    source = folder / "color-steps.png"
    preview = folder / "dots.png"
    api_preview = folder / "api-dots.png"
    improved = False
    for depth, pattern in [(2, checker), (5, stripes)]:
        pixels = pattern.astype(np.uint8)
        Image.fromarray(pixels).save(source)
        flags = ["--mode", "lores", "--depth", str(depth), "--width", "157", "--height", "111"]

        def run(choice):
            score = encode(cli, source, preview, [*flags, "--quantizer", choice])["s2"]
            with Image.open(preview) as png:
                palette = png.getpalette()
                decoded = native(np.array(png.convert("RGB")), *pixels.shape[:2])
            residual = decoded.astype(np.int32) - pixels
            steps = sum(np.sum(np.diff(residual, axis=axis) ** 2) for axis in (0, 1))
            return score, palette, decoded, np.sum(residual ** 2), steps

        before, original, _, color, steps = run("ocs-bruteforce")
        after, palette, decoded, new_color, new_steps = run("auto")
        print("color steps", depth, before, after, steps, new_steps)
        if after < before:
            raise AssertionError("Color step fit lowered the displayed score")
        # On a different build the automatic search can select another
        # palette. Only compare fixed-palette errors when the inks agree.
        if palette == original:
            if new_color > color or new_steps > steps:
                raise AssertionError("Fixed-palette substitution increased RGB or gradient error")
            improved |= bool(new_steps < steps and after > before)
        subprocess.run([api, "--apply-tuning", *flags, source, api_preview], check=True)
        with Image.open(api_preview) as png:
            np.testing.assert_array_equal(decoded, np.array(png.convert("RGB")))
    if not improved:
        raise AssertionError("Neither pattern improved with its original palette")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
        check_color_steps(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
