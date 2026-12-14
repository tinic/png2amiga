#!/usr/bin/env python3
"""Compare two native builds on identical sources. Run from the repo root."""
import argparse
import json
from pathlib import Path
import re
import statistics
import subprocess
import tempfile
import time


def encode(exe, image, out, flags):
    start = time.perf_counter()
    run = subprocess.run([exe, image, out, *flags], capture_output=True, text=True, check=True)
    elapsed = time.perf_counter() - start
    score = re.findall(r"S2:\s*(-?\d+(?:\.\d+)?)", run.stdout)
    if not score or not out.stat().st_size:
        raise RuntimeError(f"Missing score or output for {image}")
    return {"s2": float(score[-1]), "seconds": round(elapsed, 4)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--inputs", type=Path, nargs="+", default=[Path("examples")])
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--flags", nargs=argparse.REMAINDER, default=["--mode", "ham6", "--width", "320"])
    args = parser.parse_args()
    paths = sorted({p for src in args.inputs for p in (src.iterdir() if src.is_dir() else [src])
                    if p.is_file() and p.suffix.lower() in (".png", ".jpg", ".jpeg", ".webp")})
    if not paths:
        parser.error("No input images found")
    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        for i, image in enumerate(paths):
            row = {"image": str(image)}
            for key in (("baseline", "candidate") if i % 2 == 0 else ("candidate", "baseline")):
                row[key] = encode(getattr(args, key).resolve(), image, Path(tmp) / f"{key}.png", args.flags)
            row["gain"] = round(row["candidate"]["s2"] - row["baseline"]["s2"], 2)
            rows.append(row)
            print(image, row["gain"], flush=True)
    gains = [r["gain"] for r in rows]
    summary = dict(count=len(rows), wins=sum(g > 0 for g in gains), losses=sum(g < 0 for g in gains),
                   mean_gain=round(statistics.mean(gains), 3), minimum_gain=min(gains),
                   median_seconds={key: statistics.median(r[key]["seconds"] for r in rows)
                                   for key in ("baseline", "candidate")})
    print(summary)
    args.out.write_text(json.dumps(dict(flags=args.flags, summary=summary, images=rows), indent=2) + "\n")


if __name__ == "__main__":
    main()
