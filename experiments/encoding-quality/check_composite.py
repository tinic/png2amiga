"""Replay mode 06 banks and foreground through the project's NTSC decoder."""
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode
from check_cga import viewer_data
from detail_fixture import fixture, region_contrast, region_errors
from details import metrics, native


def check(cli, api, folder, image, card, *extra):
    source, preview = folder / "source.png", folder / "preview.png"
    raw, viewer = folder / "frame.raw", folder / "frame.c"
    api_png, api_raw, api_c = folder / "api.png", folder / "api.raw", folder / "api.c"
    replay = folder / "replay.png"
    Image.fromarray(image).save(source)
    flags = ["--mode", "cga-composite-hires", "--cga-composite-card", card, *extra]
    score = encode(cli, source, preview, flags)["s2"]
    encode(cli, source, raw, flags)
    encode(cli, source, viewer, flags)
    subprocess.run([api, "--apply-tuning", *flags, "--raw-out", api_raw,
                    "--viewer-out", api_c, source, api_png], check=True)
    fg, banks = viewer_data(viewer)
    if not 1 <= fg <= 15 or any("outb(0x3D8, 0x1A)" not in f.read_text()
                               for f in (viewer, api_c)):
        raise AssertionError("Missing mode 06 color burst or foreground")
    if viewer_data(api_c) != (fg, banks) or raw.read_bytes() != banks or api_raw.read_bytes() != banks:
        raise AssertionError("CLI and API raw data or viewer registers disagree")
    if len(banks) != 16384 or any(banks[8000:8192] + banks[16192:]):
        raise AssertionError("Invalid CGA bank size or padding")
    subprocess.run([api, "--replay-cga-composite", card, str(fg), raw, replay], check=True)
    with Image.open(replay) as im:
        decoded = np.array(im.convert("RGB"))
    with Image.open(preview) as im:
        np.testing.assert_array_equal(native(np.array(im.convert("RGB")), 200, 640), decoded)
    with Image.open(api_png) as im:
        np.testing.assert_array_equal(np.array(im.convert("RGB")), decoded)
    errors = metrics(image, decoded)
    print(card, fg, score, errors)
    return score, errors, decoded


def main(cli, api, folder):
    image = np.tile(fixture(), (2, 3, 1))[:200, :640]
    for card in ("old", "new"):
        score, errors, decoded = check(cli, api, folder, image, card)
        regions = region_errors(decoded[:144, :224])
        contrast = region_contrast(decoded[:144, :224])
        print(regions)
        # Even two sweeps without a local tone penalty score only
        # -53.03 and -57.26 on the two cards.
        if (score < (-51 if card == "old" else -56) or errors["loss"] > 35 or errors["excess"] > 5
                or errors["edge_return"] > 9 or errors["dark_mae"] > 13
                or regions["digits"] > 25 or regions["horizontal"] > 20
                or regions["vertical"] > 25 or regions["checker"] > 29
                or regions["dark_vertical"] > 13 or regions["dark_digits"] > 13):
            raise AssertionError("Composite glyphs lost detail or gained fringes")
        # The lower-MAE fit without a polarity penalty merged every
        # dark horizontal stroke on the revised card.
        if (contrast["dark_horizontal"]["correct_fraction"] < 0.9
                or contrast["dark_digits"]["correct_fraction"] < 0.48
                or contrast["dark_checker"]["correct_fraction"] < 0.24):
            raise AssertionError("Composite diffusion flattened weak shadow patterns")

    examples = Path(__file__).resolve().parents[2] / "examples"
    with Image.open(examples / "space3.png") as im:
        space = np.repeat(np.array(im.convert("RGB")), 2, axis=1)
    score, errors, decoded = check(cli, api, folder, space, "old")
    if score < -58 or errors["edge_mae"] > 27 or errors["dark_mae"] > 9:
        raise AssertionError("Composite selection lost starfield detail")

    # Foreground 12 scored well but turned a cyan highlight pink.
    center = decoded[80:104, 208:272].mean(axis=(0, 1))
    if center[0] >= center[2]:
        raise AssertionError("Composite highlight lost its blue tint")

    with Image.open(examples / "asterix.png") as im:
        x, y = (im.width - 640) // 2, (im.height - 200) // 2
        crop = np.array(im.crop((x, y, x + 640, y + 200)).convert("RGB"))
    score, errors, _ = check(cli, api, folder, crop, "new")
    if score < -36 or errors["edge_mae"] > 31:
        raise AssertionError("Composite foreground search lost Asterix detail")

    oversized = folder / "oversized.png"
    Image.new("RGB", (641, 200)).save(oversized)
    result = subprocess.run([cli, oversized, folder / "oversized.raw", "--no-scale",
                             "--mode", "cga-composite-hires"], capture_output=True)
    if result.returncode <= 0 or b"640x200" not in result.stderr:
        raise AssertionError("Oversized mode 06 export was not rejected cleanly")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp))
