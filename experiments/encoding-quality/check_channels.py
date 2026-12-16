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


def check(cli, *, baseline_simd=False):
    source = fixture()
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "source.png"
        preview = Path(tmp) / "preview.png"
        Image.fromarray(source).save(path)

        def render(mode, depth, *flags):
            score = encode(cli, path, preview, ["--mode", mode, "--depth", str(depth),
                                                "--no-scale", *flags])
            with Image.open(preview) as image:
                decoded = native(np.array(image.convert("RGB")), *source.shape[:2])
            errors = metrics(source, decoded)
            regions = region_errors(decoded)
            print(mode, depth, *flags, score, errors, regions)
            return score["s2"], errors, regions, region_contrast(decoded)

        # Fixed black and white. Before patch selection S2 was -56.17,
        # edge error 135.01 and seam error 86.77.
        s2, errors, regions, _ = render("lores", 1)
        if (s2 < -55.7 or errors["edge_mae"] > 134 or errors["seam_mae"] > 83
                or regions["digits"] > 120):
            raise AssertionError("Monochrome diffusion lost stroke detail")

        # Before exchanging dots, Atkinson reversed 8.93% of checker
        # steps and flattened 54.27%. Check both to catch lost strokes.
        s2, errors, regions, contrast = render("lores", 1, "--dither", "atkinson")
        checker = contrast["checker"]
        if (s2 < -55.6 or errors["edge_mae"] > 125.5 or errors["loss"] > 33.5
                or errors["edge_return"] > 47.8 or regions["digits"] > 107
                or checker["reversed_fraction"] > 0.084
                or checker["correct_fraction"] < 0.373):
            raise AssertionError("Monochrome Atkinson lost checker or digit detail")
        # Before the 4x4 exchanges the vertical error was 110.91 and
        # aligned 2x2 tone error was 23.89. Watch excess contrast too.
        # FMA rounding can select a pattern with slightly more excess
        # but fewer halos. Require that trade to improve edge return.
        excess_limit = 93.0 if errors["edge_return"] <= 47.3 else 92.35
        if (regions["vertical"] > 110.8 or errors["tone2"] > 23.85
                or errors["excess"] > excess_limit):
            raise AssertionError("Atkinson dot exchanges lost thin verticals or tone")

        # Four inks scored 6.99 before matching patch color, with
        # 2.75 block error and 11.93 return on the flat side of edges.
        s2, errors, regions, _ = render("lores", 2)
        # Scalar quantization may favor edge detail over block averages.
        sharp = regions["checker"] <= 38.5 and errors["edge_mae"] < 44.8
        if (s2 < (7.2 if sharp else 7.5) or errors["dark_mae"] > 4.5
                or errors["block_mae"] > (2.71 if sharp else 2.6)
                or errors["edge_return"] > 11.8 or regions["digits"] > 33
                or regions["checker"] > 39.5):
            raise AssertionError("Four-color palette refit lost detail")
        # Before moving pairs the checker errors were 39.14 and 7.36.
        # Keep the slight increase in strong-edge overshoot bounded.
        if (regions["checker"] > 38.95 or regions["dark_checker"] > (7.4 if errors["excess"] < 23 else 7.34)
                or errors["excess"] > 23.15):
            raise AssertionError("Four-color dot placement lost fine strokes")

        # Sierra Lite previously scored 7.59 with 11.64 return and
        # 43.98% of midtone checker steps in the right direction.
        s2, errors, regions, contrast = render("lores", 2, "--dither", "sierra-lite")
        # A lower-overshoot fit can sacrifice a few checker steps.
        low_excess = errors["excess"] <= 23.2 and errors["edge_return"] <= 11.25 and s2 >= 8
        if (s2 < 7.7 or errors["edge_return"] > 11.56
                or errors["loss"] > (22.12 if low_excess else 22.05)
                or errors["excess"] > 23.36
                or contrast["checker"]["correct_fraction"] < (0.439 if low_excess else 0.443)
                or contrast["digits"]["reversed_fraction"] > 0.022
                or regions["dark_horizontal"] > (7.1 if low_excess else 7.07)):
            raise AssertionError("Sierra Lite lost checker or lettering detail")

        # Before the channel sweep S2 was 41.53, with 18.25 strong-edge
        # error, 6.83 dark-pair error and 16.61 checker error.
        s2, errors, regions, contrast = render("lores", 3)
        if (s2 < 42.5 or errors["edge_mae"] > 18 or errors["dark_mae"] > 6.75
                or errors["block_mae"] > 1.81 or regions["digits"] > 14.6
                or regions["checker"] > 16.5 or regions["horizontal"] > 15.1
                or regions["vertical"] > 13.9):
            raise AssertionError("Eight-color channel fit lost detail")

        # Before nested selection 61.50% of digit strokes and 21.58%
        # of dark digit strokes had the correct direction. Checking
        # only shadows dropped the first fraction to 61.43%.
        if (s2 < 44.5 or errors["edge_return"] > 4.72 or errors["loss"] > 10.9
                or contrast["digits"]["correct_fraction"] < 0.619
                or contrast["dark_digits"]["correct_fraction"] < 0.22
                or contrast["dark_digits"]["reversed_fraction"] > 1 / contrast["dark_digits"]["pairs"]
                or contrast["vertical"]["correct_fraction"] < 0.624
                or contrast["checker"]["correct_fraction"] < 0.614):
            raise AssertionError("Eight-color diffusion flattened or reversed strokes")
        # The previous winner gave 12.55 on horizontal lines, 4.54
        # return and 15.67 on the checker. Limit the checker trade-off.
        fine_lines = regions["horizontal"] <= 12.2 and s2 >= 45
        if (regions["horizontal"] > 12.5 or errors["edge_return"] > (4.57 if fine_lines else 4.51)
                or regions["checker"] > 15.75 or errors["dark_mae"] > (6 if fine_lines else 5.92)):
            raise AssertionError("Directional diffusion lost small strokes or shadow detail")

        # Stucki originally gave 13.12 horizontal error. Without the
        # dark contrast guard the eight-level lines overshoot to 8.29.
        s2, errors, regions, contrast = render("lores", 3, "--dither", "stucki")
        shadow = contrast["dark_horizontal"]
        # A second palette improves shadows and checker strokes, with a
        # corresponding increase in horizontal line error.
        fine_checker = s2 >= 47 and errors["dark_mae"] < 6 and regions["checker"] < 14.5
        if (s2 < 42.6 or errors["edge_return"] > (4.95 if fine_checker else 4.52)
                or errors["dark_mae"] > 6.78
                or regions["horizontal"] > (13.35 if fine_checker else 12.75)
                or shadow["correct_fraction"] < 0.46
                or abs(shadow["decoded"] - shadow["source"]) > 0.2):
            raise AssertionError("Stucki lost thin horizontal lines")

        # Before nested selection 52.8% of dark digit steps were flat
        # and only 33.7% of dark checker steps had the correct sign.
        s2, errors, regions, contrast = render("hires", 4)
        dark = contrast["dark_digits"]
        if (s2 < 61.02 or errors["edge_mae"] > 7.98 or errors["dark_mae"] > 4.85
                or errors["edge_return"] > 2.31 or errors["seam_mae"] > 5.9
                or regions["horizontal"] > 6.4 or regions["vertical"] > 6
                or regions["checker"] > 6.8 or dark["flat_fraction"] > 0.522
                or contrast["dark_checker"]["correct_fraction"] < 0.355
                or abs(dark["decoded"] - dark["source"]) > 0.4):
            raise AssertionError("Hires diffusion lost fine strokes")
        # The previous Hires pattern had 6.46 dark checker error
        # and 7.85 strong-edge error across the fixture.
        checker_limit = 6.5 if errors["edge_mae"] <= 7.79 or regions["horizontal"] < 6 else 6.44
        vertical_limit = 5.8 if regions["horizontal"] < 6.1 and regions["checker"] < 6.6 else 5.66
        if (regions["dark_checker"] > checker_limit or errors["edge_mae"] > 7.85
                or regions["vertical"] > vertical_limit):
            raise AssertionError("Hires dot exchanges lost vertical or checker detail")

        # At five planes Atkinson used to give 7.13 checker error and
        # 1.71 return. Check the weak strokes as well as the strong steps.
        s2, errors, regions, _ = render("lores", 5, "--dither", "atkinson")
        sharp = errors["edge_mae"] < 7 and regions["checker"] < 6.8
        if (s2 < 72.55 or errors["edge_return"] > 1.73 or errors["edge_mae"] > 7.11
                or regions["checker"] > 7.13 or regions["horizontal"] > 4.90
                or regions["dark_digits"] > (3.4 if sharp else 3.31)):
            raise AssertionError("Five-plane Atkinson lost repeated or near-black strokes")

        def crop_errors(name, depth, mode="lores", *flags):
            examples = Path(__file__).resolve().parents[2] / "examples"
            with Image.open(examples / name) as image:
                x, y = (image.width - 224) // 2, (image.height - 144) // 2
                crop = image.crop((x, y, x + 224, y + 144)).convert("RGB")
            crop.save(path)
            score = encode(cli, path, preview, ["--mode", mode, "--depth", str(depth),
                                                "--no-scale", *flags])
            with Image.open(preview) as image:
                decoded = native(np.array(image.convert("RGB")), crop.height, crop.width)
            return score["s2"], metrics(np.array(crop), decoded)

        # A mixed pattern gained 1.82 S2 by suppressing overshoot here,
        # but flattened the actual steps (contrast loss 13.55 -> 48.93).
        s2, errors = crop_errors("ramps.png", 1)
        if errors["loss"] > 14 or errors["gradient_mae"] > 53:
            raise AssertionError("Monochrome ramp steps lost contrast")
        # The old pattern scored -74.73 with 31.88 return. The best
        # unguarded trial raised dark-pair error above 14.9.
        if (s2 < -73 or errors["edge_return"] > 25 or errors["dark_mae"] > 14.7
                or errors["block_mae"] > 10.04):
            raise AssertionError("Monochrome ramp dot placement regressed")
        if (s2 < -72.25 or errors["tone2"] > 23 or errors["dark_mae"] > 14.5):
            raise AssertionError("Monochrome ramp texture or local tone regressed")

        # Single-dot replacements improve tone inside the ramps. The
        # previous eight-color result scored -0.09 with 1.90 block error.
        s2, errors = crop_errors("ramps.png", 3)
        if (s2 < 0.4 or errors["block_mae"] > 1.86 or errors["loss"] > 18.8
                or errors["edge_return"] > 0.01):
            raise AssertionError("Eight-color ramp tone or boundary regression")
        # The prior pattern scored 0.74 with 18.74 loss and zero excess.
        # Require the step itself to improve along with the frame score.
        if (s2 < 1.15 or errors["loss"] > 17.5 or errors["excess"] > 0.01
                or errors["dark_mae"] > 3.5 or errors["tone2"] > 3.07):
            raise AssertionError("Eight-color ramp lost contrast or shadow texture")

        # The strong red step still overshoots. A palette trial eliminated
        # that error by turning the first dark red band black.
        s2, errors = crop_errors("ramps.png", 5)
        if (s2 < 67.2 or errors["dark_mae"] > 0.45 or errors["gradient_mae"] > 0.8
                or errors["excess"] > 4.28 or errors["loss"] > 0.01):
            raise AssertionError("Five-plane ramp lost texture or step contrast")

        # Stucki put dark red on the black side of 107 of 144 steps.
        # The original scan lost 3.15 levels and scored 66.56.
        s2, errors = crop_errors("ramps.png", 5, "lores", "--dither", "stucki")
        if (s2 < 66.65 or errors["loss"] > 1.9 or errors["excess"] > 0.01
                or errors["adjacent_mae"] > 0.01 or errors["dark_mae"] > 0.47):
            raise AssertionError("Five-plane Stucki lost contrast at the ramp boundary")

        # Using only the frame guard raised loss from 1.62 to 1.66.
        # Protect each strong step while still improving the whole frame.
        s2, errors = crop_errors("grungy.png", 5)
        if (s2 < 85.7 or errors["loss"] > 1.61 or errors["excess"] > 1.77
                or errors["edge_return"] > 1.72):
            raise AssertionError("Five-plane diffusion lost strong edges or introduced ringing")

        # Without the return guard the higher-scoring pattern raises
        # mean return from 73.09 to 77.18 across 63 adjacent pairs.
        _, errors = crop_errors("grungy.png", 1)
        # Just 63 pairs contribute here. On the non-FMA Windows build
        # the scalar scan has a separate baseline (85.09 and 138.09).
        max_return, max_seam = (85.5, 139) if baseline_simd else (74, 136)
        if errors["edge_return"] > max_return or errors["seam_mae"] > max_seam:
            raise AssertionError("Monochrome edge or patch boundary regression")

        # The luma-only search tied at 12.62 with 8.62 dark-pair error.
        s2, errors = crop_errors("space3.png", 3)
        if (s2 < 13.2 or errors["edge_mae"] > 21.3 or errors["dark_mae"] > 8.3
                or errors["edge_return"] > 6.2 or errors["seam_mae"] > 14):
            raise AssertionError("Eight-color diffusion lost shadow or edge detail")

        # Before checking individual steps and aligned boxes this tied at
        # 13.74 with 4.58 tone error and 7.79 dark-pair error.
        if (s2 < 13.84 or errors["tone2"] > 4.56 or errors["dark_mae"] > 7.65
                or errors["loss"] > 10.38 or errors["excess"] > 10.32):
            raise AssertionError("Eight-color dot search lost shadow contrast or tone")

        # Checking aligned boxes alone leaves 2.71 dark-pair error.
        s2, errors = crop_errors("asterix.png", 4, "hires")
        if (s2 < 56.05 or errors["dark_mae"] > 2.68 or errors["tone2"] > 2.49
                or errors["edge_mae"] > 13.28 or errors["edge_return"] > 1.59):
            raise AssertionError("Hires dot search lost fine shadow detail")


if __name__ == "__main__":
    check(Path(sys.argv[1]).resolve(), baseline_simd="--baseline-simd" in sys.argv[2:])
