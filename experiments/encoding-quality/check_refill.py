"""Check high-color detail and GBA palette constraints on exported pixels."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from detail_fixture import fixture, region_contrast, region_errors
from details import metrics, native

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from check_gba_replay import unpack


def check_aga(cli, folder):
    source = fixture()
    path = folder / "digits.png"
    preview = folder / "aga.png"
    Image.fromarray(source).save(path)

    def render(depth):
        score = encode(cli, path, preview, ["--mode", "lores", "--chipset", "aga",
                                            "--depth", str(depth), "--no-scale"])
        with Image.open(preview) as image:
            decoded = native(np.array(image.convert("RGB")), *source.shape[:2])
        return score, metrics(source, decoded), region_errors(decoded), decoded

    score, errors, regions, _ = render(8)
    print("AGA", score, errors, regions)
    # Previously 93.83 S2, 1.34 edge error, 0.43 dark error and 0.49 on dark digits.
    if (score["s2"] < 94.2 or errors["edge_mae"] > 1.15 or errors["dark_mae"] > 0.2
            or errors["edge_return"] > 0.24 or regions["dark_digits"] > 0.2 or regions["checker"] > 1.2):
        raise AssertionError("AGA spare colors lost fine detail")

    # At 64 colors the previous fit scored 88.22. Without the shadow
    # guard, nested selection flattened 11.66% of dark vertical steps
    # and 9.74% of the dark checker despite lowering overall step error.
    score, errors, regions, decoded = render(6)
    contrast = region_contrast(decoded)
    print("AGA 64", score, errors, regions, contrast)
    # Before directional diffusion, return was 0.431 and digit error
    # 2.142. Also check the faint vertical lines for contrast loss.
    vertical = contrast["dark_vertical"]
    # The shadow-preserving fit resolves more faint vertical strokes.
    # Require the lower dark error as well as the correct step direction.
    shadows = errors["dark_mae"] <= 1.12 and vertical["correct_fraction"] >= 0.94
    if (score["s2"] < 88.3 or errors["edge_return"] > (0.45 if shadows else 0.42)
            or errors["dark_mae"] > 1.32 or errors["edge_mae"] > 2.76
            or regions["digits"] > (2.15 if shadows else 2.13)
            or regions["checker"] > (2.53 if shadows else 2.45)
            or errors["loss"] > (1.15 if shadows else 1.1)
            or contrast["dark_digits"]["correct_fraction"] < 0.963
            or vertical["correct_fraction"] < 0.888 or vertical["decoded"] < 5.0
            or contrast["dark_checker"]["correct_fraction"] < 0.91):
        raise AssertionError("AGA diffusion lost stroke direction or edge detail")


def check_gba(cli, api, folder):
    source = np.pad(fixture(), ((0, 16), (0, 16), (0, 0)), mode="reflect")
    path = folder / "gba.png"
    raw = folder / "gba.raw"
    Image.fromarray(source).save(path)
    flags = ["--mode", "gba-mode4"]
    score = encode(cli, path, raw, [*flags, "--no-scale"])
    palette = np.array(unpack(raw.with_suffix(".pal").read_bytes()), dtype=np.uint8)
    indices = np.fromfile(raw, dtype=np.uint8).reshape(160, 240)
    if palette.shape != (256, 3) or palette[0].any():
        raise AssertionError("Expected 256 BGR555 words with black at zero")
    decoded = palette[indices]
    errors = metrics(source, decoded)
    regions = region_errors(decoded[:144, :224])
    print("GBA", score, errors, regions)
    # Before refilling, 70 indices in use, 81.23 S2 and 3.51 edge error.
    if (score["s2"] < 83 or errors["edge_mae"] > 2 or errors["dark_mae"] > 3.06
            or errors["edge_return"] > 0.68 or regions["digits"] > 1.7 or regions["checker"] > 1.8):
        raise AssertionError("GBA spare colors lost fine detail")

    supplied = folder / "fixed.txt"
    supplied.write_text("000000\nff0000\n00ff00\n0000ff\nffffff\n")
    flags += ["--palette", supplied, "--reserve-range", "4", "0c799a",
              "--lock-index", "3", "ff00ff", "--pin-index-at", "3", "9", "12"]
    encode(cli, path, raw, flags)
    words = unpack(raw.with_suffix(".pal").read_bytes())
    expected = [(0, 0, 0), (255, 0, 0), (0, 255, 0), (255, 0, 255), (8, 123, 156)]
    if len(words) != 256 or words[:5] != expected:
        raise AssertionError("Incorrect supplied colors, lock or reserve")
    data = raw.read_bytes()
    if 4 in data or data[12 * 240 + 9] != 3:
        raise AssertionError("Invalid reserve or pin in GBA indices")
    meta = folder / "api.json"
    api_raw = folder / "api.raw"
    subprocess.run([api, "--apply-tuning", *flags, "--meta-out", meta, "--raw-out", api_raw,
                    path, folder / "api.png"], check=True)
    np.testing.assert_array_equal(words, json.loads(meta.read_text())["palette"])
    if data != api_raw.read_bytes():
        raise AssertionError("CLI and API GBA indices differ")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check_aga(Path(sys.argv[1]).resolve(), Path(tmp))
        check_gba(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
