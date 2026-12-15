"""Replay Tandy RGBI banks and palette registers at native pixel size."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from detail_fixture import fixture, region_contrast, region_errors
from details import metrics


RGBI = np.array([list(bytes.fromhex(code)) for code in (
    "000000 0000aa 00aa00 00aaaa aa0000 aa00aa aa5500 aaaaaa "
    "555555 5555ff 55ff55 55ffff ff5555 ff55ff ffff55 ffffff").split()], np.uint8)


def replay(data, width):
    count = 2 if width == 160 else 4
    if width not in (160, 320, 640) or len(data) != count * 8192 + 16:
        raise ValueError("Wrong Tandy dimensions or bank size")
    registers = np.frombuffer(data, np.uint8, offset=count * 8192)
    if np.any(registers >= 16):
        raise ValueError("Invalid RGBI register")
    if width != 640 and not np.array_equal(registers, np.arange(16)):
        raise ValueError("Unexpected change to the fixed RGBI palette")
    banks = np.frombuffer(data, np.uint8, count=count * 8192).reshape(count, 8192)
    # Interleave scan lines, skipping the unused 192 bytes in each bank.
    rows = banks[:, :8000].reshape(count, 200 // count, -1).transpose(1, 0, 2).reshape(200, -1)
    if width == 640:
        # Each pair gives the low plane then the high plane, MSB first.
        indices = np.unpackbits(rows[:, ::2], axis=1) + 2 * np.unpackbits(rows[:, 1::2], axis=1)
    else:
        indices = np.stack((rows >> 4, rows & 15), axis=-1).reshape(200, width)
    return RGBI[registers[indices]]


def check(cli, api, folder):
    source, preview = folder / "input.png", folder / "preview.png"
    raw = folder / "screen.raw"

    def render(image):
        width = image.shape[1]
        Image.fromarray(image).save(source)
        flags = ["--mode", f"tandy-{width}", "--dither", "floyd-steinberg"]
        subprocess.run([cli, source, raw, *flags, "--no-scale"], check=True)
        decoded = replay(raw.read_bytes(), width)
        subprocess.run([api, "--apply-tuning", *flags, source, preview], check=True)
        with Image.open(preview) as im:
            np.testing.assert_array_equal(decoded, np.array(im.convert("RGB")))
        return decoded

    # Vary the order across banks, with noncontiguous registers and brown.
    y, x = np.indices((200, 640))
    art = RGBI[[1, 6, 11, 15]][(x + 3 * y) % 4]
    np.testing.assert_array_equal(render(art), art)

    # Original scores were -27.32, -30.22 and -37.09. Check ringing
    # and shadow noise separately from the full-frame score.
    for width, floor, dark, halo in ((160, -27.2, 31.2, 12.86),
                                     (320, -29.9, 32.5, 13.0),
                                     (640, -36.8, 35.4, 10.62)):
        image = np.tile(fixture(), (2, 3, 1))[:200, :width]
        decoded = render(image)
        errors = metrics(image, decoded)
        text = subprocess.check_output([cli, "--score-vs", source, preview], text=True)
        score = float(re.search(r"S2:\s*(-?\d+(?:\.\d+)?)", text)[1])
        print(width, score, errors)
        if score < floor or errors["dark_mae"] > dark or errors["edge_return"] > halo:
            raise AssertionError(f"Tandy {width} lost detail or increased ringing")
        if width >= 224:
            crop = decoded[:144, :224]
            regions = region_errors(crop)
            digits = region_contrast(crop)["dark_digits"]
            print(regions, digits)
            # A low error can come from flattening the dark strokes.
            if digits["correct_fraction"] < 0.32 or digits["reversed_fraction"] > 0.077:
                raise AssertionError("Tandy diffusion lost the direction of dark strokes")
            if regions["dark_vertical"] > 39.8 or regions["dark_digits"] > 32.55:
                raise AssertionError("Tandy diffusion lost dark hairlines or digits")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
