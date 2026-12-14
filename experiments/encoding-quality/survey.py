#!/usr/bin/env python3
"""Exercise the web mode inventory through native CLI and API rendering."""
import argparse
from pathlib import Path
import re
import subprocess
import sys


def cases():
    options = Path("web/src/lib/options.ts").read_text().split("const ALL_MODES:", 1)[1].split("\n]", 1)[0]
    modes = re.findall(r"\{ value: '([^']+)'", options)
    assert "ham8" in modes and "nibnib" in modes
    for mode in modes:
        # The free-size nibnib CLI keeps source dimensions, while the web
        # API defaults to 320 px. Match the requested geometry explicitly.
        size = ["--width", "128", "--height", "88"] if mode == "nibnib" else []
        yield ["--mode", mode, *size]
    for mode in modes[:modes.index("c64-multicolor")]:
        yield ["--mode", mode, "--sliced", "--height", "32"]
    for variant in [["--mode", "lores", "--dpf"], ["--mode", "hires", "--chipset", "aga", "--depth", "8"],
                    ["--mode", "lores", "--chipset", "aga", "--depth", "8"]]:
        for extra in [[], ["--sliced"]]:
            yield variant + ["--height", "32"] + extra
    for mode in [["ehb"], ["ham6"], ["lores", "--dpf"],
                 *[["lores", "--depth", str(n)] for n in range(1, 5)]]:
        yield ["--mode", *mode, "--strips", "--width", "320", "--height", "16", "--slice-changes", "1"]

    # Exercise both the new candidates and deliberate bypasses. The
    # --strips tests above use the default Floyd–Steinberg kernel.
    for mode in ("ham6", "ham8", "ehb", "lores"):
        for method in ("none", "opt-checker", "bayer4x4", "atkinson"):
            yield ["--mode", mode, "--width", "96", "--height", "48", "--sliced", "--dither", method]
    for mode in ("ham6", "ham8"):
        for extra in (["--ham-fast"], ["--ham-metric", "srgb-mse"], ["--dither-strength", "0"]):
            yield ["--mode", mode, "--width", "96", "--height", "48", "--sliced", *extra]
    for mode in ("gba-mode3", "gba-mode5"):
        for method in ("none", "bayer4x4", "atkinson"):
            yield ["--mode", mode, "--dither", method]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", default="examples/fantasy.png")
    parser.add_argument("--build", type=Path, default=Path("build"))
    args = parser.parse_args()
    failures = 0
    for count, flags in enumerate(cases(), 1):
        result = subprocess.run([sys.executable, "tools/check_api_equiv.py",
                                 "--cli", args.build / "png2amiga",
                                 "--api", args.build / "api_pipeline_smoke",
                                 "--in", args.image, "--", *flags], capture_output=True, text=True)
        if result.returncode:
            failures += 1
            print(result.stdout, result.stderr, sep="")
        print("FAIL" if result.returncode else "PASS", *flags, flush=True)
    print(f"{count - failures}/{count} paths matched")
    sys.exit(bool(failures))
