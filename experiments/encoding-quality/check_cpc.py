"""Check two-ink CPC Plus detail using the exported screen and ASIC palette."""
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from detail_fixture import fixture, region_contrast, region_errors
from details import metrics

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from check_sms_cpc_roundtrip import decode_cpc


def check(cli, api, folder):
    mode = "cpc-plus-mode2"
    source = np.tile(fixture(), (2, 3, 1))[:200, :640]
    path = folder / "digits.png"
    raw = folder / "screen.bin"
    Image.fromarray(source).save(path)
    score = encode(cli, path, raw, ["--mode", mode, "--no-scale"])
    screen, palette = raw.read_bytes(), raw.with_suffix(".pal").read_bytes()
    if len(palette) != 4 or max(palette[1::2]) > 15:
        raise AssertionError("Expected two little-endian 0x0GRB words")
    decoded = np.array(decode_cpc(mode, screen, palette))
    errors = metrics(source, decoded)
    crop = decoded[:144, :224]
    regions = region_errors(crop)
    strokes = region_contrast(crop)
    print(mode, score, errors, regions, strokes)
    # The original pattern scored -55.67 with 82.61 edge error,
    # 29.81 loss, 52.80 excess and 68.81 checker error.
    if (score["s2"] < -52.5 or errors["edge_mae"] > 78 or errors["loss"] > 29
            or errors["excess"] > 51 or errors["edge_return"] > 27.5
            or errors["dark_mae"] > 2.7 or errors["block_mae"] > 6.7
            or regions["digits"] > 55 or regions["horizontal"] > 55
            or regions["vertical"] > 60 or regions["checker"] > 64):
        raise AssertionError("Two-ink diffusion lost stroke detail")

    # Smoothing can lower error by flattening a stroke. Check direction too.
    if (strokes["digits"]["reversed_fraction"] > 0.045
            or strokes["digits"]["correct_fraction"] < 0.28
            or strokes["vertical"]["correct_fraction"] < 0.30
            or strokes["checker"]["correct_fraction"] < 0.30):
        raise AssertionError("Two-ink pattern flattened or inverted too many strokes")

    preview = folder / "api.png"
    api_raw, api_pal = folder / "api.raw", folder / "api.pal"
    subprocess.run([api, "--apply-tuning", "--mode", mode, "--raw-out", api_raw,
                    "--pal-out", api_pal, path, preview], check=True)
    if api_raw.read_bytes() != screen or api_pal.read_bytes() != palette:
        raise AssertionError("CLI and API CPC Plus exports differ")
    with Image.open(preview) as image:
        np.testing.assert_array_equal(decoded, np.array(image.convert("RGB")))

    # Fill the screen with the 48 dark rows so both inks can represent
    # shadows. Previously 18.12 S2, with 87% of digit transitions flat.
    shadow = np.tile(fixture()[96:], (5, 3, 1))[:200, :640]
    Image.fromarray(shadow).save(path)
    score = encode(cli, path, raw, ["--mode", mode, "--no-scale"])
    decoded = np.array(decode_cpc(mode, raw.read_bytes(), raw.with_suffix(".pal").read_bytes()))
    errors = metrics(shadow, decoded)
    # Restore the original coordinates for the fixture's region masks.
    crop = fixture()
    crop[96:] = decoded[:48, :224]
    strokes = region_contrast(crop)
    if (score["s2"] < 27 or errors["dark_mae"] > 4.45 or errors["block_mae"] > 1.9
            or strokes["dark_digits"]["correct_fraction"] < 0.18
            or strokes["dark_horizontal"]["correct_fraction"] < 0.42
            or strokes["dark_checker"]["correct_fraction"] < 0.30):
        raise AssertionError("Two-ink diffusion lost near-black detail")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
