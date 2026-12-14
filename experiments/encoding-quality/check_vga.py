"""Compare the native VGA preview with a replay of exported VRAM and DAC bytes."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from detail_fixture import fixture
from details import metrics, native


SIZES = {"vga-10h": (640, 350), "vga-12h": (640, 480), "vga-13h": (320, 200)}


def replay(data, mode):
    width, height = SIZES[mode]
    chunky = mode == "vga-13h"
    size = width * height if chunky else width * height // 2
    if len(data) != size + 3 * (256 if chunky else 16):
        raise ValueError("Wrong VGA frame or palette length")
    dac = np.frombuffer(data, dtype=np.uint8, offset=size).reshape(-1, 3)
    if np.any(dac > 63):
        raise ValueError("VGA DAC channel exceeds six bits")
    palette = (dac << 2) | (dac >> 4)
    pixels = np.frombuffer(data, dtype=np.uint8, count=size)
    if chunky:
        return palette[pixels.reshape(height, width)]
    # Each plane is contiguous, with the leftmost pixel in the high bit.
    planes = np.unpackbits(pixels).reshape(4, height, width)
    return palette[planes[0] + 2 * planes[1] + 4 * planes[2] + 8 * planes[3]]


def check_dac(cli, api, mode, folder):
    """Lock a color ramp and reserve one different color outside the image."""
    width, height = SIZES[mode]
    size = 256 if mode == "vga-13h" else 16
    count = min(64, size - 1)
    levels = np.arange(count)
    dac = np.stack((levels, 63 - levels, (levels * 11 + 1) % 64), axis=-1)
    colors = (4 * dac + dac // 16).astype(np.uint8)
    source = np.broadcast_to(colors[np.arange(width) % count], (height, width, 3))
    path = folder / "ramp.png"
    output = path.with_suffix(".raw")
    Image.fromarray(source).save(path)
    flags = ["--mode", mode, "--no-scale", "--dither", "none",
             "--reserve-range", str(size - 1), "0c799a"]
    for index, rgb in enumerate(colors):
        flags.extend(["--lock-index", str(index), rgb.tobytes().hex()])
    encode(cli, path, output, flags)
    data = output.read_bytes()
    registers = np.frombuffer(data[-3 * size:], dtype=np.uint8).reshape(-1, 3)
    np.testing.assert_array_equal(registers[:count], dac)
    np.testing.assert_array_equal(registers[-1], [3, 30, 38])
    np.testing.assert_array_equal(replay(data, mode), source)
    if mode == "vga-13h":
        # A pin to a locked slot must redirect exactly one pixel even
        # on the separate automatic chunky path.
        preview = folder / "pinned.png"
        raw = folder / "pinned.raw"
        flags.remove("--no-scale")
        subprocess.run([api, "--apply-tuning", *flags, "--raw-out", raw, "--pin-index-at",
                        "12", "10", "9", path, preview], check=True)
        expected = bytearray(data[:width * height])
        expected[9 * width + 10] = 12
        if raw.read_bytes() != expected:
            raise AssertionError("Automatic Mode 13h pin changed the wrong pixels")


def check_supplied(cli, api, mode, folder, source):
    # Interleave intensities to expose any accidental palette sorting.
    path = folder / "palette.txt"
    path.write_text("0c799a\nffffff\n000000\ne85272\n162641\n")
    flags = ["--mode", mode, "--palette", path, "--lock-index", "3", "4d3052",
             "--reserve-range", "4", "123456", "--pin-index-at", "3", "5", "6"]
    output = folder / "fixed.raw"
    encode(cli, source, output, flags)
    data = output.read_bytes()
    preview = folder / "fixed.png"
    raw = folder / "api.raw"
    meta = folder / "api.json"
    subprocess.run([api, "--apply-tuning", *flags, "--raw-out", raw, "--meta-out", meta,
                    source, preview], check=True)
    width, height = SIZES[mode]
    size = 256 if mode == "vga-13h" else 16
    # Raw files with supplied palettes store only the requested entries.
    dac = np.frombuffer(data[-15:], dtype=np.uint8).reshape(5, 3)
    np.testing.assert_array_equal(dac, [[3, 30, 38], [63, 63, 63], [0, 0, 0],
                                       [19, 12, 20], [4, 13, 21]])
    np.testing.assert_array_equal(json.loads(meta.read_text())["palette"], (dac << 2) | (dac >> 4))
    decoded = replay(data + bytes(3 * (size - 5)), mode)
    with Image.open(preview) as image:
        np.testing.assert_array_equal(decoded, np.array(image.convert("RGB")))
    if mode == "vga-13h":
        indices = raw.read_bytes()
        if indices != data[:width * height] or indices[6 * width + 5] != 3 or 4 in indices:
            raise AssertionError("Incorrect chunky indices, pin or reserve")


def check(cli, api, mode):
    width, height = SIZES[mode]
    source = np.pad(fixture(), ((0, height - 144), (0, width - 224), (0, 0)), mode="reflect")
    with tempfile.TemporaryDirectory() as tmp:
        check_dac(cli, api, mode, Path(tmp))
        path = Path(tmp) / "source.png"
        preview = Path(tmp) / "preview.png"
        output = path.with_suffix(".raw")
        Image.fromarray(source).save(path)
        check_supplied(cli, api, mode, Path(tmp), path)
        flags = ["--mode", mode, "--no-scale"]
        if mode == "vga-13h":
            # Only 57 slots were used on this native ramp before refilling.
            ramps = Path(__file__).resolve().parents[2] / "examples" / "ramps.png"
            ramp_score = encode(cli, ramps, output, flags)
            ramp = replay(output.read_bytes(), mode)
            with Image.open(ramps) as image:
                detail = metrics(np.array(image.convert("RGB")), ramp)
            if ramp_score["s2"] < 88 or detail["edge_mae"] != 0 or detail["dark_mae"] > 0.2:
                raise AssertionError(f"VGA refill regressed: {ramp_score}, {detail}")
        score = encode(cli, path, output, flags)
        decoded = replay(output.read_bytes(), mode)
        encode(cli, path, preview, flags)
        with Image.open(preview) as image:
            expected = native(np.array(image.convert("RGB")), height, width)
    errors = metrics(source, decoded)
    print(mode, score, errors)
    np.testing.assert_array_equal(decoded, expected)
    # Hardware replay before the search scored 54.90, 61.45 and 86.14.
    limits = {"vga-10h": (55.1, 8.15, 3.92), "vga-12h": (61.5, 8.74, 4.11),
              "vga-13h": (86.4, 3.6, 1.77)}
    floor, edge, dark = limits[mode]
    if score["s2"] < floor or errors["edge_mae"] > edge or errors["dark_mae"] > dark:
        raise AssertionError(f"{mode} lost score or detail")


if __name__ == "__main__":
    check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), sys.argv[3])
