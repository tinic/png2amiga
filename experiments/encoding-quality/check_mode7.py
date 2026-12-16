"""Check the detail of shared Mode 7 tiles from their exported bytes."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from detail_fixture import fixture, region_contrast, region_errors
from details import metrics

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from check_snes_decode import decode


def check(cli, api, folder):
    # Repetition at different tile phases exercises both shared bytes
    # and seams. Keep the original fixture region for stroke comparisons.
    image = np.tile(fixture(), (2, 2, 1))[:224, :256]
    source = folder / "digits.png"
    Image.fromarray(image).save(source)
    for mode in ("256", "direct"):
        raw = folder / f"{mode}.bin"
        pal = raw.with_suffix(".pal") if mode == "256" else None
        preview = raw.with_suffix(".png")
        flags = ["--mode", f"snes-mode7-{mode}", "--dither", "floyd-steinberg"]
        subprocess.run([cli, source, raw, *flags, "--no-scale"], check=True)
        data = raw.read_bytes()
        tilemap = np.frombuffer(data, np.uint8, count=16384).reshape(128, 128)
        if tilemap.max() >= (len(data) - 16384) // 64:
            raise AssertionError("Reference outside the exported tile set")
        # Direct used to leave 100 entries unreferenced on this fixture.
        if len(np.unique(tilemap[:28, :32])) < 240:
            raise AssertionError("Mode 7 left too many shared strokes unspecialized")
        if tilemap[28:].any() or tilemap[:, 32:].any():
            raise AssertionError("Changed a cell outside the visible 32x28 map")
        if pal and (pal.stat().st_size != 512 or np.any(np.fromfile(pal, "<u2") >= 32768)):
            raise AssertionError("Invalid BGR555 palette")
        decoded = decode(raw, pal)
        subprocess.run([api, "--apply-tuning", *flags, source, preview], check=True)
        with Image.open(preview) as im:
            np.testing.assert_array_equal(decoded, np.array(im.convert("RGB")))

        text = subprocess.check_output([cli, "--score-vs", source, preview], text=True)
        score = float(re.search(r"S2:\s*(-?\d+(?:\.\d+)?)", text)[1])
        errors = metrics(image, decoded)
        crop = decoded[:144, :224]
        strokes = region_errors(crop)
        dark = region_contrast(crop)["dark_digits"]
        print(mode, score, errors, strokes, dark)
        # Before refinement the scores were 70.73 and 17.82. Check
        # individual stroke groups in addition to whole-image averages.
        if mode == "256":
            # Some fits spend more shared tiles on the checker pattern.
            # Accept fewer dark digit steps only with a stronger checker
            # and full-frame score, and keep reversals bounded.
            fine_checker = (score >= 71.9 and strokes["checker"] <= 2.5
                            and dark["reversed_fraction"] < 0.11)
            if (score < 70.74 or errors["edge_mae"] > 3.15 or errors["edge_return"] > (1.31 if fine_checker else 1.29)
                    or strokes["vertical"] > (2.45 if fine_checker else 2.32) or strokes["checker"] > 2.88
                    or dark["correct_fraction"] < (0.315 if fine_checker else 0.34)):
                raise AssertionError("Lost indexed stroke contrast")
        elif (score < 21 or errors["edge_mae"] > 15.6 or errors["edge_return"] > 6.4
              or errors["dark_mae"] > 11.2 or strokes["vertical"] > 15.4
              or dark["reversed_fraction"] > 0.225):
            raise AssertionError("Lost Direct Color shadow detail")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
