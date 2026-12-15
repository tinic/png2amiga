"""Replay Genesis tile bytes, map and CRAM at native resolution."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from detail_fixture import fixture, region_errors
from details import metrics


def decode(data, width, height, shadow):
    cells = width * height // 64
    n = len(data) - 128 - 2 * cells
    if not 32 <= n <= 2048 * 32 or n % 32:
        raise AssertionError("Invalid tile storage")
    packed = np.frombuffer(data, np.uint8, count=n).reshape(-1, 8, 4)
    tiles = np.stack([packed >> 4, packed & 15], axis=-1).reshape(-1, 8, 8)
    words = np.frombuffer(data, ">u2", count=cells, offset=n)
    cram = np.frombuffer(data, ">u2", offset=n + 2 * cells)
    if (cram & 0xf111).any() or (words & 2047).max() >= len(tiles) or not tiles.all():
        raise AssertionError("Invalid BGR333, tile reference or transparent pixel")
    if not shadow and (words & 32768).any():
        raise AssertionError("Unexpected priority")
    indices = tiles[words & 2047]
    horizontal = (words & 2048) != 0
    vertical = (words & 4096) != 0
    indices[horizontal] = indices[horizontal, :, ::-1]
    indices[vertical] = indices[vertical, ::-1, :]
    colors = cram[indices + 16 * ((words >> 13) & 3)[:, None, None]]
    channels = (colors[..., None] >> [1, 5, 9]) & 7
    levels = np.array([0, 36, 73, 109, 146, 182, 219, 255], np.uint8)
    if shadow:
        # Low priority halves each three-bit component.
        channels[words < 32768] >>= 1
    return levels[channels].reshape(height // 8, width // 8, 8, 8, 3).transpose(
        0, 2, 1, 3, 4).reshape(height, width, 3)


def check(cli, api, folder):
    # Repeat the native chart with different neighbours across the joins.
    for mode, method in (("h32", "opt-checker"), ("h40-sh", "floyd-steinberg")):
        width = 256 if mode == "h32" else 320
        if mode == "h32":
            image = np.tile(fixture(), (2, 2, 1))[:224, :width]
        else:
            path = Path(__file__).resolve().parents[2] / "examples/asterix.png"
            with Image.open(path) as im:
                x, y = (im.width - width) // 2, (im.height - 224) // 2
                image = np.array(im.crop((x, y, x + width, y + 224)).convert("RGB"))
        source = folder / "source.png"
        raw = folder / "output.bin"
        preview = folder / "api.png"
        Image.fromarray(image).save(source)
        flags = ["--mode", "genesis-" + mode, "--dither", method]
        subprocess.run([cli, source, raw, *flags, "--no-scale"], check=True)
        data = raw.read_bytes()
        decoded = decode(data, width, 224, mode.endswith("-sh"))
        subprocess.run([api, "--apply-tuning", *flags, source, preview], check=True)
        with Image.open(preview) as im:
            np.testing.assert_array_equal(decoded, np.array(im.convert("RGB")))
        text = subprocess.check_output([cli, "--score-vs", source, preview], text=True)
        score = float(re.search(r"S2:\s*(-?\d+(?:\.\d+)?)", text)[1])
        errors = metrics(image, decoded)
        print(mode, score, errors)
        if mode == "h32":
            np.testing.assert_array_equal(decoded[144:], decoded[:80])
            np.testing.assert_array_equal(decoded[:, 224:], decoded[:, :width - 224])
            strokes = region_errors(decoded[:144, :224])
            # Before line reassignment S2 was 28.49, checker error 8.72.
            if (score < 28.53 or strokes["checker"] > 8.67 or strokes["digits"] > 15.41
                    or strokes["horizontal"] > 14.45 or strokes["vertical"] > 11.8
                    or errors["edge_return"] > 5.73):
                raise AssertionError("Lost repeated checker detail or fine strokes")
        else:
            words = np.frombuffer(data, ">u2", count=1120, offset=len(data) - 128 - 2240)
            if not (words < 32768).any() or not (words >= 32768).any():
                raise AssertionError("Missing shadow or normal tiles")
            # Explicit FS used to score 38.99 with 16.66 strong-edge error.
            if (score < 42 or errors["edge_mae"] > 16.3 or errors["dark_mae"] > 7.8
                    or errors["loss"] > 9.3 or errors["edge_return"] > 4.5):
                raise AssertionError("Lost shadow detail or edge contrast")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
