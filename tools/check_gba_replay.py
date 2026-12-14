#!/usr/bin/env python3
"""Decode little-endian GBA bitmaps and compare every pixel with the preview."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

from PIL import Image


def unpack(data):
    def expand(channel):
        channel &= 31
        return (channel << 3) | (channel >> 2)

    pixels = []
    for (word,) in struct.iter_unpack('<H', data):
        assert word < 0x8000
        pixels.append(tuple(expand(word >> shift) for shift in (0, 5, 10)))
    return pixels


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cli', required=True)
    parser.add_argument('--in', dest='source', required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        for mode in (3, 4, 5):
            stem = Path(directory) / f'gba-mode{mode}'
            size = (160, 128) if mode == 5 else (240, 160)
            for suffix in ('.raw', '.png'):
                subprocess.run([args.cli, '--mode', stem.name, args.source,
                                str(stem.with_suffix(suffix))], check=True, capture_output=True)
            data = stem.with_suffix('.raw').read_bytes()
            if mode == 4:
                colors = unpack(stem.with_suffix('.pal').read_bytes())
                assert len(colors) == 256
                pixels = [colors[index] for index in data]
            else:
                pixels = unpack(data)
            assert len(pixels) == size[0] * size[1]
            preview = Image.open(stem.with_suffix('.png')).convert('RGB')
            preview = preview.resize(size, Image.Resampling.NEAREST)
            assert bytes(c for rgb in pixels for c in rgb) == preview.tobytes(), stem.name
            print(f'PASS {stem.name} raw pixels match preview')


if __name__ == '__main__':
    main()
