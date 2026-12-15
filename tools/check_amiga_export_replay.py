#!/usr/bin/env python3
"""Independently decode ILBM bitplanes and PCHG changes against the PNG preview."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile
from PIL import Image


def replay(stem, dpf, ham=False, ehb=False, monochrome=False, aga_depth=None):
    data = stem.with_suffix('.iff').read_bytes()
    chunks = {}
    pos = 12
    while pos < len(data):
        name = data[pos:pos + 4]
        size = int.from_bytes(data[pos + 4:pos + 8], 'big')
        chunks[name] = data[pos + 8:pos + 8 + size]
        pos += 8 + size + (size & 1)
    header = chunks[b'BMHD']
    width, height = struct.unpack('>HH', header[:4])
    depth, compression = header[8], header[10]
    bpr = ((width + 15) // 16) * 2
    cmap = chunks[b'CMAP']
    palette = [tuple(cmap[i:i + 3]) for i in range(0, len(cmap), 3)]
    if ham:
        assert depth in (6, 8) and len(palette) == 1 << (depth - 2)
        assert int.from_bytes(chunks[b'CAMG'], 'big') & 0x800
        if depth == 6:
            assert all(c % 17 == 0 for rgb in palette for c in rgb)
    if aga_depth:
        assert depth == aga_depth and len(palette) == 1 << depth
        assert not (int.from_bytes(chunks[b'CAMG'], 'big') & 0x80)
    if monochrome:
        assert depth == 1 and palette == [(0, 0, 0), (255, 255, 255)]
    if ehb:
        assert depth == 6 and len(palette) == 32
        assert int.from_bytes(chunks[b'CAMG'], 'big') & 0x80
        assert all(c % 17 == 0 for rgb in palette for c in rgb)
    changes = chunks.get(b'PCHG', b'')
    flags = int.from_bytes(changes[2:4], 'big') if changes else 0
    mask = changes[20:20 + 4 * ((height + 31) // 32)] if changes else b''
    offset = 20 + len(mask)
    body, cursor = chunks[b'BODY'], 0
    pixels = []
    for y in range(height):
        if mask and mask[y // 8] & (128 >> (y % 8)):
            if flags == 1:
                low, high = changes[offset:offset + 2]
                offset += 2
                for base, count in ((0, low), (16, high)):
                    for _ in range(count):
                        value = int.from_bytes(changes[offset:offset + 2], 'big')
                        offset += 2
                        palette[base + (value >> 12)] = tuple(
                            ((value >> shift) & 15) * 17 for shift in (8, 4, 0))
            else:
                assert flags == 2
                count = int.from_bytes(changes[offset:offset + 2], 'big')
                offset += 2
                for _ in range(count):
                    reg, alpha, red, blue, green = struct.unpack(
                        '>HBBBB', changes[offset:offset + 6])
                    offset += 6
                    palette[reg] = (red, green, blue)
        # Derive the second bank from the current row's DAC values, after PCHG.
        if ehb:
            palette[32:] = [tuple((c // 17 >> 1) * 17 for c in rgb) for rgb in palette[:32]]
        rows = []
        for _ in range(depth):
            row = bytearray()
            while len(row) < bpr:
                if compression == 0:
                    row.extend(body[cursor:cursor + bpr])
                    cursor += bpr
                    break
                assert compression == 1
                count = body[cursor]
                cursor += 1
                if count < 128:
                    row.extend(body[cursor:cursor + count + 1])
                    cursor += count + 1
                elif count > 128:
                    row.extend([body[cursor]] * (257 - count))
                    cursor += 1
            assert len(row) == bpr
            rows.append(row)
        held = list(palette[0])
        for x in range(width):
            planes = rows[1::2] if dpf else rows
            index = sum(((row[x // 8] >> (7 - x % 8)) & 1) << i
                        for i, row in enumerate(planes))
            if dpf and index:
                index += 1 << (depth // 2)
            if ham:
                op, value = divmod(index, 1 << (depth - 2))
                if op == 0:
                    held = list(palette[value])
                else:
                    # MODIFY blue, red or green, retaining the other two.
                    held[(2, 0, 1)[op - 1]] = value * 17 if depth == 6 else (value << 2) | (value >> 4)
                pixels.append(tuple(held))
            else:
                pixels.append(palette[index])
    preview = Image.open(stem.with_suffix('.png')).convert('RGB')
    preview = preview.resize((width, height), Image.Resampling.NEAREST)
    expected = struct.iter_unpack('BBB', preview.tobytes())
    mismatches = sum(a != b for a, b in zip(pixels, expected))
    assert mismatches == 0, f'{mismatches}/{len(pixels)} pixels differ'
    return flags


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cli', required=True)
    parser.add_argument('--in', dest='source', required=True)
    parser.add_argument('--case', choices=('aga', 'aga64', 'aga128', 'aga256', 'ocs', 'ehb', 'ehb-sliced', 'lores', 'hires', 'mono',
                                           'dpf', 'dpf-sliced', 'ham6', 'ham6-best',
                                           'ham6-sliced', 'ham8', 'ham8-sliced'), required=True)
    args = parser.parse_args()
    dpf = args.case.startswith('dpf')
    ham = args.case.startswith('ham')
    flags = ['--mode', 'lores', '--width', '320', '--height', '16']
    aga_depth = {'aga64': 6, 'aga128': 7, 'aga256': 8}.get(args.case)
    plain = args.case in ('ehb', 'lores', 'hires', 'mono') or aga_depth is not None
    if plain:
        mode = 'lores' if args.case == 'mono' or aga_depth else args.case
        flags = ['--mode', mode, '--width', '160', '--height', '96']
        if aga_depth:
            flags += ['--chipset', 'aga', '--depth', str(aga_depth)]
        if args.case == 'mono':
            flags += ['--depth', '1']
        if args.case == 'lores':
            flags += ['--depth', '2']
        if args.case == 'hires':
            flags += ['--depth', '4', '--dither', 'atkinson']
    elif args.case == 'ehb-sliced':
        flags = ['--mode', 'ehb', '--sliced', '--width', '224', '--height', '48']
    elif ham:
        flags = ['--mode', args.case.split('-')[0], '--width', '97', '--height', '55']
        if args.case.endswith('-sliced'):
            flags += ['--sliced']
        if args.case == 'ham6-best':
            flags += ['--best']
    elif dpf:
        flags += ['--dpf', '--no-lock-color0']
        if args.case == 'dpf-sliced':
            flags += ['--sliced']
    else:
        flags += ['--chipset', args.case, '--depth', '5', '--sliced']
    with tempfile.TemporaryDirectory() as directory:
        stem = Path(directory) / 'image'
        for suffix in ('.iff', '.png'):
            subprocess.run([args.cli, *flags, args.source, str(stem.with_suffix(suffix))],
                           check=True, capture_output=True)
        precision = replay(stem, dpf, ham, args.case.startswith('ehb'), args.case == 'mono', aga_depth)
        if ham and args.case.endswith('-sliced'):
            assert precision == (2 if args.case.startswith('ham8') else 1)
        if plain:
            assert precision == 0
        elif not dpf and not ham:
            assert precision == (2 if args.case == 'aga' else 1)
    print(f'PASS: {args.case} exported pixels match preview')


if __name__ == '__main__':
    main()
