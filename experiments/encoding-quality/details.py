#!/usr/bin/env python3
"""Compare decoded native crops. Requires NumPy and Pillow. Run from repo root."""
import argparse
import csv
from pathlib import Path
import sys
import tempfile

import numpy as np
from PIL import Image

from bench import encode


def native(preview, height, width):
    """Invert the CLI's floor-based nearest-neighbor display scaling."""
    h, w = preview.shape[:2]
    if h < height or w < width:
        raise ValueError("Preview is smaller than the reference")
    rows = np.arange(height) * h
    cols = np.arange(width) * w
    result = preview[((rows + height - 1) // height)[:, None], (cols + width - 1) // width]
    # Reject a wrong target size or filtered preview instead of sampling it.
    if not np.array_equal(result[(np.arange(h) * height // h)[:, None], np.arange(w) * width // w],
                          preview):
        raise ValueError("Preview is not a nearest-neighbor copy of the requested size")
    return result


def metrics(source, decoded, baseline=None):
    """Errors in byte luma. Measure contrast in the source edge's direction."""
    if source.shape != decoded.shape:
        raise ValueError("Mismatched dimensions")
    # Fixed point keeps differences of exactly 20 on the strong side.
    weights = np.array([2126, 7152, 722])
    scale = 10000
    ref, out = source @ weights, decoded @ weights

    def gradients(a):
        return np.concatenate([np.diff(a, axis=i).ravel() for i in (0, 1)])

    diff = gradients(ref)
    delta = gradients(out) - diff
    edge = np.abs(diff) >= 20 * scale
    low = ref < 32 * scale
    dark = np.concatenate([(low[:-1] & low[1:]).ravel(), (low[:, :-1] & low[:, 1:]).ravel()])
    directed = delta[edge] * np.sign(diff[edge])
    outside = None
    if baseline is not None:
        if baseline.shape != source.shape:
            raise ValueError("Mismatched baseline dimensions")
        # Count each strong pair that got worse or crossed the target.
        # A lower mean can hide a single lost stroke or new halo.
        old = gradients(baseline @ weights)[edge] - diff[edge]
        new = delta[edge]
        outside = int(np.count_nonzero((new < np.minimum(old, 0)) |
                                       (new > np.maximum(old, 0))))

    def mean(values):
        return round(float(values.mean()) / scale, 5) if values.size else None

    residual = out - ref

    def tone(side):
        # Opposing errors cancel only inside the same complete, aligned box.
        h, w = (n // side for n in residual.shape)
        boxes = residual[:side * h, :side * w].reshape(h, side, w, side)
        return mean(abs(boxes.mean(axis=(1, 3))))

    # On either side of a strong edge, measure the next nearly flat
    # step. A return toward the opposite side can flag a one-pixel halo,
    # but dither noise also contributes. Subtract the source slope first.
    adjacent = []
    for axis in (0, 1):
        steps = np.diff(ref, axis=axis).swapaxes(axis, 1)
        error = np.diff(out, axis=axis).swapaxes(axis, 1) - steps
        for direction in (1, -1):
            along = steps[:, ::direction]
            strong, flat = along[:, :-1], along[:, 1:]
            mask = (np.abs(strong) >= 20 * scale) & (np.abs(flat) <= 2 * scale)
            # Reversing the scan negates both the slope and the error.
            adjacent.append(np.sign(strong[mask]) * error[:, ::direction][:, 1:][mask])
    adjacent = np.concatenate(adjacent)
    # Include the transition into a partial patch. Compare the slope
    # across each 4x4 boundary with the source, including flat areas.
    seams = np.concatenate([np.diff(residual, axis=i).swapaxes(i, 0)[3::4].ravel()
                            for i in (0, 1)])

    return dict(edges=int(edge.sum()), edge_mae=mean(abs(directed)),
                loss=mean(np.maximum(-directed, 0)), excess=mean(np.maximum(directed, 0)),
                adjacent_pairs=int(adjacent.size), adjacent_mae=mean(abs(adjacent)),
                edge_return=mean(np.maximum(-adjacent, 0)), seam_mae=mean(abs(seams)),
                gradient_mae=mean(abs(delta)), dark_pairs=int(dark.sum()),
                dark_mae=mean(abs(delta[dark])), block_mae=tone(8),
                rgb_mae=round(float(np.abs(source.astype(float) - decoded).mean()), 5),
                tone2=tone(2), tone4=tone(4), strong_steps_outside_interval=outside)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--inputs", type=Path, nargs="+", default=[
        Path("examples") / f"{name}.png" for name in ("asterix", "chuck29", "space3", "ramps")])
    parser.add_argument("--modes", nargs="+", default=["ham6", "ham8", "lores", "ehb"])
    parser.add_argument("--size", type=int, nargs=2, metavar=("WIDTH", "HEIGHT"), default=(224, 144))
    parser.add_argument("--layout", choices=("plain", "sliced", "strips"), default="sliced")
    parser.add_argument("--depth", type=int, choices=range(1, 9))
    parser.add_argument("--chipset", choices=("ocs", "aga"))
    parser.add_argument("--dither")
    parser.add_argument("--save", type=Path, help="Keep source, baseline and candidate PNGs")
    args = parser.parse_args()
    w, h = args.size
    if args.save:
        args.save.mkdir(parents=True, exist_ok=True)
    writer = None
    with tempfile.TemporaryDirectory() as tmp:
        for path in args.inputs:
            with Image.open(path) as image:
                x, y = (image.width - w) // 2, (image.height - h) // 2
                if min(x, y) < 0 or min(w, h) < 1:
                    parser.error(f"Invalid crop for {path}")
                crop = image.crop((x, y, x + w, y + h)).convert("RGBA")
                if crop.getextrema()[3] != (255, 255):
                    parser.error(f"Nonopaque crop for {path}")
                source = crop.convert("RGB")
            # Use the same lossless input for both CLIs and the reference,
            # including when the original image used a lossy codec.
            input_png = Path(tmp) / "source.png"
            source.save(input_png)
            if args.save:
                source.save(args.save / f"{path.name}-source.png")
            for mode in args.modes:
                flags = ["--mode", mode, "--no-scale"]
                if args.layout != "plain":
                    flags.append("--" + args.layout)
                if args.dither:
                    flags.extend(["--dither", args.dither])
                if args.depth:
                    flags.extend(["--depth", str(args.depth)])
                if args.chipset:
                    flags.extend(["--chipset", args.chipset])
                label = mode
                if args.chipset:
                    label += "-" + args.chipset
                if args.depth:
                    label += f"-d{args.depth}"
                baseline = None
                for key in ("baseline", "candidate"):
                    out = Path(tmp) / f"{key}.png"
                    result = encode(getattr(args, key).resolve(), input_png, out, flags)
                    with Image.open(out) as preview:
                        decoded = native(np.array(preview.convert("RGB")), h, w)
                    if args.save:
                        Image.fromarray(decoded).save(args.save / f"{path.name}-{label}-{key}.png")
                    row = dict(image=path.name, mode=mode, layout=args.layout, dither=args.dither,
                               chipset=args.chipset, depth=args.depth,
                               width=w, height=h, build=key, s2=result["s2"],
                               **metrics(np.array(source), decoded, baseline))
                    if key == "baseline":
                        baseline = decoded
                    if writer is None:
                        writer = csv.DictWriter(sys.stdout, fieldnames=row.keys(), lineterminator="\n")
                        writer.writeheader()
                    writer.writerow(row)


if __name__ == "__main__":
    main()
