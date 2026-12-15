"""Replay CGA 320 bank data and the hardware palette byte independently."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from check_ega import IRGB
from detail_fixture import fixture, region_contrast, region_errors
from details import metrics, native


def viewer_data(path):
    text = path.read_text()
    control = int(re.search(r"outb\(0x3D9, 0x([0-9A-Fa-f]{2})\)", text)[1], 16)
    array = re.search(r"_data\[16384\] = \{([^}]+)\}", text)[1]
    return control, bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", array))


def replay(control, data):
    if not 0 <= control < 64 or len(data) != 16384:
        raise ValueError("Invalid CGA control byte or bank size")
    # The two 8 KiB banks hold even and odd lines. Ignore trailing padding.
    banks = np.frombuffer(data, np.uint8).reshape(2, 8192)
    rows = banks[:, :8000].reshape(2, 100, 80).transpose(1, 0, 2)
    dots = (rows.reshape(200, 80, 1) >> [6, 4, 2, 0]) & 3
    inks = ((2, 4, 6), (10, 12, 14), (3, 5, 7), (11, 13, 15))
    return IRGB[[control & 15, *inks[control >> 4]]][dots.reshape(200, 320)]


def check(cli, api, folder):
    source, preview = folder / "input.png", folder / "output.png"
    raw, viewer = folder / "frame.raw", folder / "frame.c"

    def compare(image, *extra, control=None):
        Image.fromarray(image).save(source)
        flags = ["--mode", "cga-320", *extra]
        score = encode(cli, source, raw, flags)["s2"]
        encode(cli, source, viewer, flags)
        ctrl, data = viewer_data(viewer)
        if data != raw.read_bytes() or (control is not None and ctrl != control):
            raise AssertionError("CLI viewer disagrees with raw banks or requested palette")
        decoded = replay(ctrl, data)
        encode(cli, source, preview, flags)
        with Image.open(preview) as im:
            np.testing.assert_array_equal(native(np.array(im.convert("RGB")), 200, 320), decoded)
        if control is None:
            subprocess.run([api, "--apply-tuning", *flags, "--viewer-out", viewer,
                            source, preview], check=True)
            if viewer_data(viewer) != (ctrl, data):
                raise AssertionError("API viewer changed the control byte or packed indices")
            with Image.open(preview) as im:
                np.testing.assert_array_equal(np.array(im.convert("RGB")), decoded)
        return score, decoded

    # Distinguish bank order, leftmost bit pair, intensity and nonblack slot 0.
    expected = bytes([0x1b] * 8000 + [0] * 192 + [0xe4] * 8000 + [0] * 192)
    for variant, name in enumerate(("0-low", "0-high", "1-low", "1-high")):
        ctrl = variant * 16 + 1
        bars = replay(ctrl, expected)
        _, decoded = compare(bars, "--cga-palette", name, "--cga-bg", "1", control=ctrl)
        np.testing.assert_array_equal(decoded, bars)

    image = np.tile(fixture(), (2, 2, 1))[:200, :320]
    score, decoded = compare(image)
    errors = metrics(image, decoded)
    regions = region_errors(decoded[:144, :224])
    contrast = region_contrast(decoded[:144, :224])
    print(score, errors, regions, contrast)
    # Choosing solely by S2 raises contrast excess to 56.63 and
    # return to 38.57 on the repeated glyphs.
    if (score < -64.4 or errors["excess"] > 26 or errors["edge_return"] > 19
            or errors["dark_mae"] > 18.3 or regions["vertical"] > 39.5
            or contrast["checker"]["correct_fraction"] < 0.375):
        raise AssertionError("CGA diffusion lost strokes or increased ringing")

    # Nearest OKLab picked 1-low, with 96.43 edge MAE and 21.37 block
    # error. The alternative 0-high needs different diffusion as well.
    examples = Path(__file__).resolve().parents[2] / "examples"
    with Image.open(examples / "ramps.png") as im:
        ramps = np.array(im.convert("RGB"))
    score, decoded = compare(ramps)
    errors = metrics(ramps, decoded)
    print(score, errors)
    if (score < -64.28 or errors["edge_mae"] > 30 or errors["loss"] > 2
            or errors["dark_mae"] > 16 or errors["block_mae"] > 17):
        raise AssertionError("CGA palette selection lost ramp contrast or tone")

    # With the original palette, whole-frame diffusion alone tied at
    # -87.19. Check a win that requires the local pattern search.
    with Image.open(examples / "fantasy.png") as im:
        x, y = (im.width - 320) // 2, (im.height - 200) // 2
        crop = np.array(im.crop((x, y, x + 320, y + 200)).convert("RGB"))
    score, decoded = compare(crop)
    errors = metrics(crop, decoded)
    if (score < -86 or errors["edge_mae"] > 37.6 or errors["dark_mae"] > 18.7
            or errors["edge_return"] > 11.8):
        raise AssertionError("CGA diffusion lost shadow or edge detail on fantasy")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
