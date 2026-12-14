#!/usr/bin/env python3
"""Generate a native 224x144 detail target and score saved details.py crops."""
import argparse
from pathlib import Path

import numpy as np
from PIL import Image


# Each digit uses five rows of three bits, most significant bit on the left.
DIGITS = np.array([
    (7, 5, 5, 5, 7), (2, 6, 2, 2, 7), (7, 1, 7, 4, 7), (7, 1, 7, 1, 7),
    (5, 5, 7, 1, 1), (7, 4, 7, 1, 7), (7, 4, 7, 5, 7), (7, 1, 2, 2, 2),
    (7, 5, 7, 5, 7), (7, 5, 7, 1, 7),
])


def fixture():
    y, x = np.indices((144, 224))
    row = y % 12
    dark = y >= 96
    base = np.where(dark, 6 + (x // 28) * 2, 24 + (y // 12) * 25)
    rgb = np.stack((base, base, base), axis=-1)
    rgb[:96, :, 0] += x[:96] // 6
    rgb[:96, :, 2] += (223 - x[:96]) // 6
    bits = DIGITS[x // 4 % 10, row % 5]
    digits = (row < 5) & ((bits & (4 >> (x % 4))) != 0)
    horizontal = (row == 7) & (x < 112)
    vertical = (row >= 7) & (x >= 112) & (x % 3 == 0)
    checker = (row >= 9) & (x < 112) & ((x + y) % 2 == 0)
    contrast = np.where(dark, 8, np.where((x // 40) % 2 == 0, 32, 72))
    ink = digits | horizontal | vertical | checker
    rgb = (rgb + (ink * contrast)[:, :, None]).clip(0, 255)

    # Four horizontal subpixel phases. Clamp the first column so the
    # last stroke on the right cannot bleed into the next line.
    phase = ((y // 8) % 4)[:, :, None]
    left = rgb[:, np.maximum(np.arange(rgb.shape[1]) - 1, 0)]
    return ((rgb * (4 - phase) + left * phase + 2) // 4).astype(np.uint8)


def region_steps(decoded):
    """Yield signed source and decoded steps within each fixture region."""
    source = fixture()
    if decoded.shape != source.shape:
        raise ValueError("Expected a 224x144 native RGB crop")
    y, x = np.indices(source.shape[:2])
    row = y % 12
    regions = {
        "digits": row < 6,
        "horizontal": (row >= 6) & (row <= 8) & (x < 112),
        "vertical": (row >= 7) & (x >= 112),
        "checker": (row >= 9) & (x < 112),
    }
    def gradients(rgb):
        luma = rgb.astype(np.int32) @ [2126, 7152, 722]
        return np.diff(luma, axis=0), np.diff(luma, axis=1)

    ref, out = gradients(source), gradients(decoded)
    for name, region in regions.items():
        for prefix, band in [("", y < 96), ("dark_", y >= 96)]:
            mask = region & band
            vertical = mask[:-1] & mask[1:]
            horizontal = mask[:, :-1] & mask[:, 1:]
            yield (prefix + name, np.concatenate([ref[0][vertical], ref[1][horizontal]]),
                   np.concatenate([out[0][vertical], out[1][horizontal]]))


def region_errors(decoded):
    """Mean absolute luma step error within each group, including weak steps."""
    return {name: round(float(np.abs(out - ref).mean()) / 10000, 5)
            for name, ref, out in region_steps(decoded)}


def region_contrast(decoded):
    """Measure contrast, flat pairs and polarity on strokes of at least four levels."""
    result = {}
    for name, ref, out in region_steps(decoded):
        # Include half-contrast steps in the eight-level dark pattern.
        keep = np.abs(ref) >= 40000
        directed = out[keep] * np.sign(ref[keep])
        result[name] = dict(pairs=int(directed.size),
                            source=round(float(np.abs(ref[keep]).mean()) / 10000, 5),
                            decoded=round(float(directed.mean()) / 10000, 5),
                            flat_fraction=round(float(np.mean(directed == 0)), 5),
                            reversed_fraction=round(float(np.mean(directed < 0)), 5),
                            correct_fraction=round(float(np.mean(directed > 0)), 5))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--save", type=Path, help="Write the lossless source PNG")
    parser.add_argument("--contrast", action="store_true", help="Report contrast and stroke polarity")
    parser.add_argument("crops", type=Path, nargs="*", help="Native decoded PNGs to measure")
    args = parser.parse_args()
    if not args.save and not args.crops:
        parser.error("Specify --save or at least one crop")
    if args.save:
        Image.fromarray(fixture()).save(args.save, format="PNG")
    for path in args.crops:
        with Image.open(path) as image:
            measure = region_contrast if args.contrast else region_errors
            print(path.name, measure(np.array(image.convert("RGB"))))
