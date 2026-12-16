"""Replay TO8 bitmap pages and the programmable palette at native size."""
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from detail_fixture import fixture, region_errors
from details import metrics


def replay(pages, registers, colors):
    """Decode page A followed by B and the EF9369 GB,R register pairs."""
    if colors not in (4, 16) or len(pages) != 16000 or len(registers) != 2 * colors:
        raise ValueError("Invalid TO8 bitmap or palette length")
    a, b = np.frombuffer(pages, np.uint8).reshape(2, 8000)
    gb, r = np.frombuffer(registers, np.uint8).reshape(colors, 2).T
    if np.any(r > 15):
        raise ValueError("Invalid TO8 red channel")
    levels = np.array([0, 96, 124, 143, 159, 172, 183, 194,
                       203, 212, 220, 228, 235, 242, 248, 255], dtype=np.uint8)
    palette = levels[np.stack((r, gb >> 4, gb & 15), axis=1)]
    if colors == 4:
        # The high plane is in page B. Each byte starts with the leftmost bit.
        indices = np.unpackbits(b) * 2 + np.unpackbits(a)
    else:
        # The high byte supplies both pixels before the low byte.
        indices = np.stack((b >> 4, b & 15, a >> 4, a & 15), axis=1)
    return palette[indices.reshape(200, -1)]


def neutral_cast(source, decoded):
    """Channel spread of mean residuals on nearly neutral 4x4 blocks."""
    h, w = source.shape[:2]
    blocks = (h // 4, 4, w // 4, 4)
    neutral = (np.ptp(source, axis=2) <= 4).reshape(blocks).all(axis=(1, 3))
    residual = (decoded.astype(int) - source).reshape(*blocks, 3).mean(axis=(1, 3))
    return np.ptp(residual[neutral], axis=1).mean()


def check(cli, api, folder):
    path, preview = folder / "source.png", folder / "api.png"

    def render(image, colors):
        Image.fromarray(image).save(path)
        out = folder / f"frame-{colors}.bin"
        flags = ["--mode", f"thomson-to8-{image.shape[1]}x{colors}",
                 "--dither", "floyd-steinberg"]
        score = encode(cli, path, out, [*flags, "--no-scale"])["s2"]
        decoded = replay(out.read_bytes(), out.with_suffix(".pal").read_bytes(), colors)
        subprocess.run([api, "--apply-tuning", *flags, path, preview], check=True)
        with Image.open(preview) as im:
            np.testing.assert_array_equal(decoded, np.array(im.convert("RGB")))
        errors = metrics(image, decoded)
        print(colors, score, errors)
        return score, errors, decoded

    digits = np.tile(fixture(), (2, 2, 1))[:200, :320]
    score, errors, decoded = render(digits, 4)
    strokes = region_errors(decoded[:144, :224])
    if (score < -36 or errors["dark_mae"] > 31 or strokes["digits"] > 24.9
            or strokes["vertical"] > 22.4 or strokes["checker"] > 28.9):
        raise AssertionError("TO8 four-color diffusion lost fine strokes")

    # A high-scoring diffusion variant raised neutral cast from 28.41 to 67.63.
    examples = Path(__file__).resolve().parents[2] / "examples"
    with Image.open(examples / "space3.png") as im:
        space = np.array(im.convert("RGB"))
    score, errors, decoded = render(space, 4)
    if (score < -59.4 or errors["edge_return"] > 14.2
            or not neutral_cast(space, decoded) <= 28.5):
        raise AssertionError("TO8 four-color shadows acquired a halo or color cast")

    score, errors, decoded = render(digits[:, :160], 16)
    # The low-halo fit trades some contrast for lower edge return.
    low_halo = errors["edge_return"] <= 6.5 and errors["dark_mae"] <= 29.5
    if (score < (-24 if low_halo else -23.5) or errors["loss"] > (14.35 if low_halo else 14.2)
            or errors["edge_return"] > 6.8
            or errors["tone2"] > 6.8 or errors["dark_mae"] > 30):
        raise AssertionError("TO8 sixteen-color diffusion lost contrast or local tone")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
