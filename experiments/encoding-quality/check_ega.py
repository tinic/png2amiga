"""Replay EGA planes and attribute bytes independently of the encoder."""
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from detail_fixture import fixture, region_contrast, region_errors
from details import metrics, native


SIZES = {"ega-320": (320, 200), "ega-640": (640, 200), "ega-hi": (640, 350)}
# The encoder's measured CGA display model in IRGB order.
IRGB = np.array([list(bytes.fromhex(code)) for code in (
    "000000 0000a6 00a600 00a6a6 a60000 a600a6 a66900 a6a6a6 "
    "4c4c4c 4c4cdd 4cdd4c 4cf3f3 dd4c4c f34cf3 f3f34c ffffff").split()], np.uint8)


def replay(data, mode, count=16):
    width, height = SIZES[mode]
    size = width * height // 2
    if len(data) != size + count:
        raise ValueError("Wrong EGA frame or attribute count")
    regs = np.frombuffer(data, np.uint8, offset=size)
    planes = np.unpackbits(np.frombuffer(data, np.uint8, count=size)).reshape(4, height, width)
    indices = planes[0] + 2 * planes[1] + 4 * planes[2] + 8 * planes[3]
    if mode == "ega-hi":
        if np.any(regs > 63):
            raise ValueError("EGA attribute exceeds six bits")
        primary = (regs[:, None] >> [2, 1, 0]) & 1
        secondary = (regs[:, None] >> [5, 4, 3]) & 1
        colors = (85 * (2 * primary + secondary)).astype(np.uint8)
    else:
        if np.any(regs & 0xe8):
            raise ValueError("Non-IRGB attribute at 200 lines")
        colors = IRGB[(regs & 7) + ((regs & 16) >> 1)]
    return colors, indices


def check(cli, api, mode, folder):
    width, height = SIZES[mode]
    source = folder / "input.png"
    raw, preview = folder / "frame.raw", folder / "preview.png"
    viewer, meta = folder / "frame.c", folder / "meta.json"

    def compare(image, flags, count=16, check_viewer=False):
        Image.fromarray(image).save(source)
        flags = ["--mode", mode, *flags]
        score = encode(cli, source, raw, flags)
        data = raw.read_bytes()
        colors, indices = replay(data, mode, count)
        decoded = colors[indices]
        encode(cli, source, preview, flags)
        with Image.open(preview) as im:
            np.testing.assert_array_equal(native(np.array(im.convert("RGB")), height, width), decoded)
        subprocess.run([api, "--apply-tuning", *flags, "--meta-out", meta, source, preview],
                       check=True)
        with Image.open(preview) as im:
            np.testing.assert_array_equal(np.array(im.convert("RGB")), decoded)
        # Automatic EGA Hi may remap unlocked slots in brightness order.
        if check_viewer:
            np.testing.assert_array_equal(json.loads(meta.read_text())["palette"], colors)
            encode(cli, source, viewer, flags)
            text = viewer.read_text()
            arrays = re.findall(r"_(?:plane[0-3]|palette)\[\d+\] = \{([^}]+)\}", text)
            payload = bytes(int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", "".join(arrays)))
            if payload != data + bytes(16 - count):
                raise AssertionError("Viewer and raw planes or registers differ")
        return score["s2"], colors, indices

    # Supply a short, unordered palette and override two positions.
    pal = folder / "palette.txt"
    pal.write_text("ffffff\n000000\n00a600\na60000\n0000a6\n")
    flags = ["--palette", pal, "--lock-index", "3", "f34cf3", "--pin-index-at", "3", "5", "6",
             "--reserve-range", "4", "a66900", "--dither", "none"]
    bars = np.broadcast_to(IRGB[np.arange(width) * 16 // width], (height, width, 3))
    _, colors, indices = compare(bars, flags, 5, True)
    expected = IRGB[[15, 0, 2, 13, 6]]
    if mode == "ega-hi":
        expected = ((expected.astype(int) + 42) // 85) * 85
    np.testing.assert_array_equal(colors, expected)
    if indices[6, 5] != 3 or 4 in indices:
        raise AssertionError("Pin or reserve not respected")

    if mode != "ega-hi":
        _, colors, indices = compare(bars, ["--dither", "none"], check_viewer=True)
        np.testing.assert_array_equal(colors, IRGB)
        np.testing.assert_array_equal(colors[indices], bars)
        _, colors, indices = compare(bars, ["--lock-index", "6", "f34cf3",
                                            "--pin-index-at", "6", "5", "6",
                                            "--reserve-range", "15", "000000",
                                            "--dither", "none"], check_viewer=True)
        np.testing.assert_array_equal(colors[6], IRGB[13])
        if indices[6, 5] != 6 or 15 in indices:
            raise AssertionError("Incorrect fixed IRGB pin or reserve")
        return

    ramp = (np.arange(16)[:, None] * [16, 35, 53] + [12, 7, 1]).astype(np.uint8)
    flags = ["--dither", "none"]
    for i, color in enumerate(ramp):
        flags.extend(["--lock-index", str(i), color.tobytes().hex()])
    _, colors, _ = compare(np.broadcast_to(ramp[np.arange(width) // 40], bars.shape),
                           flags, check_viewer=True)
    np.testing.assert_array_equal(colors, ((ramp.astype(int) + 42) // 85) * 85)

    image = np.pad(fixture(), ((0, height - 144), (0, width - 224), (0, 0)), mode="reflect")
    score, colors, indices = compare(image, [])
    decoded = colors[indices]
    errors = metrics(image, decoded)
    regions = region_errors(decoded[:144, :224])
    checker = region_contrast(decoded[:144, :224])["dark_checker"]
    print(mode, score, errors, regions, checker)
    # Before the search, S2 was -24.91 and strong-edge MAE was 31.01.
    # The first trial gained S2 but raised dark checker error to 16.15.
    if (score < -15 or errors["edge_mae"] > 28 or errors["dark_mae"] > 16 or
            errors["edge_return"] > 10 or regions["dark_checker"] > 12 or
            regions["digits"] > 24 or checker["flat_fraction"] > 0.65 or
            checker["decoded"] < 0.5 * checker["source"]):
        raise AssertionError("Lost EGA detail or score")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), sys.argv[3], Path(tmp))
