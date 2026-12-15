"""Replay programmable MSX2 screens and check native diffusion detail."""
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from detail_fixture import fixture, region_contrast, region_errors
from details import metrics


def replay(data, screen):
    """Decode BLOAD, RGB333 registers and high bits first in each VRAM byte."""
    width, bits, size = {5: (256, 4, 0x76A0), 6: (512, 2, 0x76A0),
                         7: (512, 4, 0xFAA0)}[screen]
    header = b"\xfe\0\0" + (size - 1).to_bytes(2, "little") + b"\0\0"
    if len(data) != size + 7 or data[:7] != header:
        raise ValueError("Invalid MSX2 BLOAD header or length")
    vram = np.frombuffer(data, np.uint8, offset=7)
    rb, green = vram[-32::2], vram[-31::2]
    if np.any(rb & 0x88) or np.any(green & 0xF8):
        raise ValueError("Invalid RGB333 palette")
    rgb = np.stack((rb >> 4, green, rb & 7), axis=1)
    palette = ((rgb.astype(int) * 255 + 3) // 7).astype(np.uint8)
    pixels = vram[:width * 212 * bits // 8, None]
    indices = (pixels >> np.arange(8 - bits, -1, -bits)) & ((1 << bits) - 1)
    return palette[indices.reshape(212, width)]


def check(cli, api, folder):
    path, preview = folder / "source.png", folder / "api.png"

    def render(image, screen):
        Image.fromarray(image).save(path)
        out = folder / f"frame.sc{screen}"
        flags = ["--mode", f"msx2-screen{screen}", "--dither", "floyd-steinberg"]
        score = encode(cli, path, out, [*flags, "--no-scale"])["s2"]
        decoded = replay(out.read_bytes(), screen)
        subprocess.run([api, "--apply-tuning", *flags, path, preview], check=True)
        with Image.open(preview) as im:
            np.testing.assert_array_equal(decoded, np.array(im.convert("RGB")))
        errors = metrics(image, decoded)
        print(screen, score, errors)
        return score, errors, decoded

    digits = np.tile(fixture(), (2, 3, 1))[:212, :512]
    score, errors, decoded = render(digits[:, :256], 5)
    crop = decoded[:144, :224]
    # Without the shadow guard the verticals reach 16.84 levels
    # of contrast for a 5.56-level target.
    if (score < 22.4 or errors["edge_return"] > 5.8 or region_errors(crop)["digits"] > 14
            or region_contrast(crop)["dark_vertical"]["decoded"] > 12):
        raise AssertionError("SCREEN 5 lost lettering or exaggerated dark strokes")

    score, errors, decoded = render(digits, 6)
    if (score < -31.1 or errors["edge_mae"] > 30.8 or errors["dark_mae"] > 11.2
            or region_errors(decoded[:144, :224])["horizontal"] > 23.5):
        raise AssertionError("SCREEN 6 lost four-color stroke detail")

    # The overlapping box objective alone can improve S2 while
    # increasing the error of aligned 2x2 blocks from 3.66 to 3.80.
    examples = Path(__file__).resolve().parents[2] / "examples"
    with Image.open(examples / "ramps.png") as im:
        ramps = np.tile(np.array(im.convert("RGB")), (2, 2, 1))[:212, :512]
    score, errors, decoded = render(ramps, 7)
    residual = (decoded.astype(int) - ramps) @ [2126, 7152, 722]
    tone = np.abs(residual.reshape(106, 2, 256, 2).mean(axis=(1, 3))).mean() / 10000
    print("SCREEN 7 aligned 2x2 tone error", tone)
    if score < 14 or errors["loss"] > 30 or errors["dark_mae"] > 4 or tone > 3.62:
        raise AssertionError("SCREEN 7 lost ramp contrast or local tone")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
