# png2amiga

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Web App](https://img.shields.io/badge/Try_it-png2amiga.app-brightgreen)](https://www.png2amiga.app)
[![GitHub](https://img.shields.io/github/stars/tinic/png2amiga?style=social)](https://github.com/tinic/png2amiga)
[![C++26](https://img.shields.io/badge/C%2B%2B-26-blue.svg)](https://en.cppreference.com/w/cpp/26)

**Open-source** PNG/JPEG/WebP → Commodore Amiga, Atari ST/STE,
IBM PC (CGA / EGA / VGA), Commodore 64, Sega Genesis, and SNES Mode 7
image converter. Supports OCS/AGA bitplane, HAM6/HAM8, EHB, and
**sliced-HAM (SHAM) via copper palettes** with perceptual OKLab color
matching. Writes IFF ILBM, Degas `.PI1`/`.PI2`/`.PI3`, C64 `.prg` /
`.koa` / `.hir`, Genesis SGDK headers, SNES tile/tilemap `.bin`, C
headers, raw bitplanes, and standalone AmigaOS viewer `.cpp` source.
The bundled `build-amiga.sh` wrapper runs the included
`m68k-amiga-elf-gcc` + `exe2adf` toolchain to turn the `.cpp` into a
runnable `.exe` and bootable `.adf`. DOS-mode `.c` output compiles
with `ia16-elf-gcc` into a 16-bit real-mode viewer.

**[Try it in your browser at png2amiga.app](https://www.png2amiga.app)** —
live preview via WebAssembly, server-side compile to Amiga executables.

[![png2amiga.app web interface](docs/screenshot.png)](https://www.png2amiga.app)

Aimed at retro-platform asset pipelines (Amiga / Atari / IBM PC
demoscene, hobby AmigaOS games, MS-DOS coding). All color operations
use [OKLab](https://bottosson.github.io/posts/oklab/) perceptual color
space. Sister project to [png2c64](https://github.com/tinic/png2c64).

## Features

**Amiga modes**: Lores / Hires (+ interlace), HAM6 (OCS) + HAM8 (AGA)
with hires and/or interlace variants, EHB. 1–8 bitplanes within
chipset limits. Optional **sliced palette** (per-line copper swaps —
the same technique behind [Sliced HAM / SHAM](https://en.wikipedia.org/wiki/Hold-And-Modify#Sliced_HAM),
in use since 1989) and **strip palette** (additional mid-line swaps in
the active scanline, used in demoscene productions like Desire's
*Shuffling Around the Christmas Tree*).

**Atari modes**: STF Low/Medium/Hi, STE Low/Medium/Hi (9-bit palette
on STF, 12-bit on STE; ST-Hi is hardware-locked monochrome). Degas
Elite `.PI1`/`.PI2`/`.PI3` output. Spectrum 512/4096 raster modes add
`.spu`, `.cpp`, and standalone Atari TOS `.exe`/`.prg` exports.

**ZX Spectrum**: 256×192, two colors per 8×8 cell with shared BRIGHT;
native `.scr` export.

**IBM PC modes**: CGA 320×200 / 640×200 / composite (NTSC artifact
colors), CGA text-mode glyph matching at 80x{200,100,50,25} and
40x{200,100} cell grids, EGA 320×200 / 640×200 (16 IRGB colors),
EGA 640×350 (16 of 64 colors), VGA Mode 13h (320×200, 256-color chunky),
Mode 10h (640×350, 16-color planar), Mode 12h (640×480, 16-color
planar). 16-bit DOS viewer `.c` output for `ia16-elf-gcc` compilation.

**Commodore 64**: VIC-II hires (320×200, 2 colors per 8×8 cell),
multicolor (160×200, 4 per 4×8), FLI / AFLI (per-row screen-RAM
swaps for more colors per cell), PETSCII (40×25 text-mode glyph
matching against the C64 character ROM), and custom-charset modes
(hires + multicolor) that build a per-image 256-glyph charset with
Hamming-distance pair merging when content overflows. Outputs
`.prg` / `.koa` / `.hir` for direct loading on real hardware.

**Sega Genesis / Mega Drive**: H32 (256×224) and H40 (320×224) with
optional Shadow/Highlight extension. 4 palette lines × 16 BGR333,
8×8 4bpp tiles + tilemap. SGDK `.h` / `.bin` output.

**SNES Mode 7**: 256-color BGR555-palette and 256-color Direct
Color (BBGGGRRR) variants. Affine-transformable 8bpp BG1, ≤256
unique 8×8 tiles via greedy distance-merging when content overflows.
`tools/snes-mode7-viewer/build.sh` turns a frame into a LoROM `.sfc`
for an emulator or a flash cart; set M7VOFS to -1 in your own code, or
the frame's top row is hidden.

**Game Boy Advance**: Mode 3 (240×160 16bpp BGR555 direct), Mode 4
(240×160 8bpp + 256-color BGR555 palette), and Mode 5 (160×128 16bpp
BGR555 direct). PNG preview + devkitARM/grit-style `.h` header +
raw `.bin` (Mode 4 also writes a companion `.pal`).

**Sega Master System / Game Gear**: VDP mode 4 (SMS 256×192 RGB222,
GG 160×144 RGB444). 8×8 4bpp tiles, two 16-color palettes, H/V-flip
tile dedup and merging down to the 448-tile VRAM budget. devkitSMS
`.h` / `.bin` output.

**Amstrad CPC / CPC Plus**: modes 0 / 1 / 2 (16 / 4 / 2 inks) from the
27-color firmware palette or the Plus 4096-color palette. 16 KB `&C000`
screen as `.bin` or AMSDOS `.scr`, companion `.pal`, and `.h`.

**Palette quantizers**: GPU-accelerated parallel-restart Lloyd
k-means in OKLab on Apple GPU (default for AGA / VGA when Xcode's
Metal toolchain is available; mean ΔS2 +2.6..+3.4 vs pngquant on
DIV2K-100+Kodak-24 across K=8..256), OCS brute-force (histogram +
k-means over all 4096 OCS colors), PNN agglomerative (Ward's
linkage in OKLab — default for HAM AGA), and median-cut + k-means
refinement in OKLab (CPU fallback when Metal isn't available).

**Dithering**: 71 methods.

- **Error Diffusion** (23) — Floyd–Steinberg, Sierra-Lite, Atkinson,
  Jarvis, Stucki, Gilbert, Riemersma, DBS (slow), Smooth; palette-aware
  planning: Optimal Checker, Optimal Line, Optimal Line-Checker,
  Optimal Row-Dot / Row-Dot Aligned / Row-Dot Checker (two colours at
  five fixed levels), Tri-tone, Knoll, Yliluoma 1 (exhaustive) and
  Yliluoma 2 (greedy + luma-weighted variant); structure-aware:
  Structure-FS,
  Contrast-FS, Zhou–Fang.
  Smooth plans a colour pair and a 1/16 coverage step per pixel on a
  Bayer layout, then refines against a blurred error at three scales
  with no scan direction. Gradients show almost no banding. Smooth
  applies to Amiga bitplane modes, including sliced and strips, but
  not HAM. With sliced or strips, a row whose palette loses a colour
  to a copper load can still show as a seam.
- **Bayer** (14) — Bayer 2×2 / 4×4 / 8×8 / 3×3 / 5×5 / 6×6 / 7×7,
  non-square Bayer 4×2 and 2×4, plus the matrices Aseprite (old
  4×4), libcaca (3×3 and 6×6), Pegasus 8×8 shipped, and
  Cranley–Patterson rotated Bayer.
- **Halftone** (4) — Halftone 8×8, Diagonal Newspaper, Spiral 5×5,
  Clustered Dot.
- **Hatching** (12) — horizontal Lines 2 / 4 / 8 + Line Checker,
  vertical VLines 2 / 4 / 8 + VLine Checker, Crosshatch, and Row-Dot
  (staggered), Row-Dot Aligned and Row-Dot Checker: five levels with
  25% and 75% as dotted alternating rows and 50% as alternating rows
  or a checkerboard.
- **Pattern** (8) — Checker, Wide 2×4, Tall 4×2, Hexagonal 8×8 and
  5×5, Radial, Quasicrystal, Truchet.
- **Noise** (10) — Blue Noise, Void & Cluster, Cluster Noise,
  Niklasson 16×16 Fractal, IGN and IGN-triangle, R2 and
  R2-triangle, Value Noise, White Noise.

**HAM encoding**: DP beam search with a triple-pixel refinement pass
(default on) that catches fringe-lag artifacts missed by the finite beam.
HAM6 keeps only the cheapest path to each distinct held RGB color before
pruning the beam, leaving room for colors that help encode later pixels.
This also applies to sliced and striped HAM6; AGA colors retain all 24 bits.
`--ham-fast` switches to the greedy encoder (~15× faster, ~0.04 dB
quality cost) for live preview or batch video processing.

**Output**: `.png` preview, `.iff` ILBM (Amiga), `.pi1`/`.pi2`/`.pi3`
Degas (Atari ST/STE), `.prg`/`.koa`/`.hir` (C64), `.bin` + `.h` (SNES
tile/tilemap, Genesis SGDK), `.h` C header, `.cpp` standalone viewer
source (Amiga) or `.c` (DOS, ia16-elf-gcc), `.raw` + `.pal` raw
bitplanes with palette. The `build-amiga.sh` helper compiles
`.cpp` → `.exe` → `.adf` via the bundled toolchain.

## Build

```bash
# Native CLI (requires GCC 15 for C++26)
cmake -B build -DCMAKE_C_COMPILER=gcc-15 -DCMAKE_CXX_COMPILER=g++-15 .
cmake --build build
ctest --test-dir build --output-on-failure

# WASM (requires Emscripten) — builds both the SIMD and scalar variants
emcmake cmake -B build-wasm -DCMAKE_BUILD_TYPE=Release .
cmake --build build-wasm --parallel

# Web frontend
cd web && npm install && npm run dev

# Production web bundle (writes to docs/)
./tools/build-web.sh
```

Pre-built Linux / macOS / Windows binaries are attached to each
[GitHub release](https://github.com/tinic/png2amiga/releases).

The x86-64 binaries need **AVX2** (Intel Haswell 2013+, AMD Zen 2017+).
On an older CPU, use `png2amiga-windows-x86_64-compat.exe` from the same
release — same features, somewhat slower. Building one on any platform:
`cmake -B build-compat -DPNG2AMIGA_BASELINE_SIMD=ON .`

## Usage

```bash
# Basic conversion
./build/png2amiga input.png output.iff
./build/png2amiga input.jpg output.png

# HAM8 on AGA (default — triple refinement, FS pre-dither, PNN palette)
./build/png2amiga --mode ham8 --chipset aga input.png output.iff

# HAM8 realtime / batch profile (greedy, ~15× faster)
./build/png2amiga --mode ham8 --chipset aga --ham-fast input.png output.png

# Sliced palette — per-line copper swaps (more colors per scanline).
./build/png2amiga --mode lores --depth 5 --sliced input.png output.iff
./build/png2amiga --mode ham6 --sliced input.png output.iff

# Strip palette — mid-line swaps inside the active scanline. OCS lores 1-4
# planes, DPF, EHB or HAM6.
# IFF has no chunk for mid-line MOVEs, so use .cpp (runnable AmigaOS viewer)
# or .h (data-only) instead.
./build/png2amiga --mode lores --depth 3 --sliced --strips input.png viewer.cpp
./build/png2amiga --mode lores --dpf --strips input.png viewer.cpp
./build/png2amiga --mode ehb --strips input.png data.h

# HAM6 + sliced palette, multi-restart search (~4-5× slower, +0.5 to +2 dB PSNR)
./build/png2amiga --mode ham6 --sliced --best input.png output.iff

# Generate a bootable Amiga floppy that displays the image
./build/png2amiga --mode ham6 input.png viewer.cpp
./build-amiga.sh viewer.cpp viewer.adf

# Launch in Amiberry (A1200 by default; install Amiberry separately)
./run-amiga.sh viewer.adf
./run-amiga.sh viewer.adf A500 ntsc

# Atari ST/STE
./build/png2amiga --mode stf-low input.png output.pi1
./build/png2amiga --mode ste-low input.png output.pi1

# IBM PC (CGA / EGA / VGA)
./build/png2amiga --mode vga-13h input.png output.png        # preview
./build/png2amiga --mode ega-320 input.png viewer.c          # 16-bit DOS viewer
./build/png2amiga --mode cga-320 --cga-palette p1-high \
    input.png output.png

# Commodore 64
./build/png2amiga --mode c64-multicolor input.png output.prg    # bootable .prg
./build/png2amiga --mode c64-petscii input.png output.png       # text-mode preview

# Sega Genesis (H40 + Shadow/Highlight, SGDK header)
./build/png2amiga --mode genesis-h40-sh input.png output.h

# SNES Mode 7 (256-color palette + tilemap + tile data)
./build/png2amiga --mode snes-mode7-256 input.png output.bin

# Game Boy Advance
./build/png2amiga --mode gba-mode3 input.png output.h          # 16bpp BGR555 bitmap header
./build/png2amiga --mode gba-mode4 input.png output.bin        # 8bpp indices + companion .pal
./build/png2amiga --mode gba-mode5 input.png output.png        # 160×128 preview

# nibnib (RGB565, 4 bits per pixel; the CLI keeps the source size)
./build/png2amiga --mode nibnib input.png output.nibnib

# Sega Master System / Game Gear
./build/png2amiga --mode sms-mode4 input.png output.h          # devkitSMS header
./build/png2amiga --mode gg-mode4 input.png output.bin         # tiles + tilemap + CRAM

# Amstrad CPC
./build/png2amiga --mode cpc-mode0 input.png output.scr        # AMSDOS .scr + companion .pal
./build/png2amiga --mode cpc-plus-mode1 input.png output.h     # screen + ASIC palette bytes
```

Run `./build/png2amiga --help` for the full flag reference.

## Amiga Modes

| Mode | Resolution | Max Depth | Colors | Notes |
|------|-----------|-----------|--------|-------|
| `lores` | 320px | OCS:5 AGA:8 | 2–256 | Square pixels |
| `lores-lace` | 320px | OCS:5 AGA:8 | 2–256 | Interlaced (wide pixels) |
| `hires` | 640px | OCS:4 AGA:8 | 2–256 | Tall pixels |
| `hires-lace` | 640px | OCS:4 AGA:8 | 2–256 | Interlaced (square pixels) |
| `ham6` (+ lace/hires variants) | 320/640px | 6 | 4096 | Hold-And-Modify (OCS) |
| `ham8` (+ lace/hires variants) | 320/640px | 8 | 16M | Hold-And-Modify (AGA) |
| `ehb` / `ehb-lace` | 320px | 6 | 64 | Extra Half-Brite |

### Automatic palette fitting and diffusion

For plain Lores and Hires, including interlace, the encoder fits individual
and paired colors to the prepared image. It tests changes on the hardware
color grid and retains the previous frame unless the decoded result scores
higher on SSIMULACRA2. One-bit output keeps black and white. OCS EHB
treats each base color and its half-brite partner as one register.

With Floyd–Steinberg, Atkinson, Sierra Lite, Stucki or Jarvis, the encoder
also tries different ways of carrying brightness and color errors. From
8 through 256 colors it tests how strongly lightness affects the choice of
the next color. It refits the palette for the leading pixel pattern and
for a close runner-up. At these depths and in black and white it also
tries sending less error across sharp brightness changes. It rejects
these additional candidates if average contrast error on strong edges
increases by more than 0.05 on a 0–255 brightness scale.

With these diffusion methods, `--quantizer auto` also compares starting
palettes for 4–64 colors on opaque Amiga Lores and Hires images. It tries
median cut and PNN alongside the chipset default, then refits at most one
alternative. The alternative must improve the displayed score and pass
checks on edge contrast, shadows and local detail. A second fit can nearly
double encoding time. To keep the previous single starting palette on OCS,
use `--quantizer ocs-bruteforce`. An explicit quantizer, `--refine 0`, a
supplied palette, reserved slots, range matching, seamless tiling or dual
playfield mode skips this comparison. Locked colors stay in place.

After that comparison, the encoder tries changing individual pixel
indices while keeping the palette fixed. It checks color differences
between neighbors and the colors they mix into over 2×2 and 4×4 areas.
This can reduce stray dots along a color boundary even when both sides
have similar brightness. It protects faint lines in shadows and keeps
a change only when the whole image scores higher and passes the detail
checks. Regular OCS Extra Half-Brite diffusion uses this step too.

With 4, 8 or 16 colors, the automatic Lores and Hires search then
alternates palette changes with adjustments to the dither pattern.
Changing one shared color can affect a large part of the picture. The
encoder checks the resulting mixtures at 2×2, 4×4 and 8×8 pixels and
keeps the previous image unless the score gains at least 0.2 points
and the average brightness error in 2×2 areas stays level or falls.
The mean color error of 2×2 and 4×4 mixtures in OKLab can rise by
at most 1% each. Individual areas can still change hue, especially
at four colors.

For black and white it also tries shifting the threshold according to
local contrast and alternating its position between neighboring pixels.
This can make a checker pattern more visible in midtones. The encoder
keeps the change only if strong-edge error, shadow contrast error and
local brightness error in 8×8 blocks all stay level or improve.

For 64–256 indexed AGA colors, the encoder also tries a palette split.
It separates lighter and darker pixels that share a register with high
brightness error. It uses a free slot or merges two similar colors to
make room. At both 16 colors and 64–256 indexed AGA colors, it tests
giving color errors more weight than brightness errors when choosing
the next register. This can preserve fine lines and dark texture at
the cost of slower encoding and sometimes greater per-channel color error.

For 4–256 colors, the channel fit holds the pixel indices fixed
and tries moving each used, unlocked red, green and blue channel by one
hardware level. A move must improve SSIMULACRA2 without increasing average
strong-edge, shadow or 8×8 brightness error. Individual edges can still
lose or gain contrast. The extra scoring takes longer on large palettes.

For 1–8 bitplanes, plain Lores and Hires also compare 4×4 patches from
full-image diffusion passes using the same palette and requested kernel.
At 64–256 colors they also compare 8×8 patches. This can recover thin
strokes when different parts of the image need different amounts of
error feedback. At 4–16 colors the encoder refits the inks if the pattern
changes. The search checks the whole frame for higher SSIMULACRA2 and
rejects increases in average step error, including across patch boundaries.

Locked colors stay fixed. The extra diffusion search skips fixed palettes,
reserves, transparency, Sliced and Strips. When comparing regular modes
in the browser, check both switches after selecting an example.

## Atari Modes

| Mode | Resolution | Depth | Colors | Palette |
|------|-----------|-------|--------|---------|
| `stf-low` | 320×200 | 4 | 16 | 9-bit (512 colors) |
| `stf-med` | 640×200 | 2 | 4 | 9-bit (512 colors) |
| `stf-hi` / `ste-hi` | 640×400 | 1 | 2 (B/W) | hardware-locked monochrome |
| `ste-low` | 320×200 | 4 | 16 | 12-bit (4096 colors) |
| `ste-med` | 640×200 | 2 | 4 | 12-bit (4096 colors) |
| `stf-spectrum512` | 320×199 + blank line | 4 | up to 42 + black/line | 9-bit, timed raster palettes |
| `ste-spectrum4096` | 320×199 + blank line | 4 | up to 42 + black/line | 12-bit, timed raster palettes |

## IBM PC Modes

| Mode | Resolution | Colors | Notes |
|------|-----------|--------|-------|
| `cga-160` | 160×100 | 16 | Fixed half-block pixels in 80×100 text cells; preserves pixel art without glyph matching |
| `cga-160x200` | 160×200 | 16 | Single-scanline half-block cells; preview/raw only (32 KB exceeds 16 KB CGA VRAM) |
| `tandy-160` | 160×200 | 16 | Native Tandy mode 08h; two 8 KB banks |
| `tandy-320` | 320×200 | 16 | Native Tandy mode 09h; four 8 KB banks |
| `tandy-640` | 640×200 | 4 of 16 | Native Tandy mode 0Ah; adjacent low/high bitplane bytes |
| `cga-320` | 320×200 | 4 | Fixed palettes (`--cga-palette p0-low/p0-high/p1-low/p1-high`) |
| `cga-640` | 640×200 | 2 | Monochrome |
| `cga-composite` | 320×200 | 16 | Reenigne NTSC chroma multiplexer; `--cga-composite-card old`/`new` |
| `cga-text80x{200,100,50,25}` / `cga-text40x{200,100}` | 80×N or 40×N cells | 16 fg × 16 bg | Glyph + attribute matching against the IBM CGA 8×8 font; all variants except 80×200 fit in 16 KB CGA VRAM |
| `ega-320` / `ega-640` | 320×200 / 640×200 | 16 | 4 planes, CGA-compatible IRGB |
| `ega-hi` | 640×350 | 16 of 64 | 4 planes, two bits per channel |
| `vga-13h` | 320×200 | 256 | 8bpp chunky, 18-bit DAC |
| `vga-10h` | 640×350 | 16 | 4-plane planar, 18-bit DAC |
| `vga-12h` | 640×480 | 16 | 4-plane planar, square pixels |

`cga-160` (alias `cga-160x100`) maps each pair of pixels to a fixed
`0xDE` right-half-block character: left pixel in the background nibble,
right pixel in the foreground nibble. A 160×100 image using the 16 CGA
RGBI colors retains its pixels and colors, regardless of PNG palette order.
Other colors use the selected dithering method against the fixed RGBI palette
(or nearest-color mapping with `--dither none`); resizing uses nearest neighbor. Native PAR and size overrides do not change its fixed
logical grid. This is an RGBI mode; the preview does not simulate composite.

Export `.raw` / `.bin` for the 16000-byte character/attribute buffer, `.c`
for the DOS viewer, or `.png` for the 160×100 logical preview. The web UI also
provides compiled DOS `.exe` and bootable `.img` exports through the compiler
service. The viewer uses 80×100 two-scanline cells and disables blink so all
16 background colors are available.

`cga-160x200` uses the same direct pixel/dither pipeline at twice the
height. PNG and raw exports are available, but its 32000-byte text buffer
exceeds standard CGA VRAM. DOS viewer/EXE/disk-image export is disabled.
It is separate from the NTSC artifact-color mode `cga-composite-hires`.

The [Tandy technical reference](https://www.manualslib.com/manual/887518/Tandy-1000.html?page=53)
describes the two/four-bank layouts used here. Tandy modes use the standard RGBI palette, with direct pixel encoding and
all dithering methods. Native-size RGBI artwork retains its pixels and colors;
640×200 selects four global colors from the 16-color gamut. Resizing uses
nearest neighbor. The RGBI preview does not simulate composite output.

Tandy `.raw` / `.bin` output contains 16384 bytes of banked VRAM for 160×200,
or 32768 bytes for 320/640×200, followed by 16 one-byte RGBI palette registers.
The DOS `.c` viewer uses BIOS modes 08h/09h/0Ah and loads the Tandy palette
through ports 3DAh/3DEh; EXE and bootable disk-image exports use the same source.
These viewers require Tandy hardware: PCjr register differences and later
Tandy Video II 640×200 16-color modes are not implemented.

`--native-par` letterboxes/pillarboxes the source into the fixed DOS
buffer; the default is to stretch-fill.

## Game Boy Advance Modes

| Mode | Resolution | Colors | Notes |
|------|-----------|--------|-------|
| `gba-mode3` | 240×160 | 32768 | 16bpp BGR555 direct color (one word per pixel, no palette) |
| `gba-mode4` | 240×160 | 256 | 8bpp paletted + 256-entry BGR555 palette |
| `gba-mode5` | 160×128 | 32768 | 16bpp BGR555 direct color (smaller buffer, hardware-scaled) |

Output: PNG preview (always) + devkitARM/grit-style C header (`.h`,
`const unsigned short`/`const unsigned char` arrays with element-count
sizes) + raw `.bin` (Mode 4 also writes a companion `.pal` of 256 ×
u16 LE BGR555). Square pixels (PAR 1.0). `--native-par` letterboxes/
pillarboxes the source into the fixed LCD buffer; the default is to
stretch-fill.

## Thomson Modes

Thomson TO7/70 and TO8 (French micros). Channels use the EF9369 + TEA5114
gamma LUT (`intens[16]`, a non-uniform ramp — NOT nibble replication).

| Mode | Resolution | Colors | Notes |
|------|-----------|--------|-------|
| `thomson-to7-320x16` | 320×200 | 16 fixed | forme-couleur, 2 colors per 8×1-pixel cell, fixed TO7/70 palette |
| `thomson-to8-320x16` | 320×200 | 16 prog. | forme-couleur, programmable 16-from-4096 palette |
| `thomson-to8-160x16` | 160×200 | 16 prog. | 4bpp bitmap, no per-cell constraint |
| `thomson-to8-320x4` | 320×200 | 4 prog. | 2-bitplane bitmap |
| `thomson-to8-640x2` | 640×200 | 2 prog. | 1bpp bitmap |

## MSX Modes

MSX modes are available in the CLI and in the **MSX1** / **MSX2** web selectors:

| Mode | Screen | Colors |
|---|---|---|
| `msx1-screen2` | 256×192 | TMS9918 fixed palette, two colors per 8×1 cell |
| `msx2-screen5` | 256×212 | 16 selected from 512 |
| `msx2-screen6` | 512×212 | 4 selected from 512 |
| `msx2-screen7` | 512×212 | 16 selected from 512 |
| `msx2-screen8` | 256×212 | Fixed 256-color GGGRRRBB |

SCREEN 2 reuses the Thomson color-pair optimizer and supports `--cell-refine`.
Its transparent ink 0 is replaced with opaque black ink 1. The MSX1 RGB preview
uses a conventional TMS9918 approximation; analog colors vary between machines.
MSX2 palettes use RGB333, and SCREEN 8 uses the V9938 blue levels 0, 2, 4, 7.
SCREEN 5–7 also try the [indexed diffusion search](#automatic-palette-fitting-and-diffusion)
on their programmable registers, checking edge, shadow and local brightness
error against the original fit before accepting a new palette or pattern.
All modes accept the existing dithering controls, including `--dither opt-checker`.
`--best` and external palette/slot overrides are not supported in these modes.

```sh
./build/png2amiga --mode msx1-screen2 --dither opt-checker examples/maui.jpg maui.sc2
./build/png2amiga --mode msx2-screen5 --dither opt-checker examples/maui.jpg maui.sc5
```

Exports: `.png` preview, `.h` VRAM array, `.raw`/`.bin` CPU-visible VRAM from
address zero, and `.sc2`/`.sc5`/`.sc6`/`.sc7`/`.sc8` MSX BASIC BLOAD files.
Screen files contain data, not an executable or cassette archive. In MSX BASIC:

```basic
SCREEN 2:BLOAD "MAUI.SC2",S
```

For MSX2, select the matching screen and disable transparent color zero and
sprites. SCREEN 5/6/7 include the palette in BASIC's VRAM mirror; restore it
**after** loading:

```basic
SCREEN 5:VDP(9)=VDP(9) OR 34:BLOAD "MAUI.SC5",S:COLOR=RESTORE
```

SCREEN 8 uses the same sequence without `COLOR=RESTORE`. SCREEN 7/8 require
128 KB VRAM. These are non-interlaced screens without sprite or raster tricks.
Layouts follow the [Yamaha V9938 technical manual](https://map.grauw.nl/resources/video/yamaha_v9938.pdf).

TO7/70 can export a `.k7` tape containing a standalone picture viewer:

```sh
./build/png2amiga --mode thomson-to7-320x16 examples/maui.jpg maui.k7
```

The web UI also offers a **k7** download button for this mode. In
[to7.fr](https://to7.fr/), select **TO7-70** with BASIC 1.0, import the tape
(drag the `.k7` onto the emulator and choose **Importer**), rewind it, and
enter `LOADM"",,R`. Reset exits the viewer. This export requires the 16-color
TO7/70; the original 8-color TO7 and TO8 modes are not supported by this viewer.
The tape stores both native screen planes without recompression or requantization.
TO7/70 quantization and previews use the fixed RGB palette displayed by to7.fr;
TO8 retains its separate programmable EF9369 palette. Other emulators may use
different RGB approximations for the same TO7/70 hardware color numbers.

TO8 forme-couleur (`thomson-to8-320x16`) now also automatically selects the
best of its original palette, single-color fitting, and paired fitting. With
`--cell-refine`, it additionally compares fitting the palette before refining
cells. Every candidate uses the selected dither and is fully encoded with
TO8's intensity table and two-color-per-8×1-cell restriction; S2 selects the
winner. This can be substantially slower with cell refinement enabled.
TO7's fixed palette and `--best` retain their existing paths.

TO8 four- and sixteen-color bitmaps also compare diffusion patterns and
adjust individual channels by one step on the hardware intensity scale.
For opaque images this runs with Floyd–Steinberg, Atkinson, Sierra Lite,
Stucki or Jarvis when strength and error clamp are positive. The search
takes extra time and keeps the original fit unless the new frame improves
S2 and passes checks on edges, shadows, local tone and color cast.

`--cell-refine` optionally refines colors and pixel patterns across cell
boundaries in TO7/70, TO8 forme-couleur, CGA text, all C64 modes, and TED
hires/multicolor. Short two-color cells and CGA glyphs use a global 3×3
binomial blur in linear RGB. CGA text also tries a fit that gives extra
weight to brightness differences. Both fits start from the same screen,
search only distinct visible ROM patterns and keep the foreground and
background colors within the fixed 16-color palette. The original screen
and both fits compete on whole-image S2. The larger C64/TED cells also try OKLab,
alternating color and bitmap/glyph updates for up to four passes and
retaining the best S2 checkpoint. Shared background registers remain
shared; writable charset bits change together at every use of the glyph,
without increasing the glyph count. PETSCII stays within the ROM and
respects `--c64-petscii-graphics`. FLI/AFLI keep the first 24 physical pixels
light gray (color 15), matching
the bundled displayers’ late-badline region in PAL VICE; they do not hide it
with background-colored sprites.

For ordered and palette-aware dithers (including `opt-checker`, `opt-line`,
Bayer, and `--dither none`), bitmap refinement changes legal color registers
and regenerates affected pixels through the selected quantizer at the
original phase and strength. It does not freely rearrange pixels. C64
charset refinement preserves the glyph bytes and screen references for
these methods, optimizing only colors. PETSCII and CGA select ROM glyphs
directly and do not use the bitmap dither setting.

The pass keeps the original whole encoding if its S2 score does not improve.
It is slower and changes the halftone texture; CGA requires
`--cga-text-metric blur`. Diffusion methods seed the unrestricted pattern search. Both paths
use a global blur objective and retain only full-image S2 improvements. TO8 keeps the palette
selected by the existing quantizer (or the `--best` palette search).

C64 multicolor's initial quantizer now reserves code 00 for the one shared
background register, choosing three local colors per cell. Older versions
allowed a different background in each cell's preview even though the
export could not represent it. Comparisons should use this corrected
baseline before measuring the additional `--cell-refine` gain.

`python3 tools/check_c64_vice.py` verifies default and refined C64 previews
against every pixel of the 320×200 PAL VICE display (requires `x64sc` and
its ROMs). It executes the exported PRGs for bitmap modes and PETSCII.
Charset modes use a minimal test loader for the native glyph/screen/color
bytes, because charset PRG export is not implemented. Use `--model c64c`
to check the newer PAL VIC-II as well. This checks emulator behavior;
physical hardware has not been tested.

```sh
./build/png2amiga --mode thomson-to7-320x16 --cell-refine examples/maui.jpg maui-to7.png
./build/png2amiga --mode cga-text80x100 --cell-refine examples/maui.jpg maui-cga.png
```

The forme-couleur color byte uses the TO-series inverted-high-bits format
(round-trip-verified against the theodore emulator's `Decode320x16`).

## Commodore TED Modes

Commodore Plus/4 and C16 (TED video chip). Fixed 121-color palette
(luma 0–7 × chroma 0–15; chroma 0 = black at every luma).

| Mode | Resolution | Colors | Notes |
|------|-----------|--------|-------|
| `ted-hires` | 320×200 | 2 / 8×8 cell | hires (C64-hires-like) |
| `ted-multicolor` | 160×200 | 4 / 4×8 cell | multicolor: 2 global + 2 per-cell |

Thomson + TED: fixed-buffer modes, square pixels (PAR 1.0). Output: PNG
preview (always) + generic C header (`.h`: `const unsigned char` arrays
— Thomson `Couleur`/`Forme` or `PageA`/`PageB` + a 4-bit r/g/b `Palette`
for the TO8 modes; TED `Bitmap`/`Luma`/`Chroma` + `Bg0`/`Bg1` defines for
multicolor) + native-layout raw `.bin` (Thomson: pageA then pageB; TED:
bitmap, luma, chroma, then the two global bytes). The programmable TO8
modes also write a companion `.pal`. `--depth` / `--chipset` are no-ops;
reserve / lock / external-palette flags and `.iff` / viewer outputs are
rejected (fixed or auto-quantized palettes).

## Sega Master System / Game Gear Modes

| Mode | Resolution | Colors | Notes |
|------|-----------|--------|-------|
| `sms-mode4` | 256×192 | 2 × 16 of 64 | RGB222 CRAM, ≤ 448 unique tiles (768 cells merged) |
| `gg-mode4` | 160×144 | 2 × 16 of 4096 | RGB444 CRAM, 360 cells |

8×8 4bpp planar tiles; each cell picks one of the two palettes (tilemap
bit 11: CRAM 0-15 or 16-31) and H/V flips. Output: PNG preview + devkitSMS
`.h` (`_tiles` / `_palette` as `unsigned char`, `_tilemap` as `unsigned
short`, `_size` defines in bytes) + raw `.bin` = tiles (32 bytes each) ++
tilemap (u16 LE per cell, row-major) ++ CRAM (SMS 32 bytes `--BBGGRR`, GG
64 bytes `----BBBBGGGGRRRR` LE). The GG tilemap is the 20×18 visible area
(load it at name-table column 6, row 3).

## Amstrad CPC Modes

| Mode | Resolution | Inks | Palette |
|------|-----------|------|---------|
| `cpc-mode0` | 160×200 | 16 | 27-color firmware palette |
| `cpc-mode1` | 320×200 | 4 | 27-color firmware palette |
| `cpc-mode2` | 640×200 | 2 | 27-color firmware palette |
| `cpc-plus-mode0` | 160×200 | 16 | 4096-color RGB444 (ASIC) |
| `cpc-plus-mode1` | 320×200 | 4 | 4096-color RGB444 (ASIC) |
| `cpc-plus-mode2` | 640×200 | 2 | 4096-color RGB444 (ASIC) |

Mode 0 pixels are 2:1 wide, mode 2 pixels 1:2 tall. The screen is the
16 KB `&C000` layout (line y at `(y/8)*80 + (y%8)*2048`). Output: PNG
preview + `.bin` (raw 16384 bytes) or `.scr` (128-byte AMSDOS header, load
`&C000`, + 16384 bytes), both with a companion `.pal` (classic: one Gate
Array byte `0x40|hw` per ink; Plus: `R<<4|B`, `G` per ink, the ASIC
palette-RAM order) + `.h` (screen + inks as firmware numbers and Gate
Array bytes, or Plus `0x0GRB` words and ASIC bytes).

With Floyd–Steinberg, Atkinson, Sierra Lite, Stucki or Jarvis, classic
Mode 1 compares 16 more four-ink palettes at 320×200 after ranking
them at 80×50. A palette must improve SSIMULACRA2 without increasing
strong-edge, shadow contrast, 8×8 brightness or mean absolute RGB error.

CPC Plus Mode 2 uses the same five diffusion methods to try two ways
of choosing between the fitted inks. One compares brightness with the
midpoint between the inks. The other also accounts for color. The
encoder compares small patches of the resulting patterns and adjusts
individual RGB444 channels with the dots held in place. It keeps a
change only if the full screen scores higher and passes checks for
edge contrast, ringing, shadow detail and local brightness.

SMS / GG + CPC: `--depth` / `--chipset` are no-ops; reserve / lock /
external-palette flags and `.iff` / viewer outputs are rejected.

## nibnib

[nibnib](https://github.com/raphlinus/nibnib) is an RGB565 image format
at 4 bits per pixel, built to decode at a few cycles per pixel on an
RP2350. Each byte selects one of 256 palette words. The decoder adds
that word to the previous pixel, doubled into both halves of a 32-bit
value, which gives the next two pixels. The palette therefore holds
pixel-pair deltas, not colours.

| Mode | Size | Output |
|------|------|--------|
| `nibnib` | CLI: source size by default; web: 320 wide by default; width must be even | `.nibnib`, `.png` preview |

The decoder is fixed, so all of the quality comes from the encoder:

1. The image is dithered to RGB565 with the selected `--dither` method
   (error-diffusion and ordered methods; palette-picking methods such as
   `yliluoma` or `dbs` are rejected).
2. All 256 palette entries are fitted to the image. Each entry moves to
   the mean delta of the pixel pairs that use it, and the least-used
   entries move to the pairs that are coded worst.
3. Each row is encoded with a beam search over the codes (64 states in
   normal mode; 256 for Best's wider searches).
   The search state is the last decoded pixel, and the cost is the
   OKLab error of both pixels of each pair.

Normal mode starts from a distance-weighted palette seed that covers
distinct color changes, fits against the original image, and retains the
lowest-error fitting checkpoint. Its 64-state final search reduces encoding
work compared with the previous 256-state normal search.

`--best` sweeps four RGB565-target palette fits, a fit scored against the
original image, an earlier palette checkpoint, and decoder-aware palette
refinement. The refinement tests small changes to each packed word against
the colors it actually decodes, including carries and wraparound, then runs
the row search again. It keeps the result
with the highest SSIMULACRA2, including the normal encode as a fallback.
It also includes the normal mode's diverse-seed result; only an improvement
earns another refinement and full 256-state search. The complete earlier
Best result remains a fallback.

The encoder reuses identical rows, skips duplicate-heavy palette entries,
and stops fitting when a palette no longer changes. These shortcuts preserve
the encoded result; repeated backgrounds and pixel art benefit most.

Across eight native photo, pixel-art and gradient comparisons, normal mode
encoded 1.5–2.1× faster than the previous normal encoder, with higher
SSIMULACRA2 in every case ([measurements](experiments/nibnib-encoder/normal-results.json)).
The file size stays the same because the format fixes it. In the web app,
pick the "RP2350: nibnib (RGB565)" chipset.

## Sliced palette (per-line copper swaps)

Add `--sliced` to any bitmap mode (lores, hires, EHB, HAM6, HAM8) to let
the Copper coprocessor rewrite palette registers in the horizontal blank
between every scanline. Each line displays with its own palette state,
and the planner picks per-line color swaps that minimize OKLab error
against the source row.

This is the same technique that's been used in Amiga demos and HAM
converters since the late 1980s — the [Wikipedia article on
HAM](https://en.wikipedia.org/wiki/Hold-And-Modify#Sliced_HAM) covers
the lineage as "Sliced HAM" / SHAM / dynamic HAM. On hires the same
trick is known as **Dynamic HiRes (DHIRES)** — copper-driven 16-color
palette swaps per scanline; `--mode hires --sliced` is png2amiga's
DHIRES path. The reference HAM encoder
[ham_convert](http://mrsebe.bplaced.net/blog/wordpress/?page_id=374)
and Leonard's [Brute Force Colors](https://arnaud-carre.github.io/2022-12-30-amiga-ham/)
both implement the per-line variant. png2amiga aims at the same target
with a perceptual error metric and applies the technique to indexed
modes too (lores, hires, EHB) rather than just HAM.

The encoder respects the real-hardware post-DDFSTOP DMA budget: **14
MOVE instructions per line** (one of the 15 copper slots is the per-line
WAIT). Safe static budget is 14 palette swaps on OCS (one MOVE per
change) and 3 on AGA (4 MOVEs per change worst-case under banked LOCT).
Auto-mode tries K+3, K+2, K+1 and picks the highest K whose worst-case
cost fits the budget — typically 6 swaps/line at depths 3–5 on AGA.

Hardware-ready pixel art (colour splits drawn in the paint program) is
planned exactly: when each row's colours fit the palette at chipset
precision, the planner loads exactly those colours, preloading upcoming
colours into idle slots when a row needs more changes than the line
budget allows. Rows that cannot fit keep the nearest colours. This
applies to lores and hires with the planner's own palette; EHB, a
`--palette` file and `--sliced-vertical-dither` use the error-minimising
planner. `--report-rows` lists the scanlines that are not 1:1 with the
source; the web tool marks them in red (Advanced → "Mark rows that are
not 1:1").

**Depth zones.** `--depth auto` picks the fewest bitplanes that keep the
image 1:1. With `--sliced` the depth may change down the frame: the
image splits into horizontal zones, each with the fewest planes its rows
need, and the copper switches BPLCON0 and the modulos in the horizontal
blank before each zone. A zone whose rows still miss gets one more plane.
`--zones 0:3,64:5,180:2` sets the zones (start row:depth) instead.

```bash
png2amiga screen.png --mode lores --depth auto --sliced --dither none --report-rows -o screen.cpp
# Zones:    0-63 2bpl, 64-179 5bpl, 180-255 1bpl
```

Bitplane data is interleaved with each row holding only its zone's
planes, so a plane on in consecutive zones runs on into the next zone by
itself; a plane that turns on again after a gap gets its pointer
reloaded at the boundary. A boundary costs 3 copper MOVEs (BPLCON0,
BPL1MOD, BPL2MOD) plus 2 per reloaded plane, taken from that line's
colour-change budget. The `.cpp` viewer runs the zones; the `.h` carries
the packed planes and a zone table (`_zone_row`, `_zone_depth`,
`_zone_offset`); `--output-zones <prefix>` writes each zone as
`<prefix>_zoneN.png` and `.iff` (its rows, planes and per-line
palettes). Lores and hires, progressive; not with HAM, EHB, `--dpf`,
`--strips`, `--palette`, interlace or `--best`. In the web tool: Depth →
Auto with Sliced on; the zones show as grey bands beside the preview.

`--slice-changes N` overrides the budget; use if you want to experiment
with configurations that may exceed real hardware limits but still
display correctly on emulators.

`--best` runs a multi-restart sweep over jitter seeds, dither
strengths, and palette-diversity values, picking the trial with the
best result against `--best-metric` (SSIMULACRA2 by default). Available
on plain HAM6/HAM8, plain EHB, and any combination with sliced or
strip palette. Cost is ~20–30× the single-pass time on most modes
(HAM-CAP / strips can land closer to ~5×); typical gain is
+0.5 to +2 dB PSNR.

## Strip palette (mid-line swaps inside the active scanline)

`--strips` extends the sliced palette by issuing additional palette
MOVEs at fixed **mid-line** copper slots — so a single scanline can
display multiple palette banks across its width. Where the per-line
sliced palette gives "this row's 64 colors", strips gives "this strip's
64 colors", with strips on an 8-pixel grid in lores with 1-4 planes
and a 16-pixel grid in the 6-plane modes. Strips ride on top of the
sliced base (each line opens with the sliced palette reload in hblank,
then mid-line swaps walk it through the visible region).

Mid-line copper register changes have been a demoscene staple for
decades — Shadow of the Beast (1989) used single-color bars, Spaceballs'
[State of the Art](https://www.pouet.net/prod.php?which=99) (1992)
pushed full mid-line palette manipulation, and recent productions like
Desire's [Shuffling Around the Christmas Tree](https://www.pouet.net/prod.php?which=90358)
(2021, code by Platon42) and [Copper Chunky](https://www.powerprograms.nl/amiga/copper-chunky.html)
by Jeroen Knoester (2021) showcase how dense the per-line copper traffic
can get. png2amiga's contribution is wiring this style of per-strip
palette change into a still-image converter on top of an OKLab
error-diffused dither.

Strip modes:

* **Lores + strips** (`--mode lores --depth 1-4 --strips`) — OCS lores
  without DPF, 2-16 base colors. With 4 or fewer planes the copper gets
  a MOVE every 8 pixels: 40 mid-line slots at x = 0, 8, ..., 312. The
  hblank budget is 14 MOVEs with color 0 locked and 13 with color 0
  unlocked. Depths 1-3 reset all registers in every hblank; depth 4
  resets the 14 (or 13) registers with the largest error. Depth 1
  always unlocks color 0. With color 0 unlocked, the viewer loads
  `COLOR00` at x = 0 and restores it to black at x = 320, so the border
  stays black on all sides. The viewer moves the bitplanes 5 pixels
  left (`DDFSTRT $30`, `BPLCON1 $BB`) so that the slots land on exact
  8-pixel boundaries.

* **DPF + strips** (`--mode lores --dpf --strips`) — OCS dual-playfield,
  3-plane PF2 (8 base colors). The 8 PF2 registers are unconditionally
  re-emitted in every line's hblank (~9 MOVEs, fixed) so mid-line swaps
  cannot leak state across lines. Up to 19 useful mid-line swaps per
  scanline; ~454 unique displayed colors per frame on a typical image.

* **EHB + strips** (`--mode ehb --strips`) — OCS Extra Half-Brite, 32
  base registers + 32 hardware-derived half-brites. Each base swap also
  updates the matching half-brite slot via the hardware DAC. Adaptive
  per-line hblank tracking keeps each line inside the 13-MOVE EHB hblank
  budget. ~1100+ unique displayed colors per frame.

* **HAM6 + strips** (`--mode ham6 --strips`) — OCS HAM6, 16 base
  registers. Mid-line swaps change the registers that HAM SET pixels
  load; MODIFY pixels follow the swapped colors. Slots at 16k+7. Each
  line restores at most 13 registers in hblank.

All strip modes are OCS-only, lores, no interlace. The DPF planner uses a
64-state beam with two-strip lookahead, allowing a color to be loaded
before the pixels that need it. It then performs up to four palette
refinement iterations: each initial or mid-line color is fitted to the
pixels selecting that register over its entire lifetime, until the next
overwrite. Refinement preserves locked colors and the copper schedule;
it is disabled for partial hblank resets (`--slice-changes N`). The final
dither runs against the resulting per-strip palettes. Candidate colors
are deduplicated by their actual RGB444 codes, preserving dark shades.
EHB uses the same two-strip lookahead with a two-state beam. Its lifetime
refinement jointly fits base and half-brite pixels by testing all 4096
RGB444 colors with the hardware's truncating half-brite operation. The
sliced entry palette remains fixed, and refinement preserves the next
line's reset budget (at most 13 hblank and 18 visible MOVEs per line).
EHB delays next-row resets until horizontal position `$E1`, after the
visible right edge, and preserves `COLOR00` when black-border locking
is enabled.
Both planners run once; repeating the old outer loop did not feed back
new information.

At each write boundary, a guard avoids selecting the register being
changed (including its half-brite index in EHB). DPF, lores and EHB guard one
pixel on either side (lores slot 0 at x = 0 has no guard). Previews and S2 scores include these
constraints. The DPF and EHB planners also charge the nearest-color error
caused by these guards on both sides of each proposed write, so they avoid
swaps whose apparent benefit disappears at the boundary. DPF lifetime
refinement excludes the guarded register from pixel assignments as well.

HAM6 strips plans scanlines in order because register values carry over
between lines. Its preview uses the palette actually restored within
the 13-write hblank limit, so preview and export agree. Each slot
takes the best single swap: candidates are ranked by the HAM error a
SET of that color would remove, and the row's HAM DP scores the top 24
(at most 4 per register) with a three-strip lookahead. Candidates are
scored in parallel, and the DP resumes at the first changed pixel. The
written colors are then refit to the pixels that use them over their
register lifetimes. Ordered dithers apply to HAM6 strips. Progressive
sliced and strip viewers wait until `$E1` before next-row palette
writes, including across line 255; interlaced sliced viewers retain
`$E3`.

DPF slot positions were calibrated empirically on real OCS hardware via
`--strips-probe` (see `src/strips.hpp`). The EHB and HAM6 tables (slots
at 16k+7) and the lores 1-4 plane table were calibrated or verified on the cycle-exact Copperline emulator
with `--strips-debug`; the published
hardware budget is ~14 hblank MOVEs + ~20 visible-area MOVEs per line in
6-plane modes, and the calibrated slot tables sit comfortably within
that.

![strip palette copper-list density and bus usage in vAmiga's debug overlay](docs/scap.png)

The vAmiga debug overlay shows one frame's copper list and bus usage:
every visible scanline runs a near-saturated MOVE stream through the
displayed area — each band of activity is one scanline's sliced-palette
reload in hblank plus ~19 mid-line swaps inside the visible area.

## Cross-fade between two images (`--fade-to`)

Encode one bitmap and morph its palette toward a second image at
runtime — joint k-means clusters every (source ⊕ target) slot together
so the same index buffer reproduces both stops. The emitted `.cpp`
viewer patches per-frame value tables on real hardware. Lores / hires
/ EHB only.

![source → target fade demo](docs/fade-demo.gif)

```
png2amiga --depth 5 --fade-to target.png source.png viewer.cpp
```

## How does it compare?

All encoders used the same 320×213 Lanczos resize of
[`examples/makena.jpg`](examples/makena.jpg) and Floyd–Steinberg
dithering. The table is sorted by **SSIMULACRA2** (higher is better).
PSNR measures per-channel sRGB byte error. The metrics can rank the same
images differently.

The [13 png2amiga results](experiments/encoding-quality/shootout.csv)
are from December 13–15, 2026. The other rows retain their earlier
measurements on this input. Time covers one PNG preview encode for
png2amiga. The AGA, plain OCS and Copper results came from different
sessions. The png2amiga EHB Strips and 32-color runs overlapped builds
or tests, so compare times across sessions with caution.

OCS registers have **12-bit precision** (4 bits per channel). AGA and
the general-purpose tools use **24-bit precision**. The Amiga encoders
reserve palette index 0 for black with `--lock-color0`, `black_bkd` or
`-forcecolor 0 000`. General-purpose
quantizers can use every slot freely. Sliced modes can change palette
entries between rows and Strips can also change them within a row.

🟪 HAM6 (16 base colors plus per-pixel channel changes) ·
🟦 256 colors ·
🟩 EHB (32 base colors plus 32 half-brite colors) ·
🟧 32 colors

|     | Encoder     | Mode                              | PSNR (dB) | SSIMULACRA2 | Time (s) |
|:---:|-------------|-----------------------------------|----------:|------------:|---------:|
| 🟦 | **png2amiga** | **lores d=8 AGA + best**          | 29.32     | **87.86**   |    46.63 |
| 🟦 | png2amiga   | lores d=8 AGA                     | 29.44     | 87.61       |    21.10 |
| 🟦 | pngquant    | libimagequant 256 (`--speed 1`)   | 33.61     | 80.13       |     0.06 |
| 🟦 | ffmpeg      | 256 (`palettegen`+FS)†            | 31.18     | 78.61       |     0.06 |
| 🟪 | png2amiga   | HAM6 + sliced + strips            | 32.06     | 76.89       |    48.09 |
| 🟪 | png2amiga   | HAM6 + sliced + best              | 30.99     | 76.13       |    17.38 |
| 🟪 | png2amiga   | HAM6 + sliced                     | 30.53     | 75.59       |     0.28 |
| 🟪 | ham_convert | SHAM6 (`ham6_sliced`, `dither_fs`)| 31.81     | 74.82       |    20.18 |
| 🟪 | png2amiga   | HAM6 + best (no copper)           | 30.50     | 74.36       |    11.43 |
| 🟩 | png2amiga   | EHB + strips + best               | 30.26     | 74.00       |   208.74 |
| 🟩 | png2amiga   | EHB + strips                      | 29.84     | 73.65       |     5.23 |
| 🟪 | png2amiga   | HAM6 (no copper)                  | 30.55     | 72.86       |     0.56 |
| 🟦 | Netpbm      | pnmquant 256 (`-floyd`)†          | 31.59     | 72.20       |     0.11 |
| 🟪 | ham_convert | HAM6 q1 (fastest, `dither_fs`)    | 29.45     | 70.41       |     4.08 |
| 🟪 | ham_convert | HAM6 q7 (max quality, `dither_fs`)| 30.04     | 70.05       |    38.30 |
| 🟦 | gifsicle    | 256 (`--dither floyd-steinberg`)† | 32.94     | 69.47       |     0.02 |
| 🟦 | didder      | 256 (`mmcq`+FS edm serpentine)†   | 28.27     | 68.52       |     0.13 |
| 🟦 | ImageMagick | 256 (`-dither FS`)†               | 30.69     | 66.85       |     0.05 |
| 🟦 | pngnq       | 256 (NeuQuant + FS, `-s 1`)†      | 31.61     | 65.73       |     0.07 |
| 🟪 | abc         | HAM6 (`-floyd`)                   | 28.31     | 63.24       |     1.96 |
| 🟩 | png2amiga   | EHB + best (no copper)            | 23.81     | 62.70       |    49.62 |
| 🟩 | png2amiga   | EHB (no copper)                   | 24.21     | 61.86       |     1.95 |
| 🟪 | abc         | SHAM6 (`-floyd`)                  | 26.66     | 60.59       |     1.22 |
| 🟧 | png2amiga   | lores d=5 + best                  | 22.50     | 60.56       |   195.15 |
| 🟧 | png2amiga   | lores d=5                         | 23.24     | 59.74       |    12.80 |
| 🟧 | pngquant    | libimagequant 32 (`--speed 1`)    | 26.08     | 51.14       |     0.48 |
| 🟩 | ham_convert | EHB (`dither_fs`)                 | 25.82     | 49.68       |     6.06 |
| 🟧 | ham_convert | ocs32 (`dither_fs`)               | 24.42     | 37.70       |     6.08 |
| 🟧 | abc         | lores d=5 (`-floyd`, `-bpc 5`)    | 25.35     | 36.32       |     2.30 |
| 🟧 | ffmpeg      | 32 (`palettegen`+FS)†             | 23.74     | 31.72       |     0.06 |
| 🟧 | pngnq       | 32 (NeuQuant + FS, `-s 1`)†       | 25.76     | 30.81       |     0.17 |
| 🟧 | Netpbm      | pnmquant 32 (`-floyd`)†           | 23.96     | 30.08       |     0.53 |
| 🟧 | didder      | 32 (`mmcq`+FS edm serpentine)†    | 22.56     | 22.19       |     0.10 |
| 🟧 | ImageMagick | 32 (`-dither FS`)†                | 23.41     | 21.90       |     0.40 |
| 🟧 | gifsicle    | 32 (`--dither floyd-steinberg`)†  | 20.84     | 15.70       |     0.18 |

† These entries use unconstrained palettes. At 32 colors,
plain png2amiga scores 59.74 SSIMULACRA2 and 23.24 dB PSNR,
compared with 51.14 and 26.08 dB for pngquant. At 256 colors, png2amiga
AGA Best scores 87.86 and 29.32 dB,
compared with 80.13 and 33.61 dB for pngquant.

(Tools not included: `pngnq-s9` — sources broken at all known
mirrors; `exoquant` — Rust library, no CLI; `gurkandemir/Color-Quantizer`
— interactive K-means classroom tool. None of the three is a fair
benchmark target right now.)

The harness lives at `tools/shootout/`:

```bash
cd tools/shootout
./setup.sh   # downloads ham_convert.jar, clones + builds abc on macOS
./run.sh     # encodes examples/makena.jpg (or pass your own)
```

`tools/shootout/README.md` has the full method, the rationale for the
metric, and notes on why amigagfxmangle / DPaint.js / AGAConv were
excluded.

## Amiga Executable Generation

The project includes
[vscode-amiga-debug](https://github.com/BartmanAbyss/vscode-amiga-debug)
as a submodule, which provides the `m68k-amiga-elf-gcc` cross-compiler,
`elf2hunk`, `exe2adf`, `fs-uae`, and AmigaOS SDK headers — everything
needed to produce bootable disk images locally.

`run-amiga.sh` launches the separately installed Amiberry emulator. It
looks on `PATH` and in the standard macOS Applications folders; set
`AMIBERRY_BIN` to use another executable. The default is an A1200;
append `A500` and/or `ntsc` to select those settings.

```bash
git submodule update --init

./build/png2amiga --mode ham6 input.png viewer.cpp
./build-amiga.sh viewer.cpp viewer.adf
./run-amiga.sh viewer.adf
```

The generated viewer takes the system, sets up the copper list
(including per-line sliced-palette changes if `--sliced` was used and
mid-line strip swaps if `--strips` was used), and waits for the left
mouse button to exit.

## Build-system integration (CMake / Make / Ninja)

png2amiga is designed to slot into a CMake-driven asset pipeline (e.g.
VSCode + vscode-amiga-debug + WinUAE). Relevant flags:

| Flag | Purpose |
|---|---|
| `-q` / `--quiet` | Suppress stdout status; errors still go to stderr |
| `--json` | Emit a JSON status object on success (implies `--quiet`) |
| `--depfile <path>` | Write a Make-format depfile so changes to `--palette` files trigger a rebuild |
| `--list-modes` | Print supported modes and exit (pair with `--json` for machine-readable catalog) |

**Exit codes** follow `sysexits.h` so `RESULT_VARIABLE` distinguishes
failure categories: `0` ok, `1` internal/encode error, `64` usage error
(bad CLI args), `66` input file unreadable, `73` output write failed.

**CMake helper module** (`cmake/Png2amiga.cmake`) provides
`png2amiga_add_image()`:

```cmake
include(/path/to/png2amiga/cmake/Png2amiga.cmake)

png2amiga_add_image(
  TARGET   sprites
  INPUT    ${CMAKE_CURRENT_SOURCE_DIR}/art/title.png
  OUTPUT   ${CMAKE_CURRENT_BINARY_DIR}/title.h
           ${CMAKE_CURRENT_BINARY_DIR}/title.iff
  MODE     ham6
  OPTIONS  --sliced --ham-beam 32
  PALETTE  ${CMAKE_CURRENT_SOURCE_DIR}/palette.gpl   # optional
)
```

Each `OUTPUT` becomes its own `add_custom_command` so `make -jN` /
`ninja` build them in parallel. Each command writes a `.d` depfile next
to its output for accurate dependency tracking.

**Determinism**: encoding is deterministic — same input + same flags
always produces byte-identical output. Multithreading (HAM beam search,
OCS palette quantization) uses lock-free per-row work distribution with
deterministic merge order. Safe to use under `ccache` / build cache
hashing.

## Full CLI reference

<!--
  KEEP IN SYNC with `./build/png2amiga --help`.
  Refresh this block (and bump --help text on the same edit) before
  committing any change that adds, removes, renames, or re-defaults a
  flag. One-liner to regenerate (note: --help prints to stderr):
      ./build/png2amiga --help 2> /tmp/help.txt
  Then paste between the fences below.
-->

```
png2amiga 1.123.0.1412

Usage: png2amiga [options] input.[png|jpg|webp] [-o output.[png|iff|h|raw|pal|pi1|pi2|pi3|nibnib]]


Modes:
  --mode <mode>                   Graphics mode (default: lores)
    Amiga:  lores | lores-lace | hires | hires-lace |
            ham6[-hires][-lace] | ham8[-hires][-lace] | ehb[-lace]
    Atari:  stf-low | stf-med | stf-hi | ste-low | ste-med | ste-hi
    DOS:    vga-13h | vga-10h | vga-12h | ega-320 | ega-640 | ega-hi |
            tandy-160 | tandy-320 | tandy-640 |
            cga-160 | cga-160x200 | cga-320 | cga-640 | cga-composite-hires |
            cga-text80x{200,100,50,25}
    SNES:   snes-mode7-256 | snes-mode7-direct
    Genesis: genesis-h32 | genesis-h40 | genesis-h32-sh | genesis-h40-sh
    C64:    c64-multicolor | c64-hires | c64-fli | c64-afli |
            c64-petscii | c64-charset-hires | c64-charset-multicolor
    GBA:    gba-mode3 | gba-mode4 | gba-mode5
    ZX/Atari: zx-spectrum | stf-spectrum512 | ste-spectrum4096
    MSX: msx1-screen2 | msx2-screen5 | msx2-screen6 | msx2-screen7 | msx2-screen8
    Thomson: thomson-to7-320x16 | thomson-to8-320x16 |
            thomson-to8-160x16 | thomson-to8-320x4 | thomson-to8-640x2
    TED:    ted-hires | ted-multicolor
    Sega:   sms-mode4 | gg-mode4
    CPC:    cpc-mode0 | cpc-mode1 | cpc-mode2 |
            cpc-plus-mode0 | cpc-plus-mode1 | cpc-plus-mode2
    Other:  nibnib (RGB565 pair-delta format, .nibnib)
  --depth <1-8|auto>              Bitplane depth (default: 5); auto = fewest
                                  planes that keep the image 1:1, with
                                  --sliced per horizontal zone
  --zones <row:depth,...>         Depth zones for --sliced (lores/hires),
                                  e.g. 0:3,64:5,180:2
  --chipset ocs|aga               Amiga chipset (default: auto)
  --dual-playfield, --dpf         Encode into PF2 (depth 3 OCS / 4 AGA)
  --width <int>                   Override output width
  --height <int>                  Override output height
  --no-scale                      Use source dimensions verbatim

Dithering:
  --dither <method>               Dither method (default: floyd-steinberg;
                                  --list-dithers for the full catalog)
  --dither-strength <float>       Dither amount 0.0-2.0 (default: 1.0)
  --error-clamp <float>           Max error per channel (default: 0.35)
  --refine <0-32>                 Palette refinement iterations (default: 8)

Palette:
  --palette <file>                Load palette (.gpl, IFF, hex text, .json)
  --quantize-from <file>          Train palette on file, lock onto input
  --joint-input, --ji <file>      Add input to joint-palette training set
  --output-each, --oe <pattern>   Per-input output: '.ext' or path with {dir}/{stem}
  --quantizer <name>              auto | median-cut | ocs-bruteforce | pnn | gpu-restart
  --palette-diversity <0-9>       Drop near-duplicate palette entries
  --print-palette                 Dump final CMAP to stderr (text)
  --print-palette-json            Dump final CMAP to stdout (JSON)

Palette index pinning (indexed-palette modes):
  --no-lock-color0                Allow palette index 0 to be image color
  --lock-index, --li <id> <hex>   Pin slot's color; image pixels CAN
                                  still route to it (quantizer uses it)
  --reserve-range, --rr <r> <hex> Pin slot's color; image pixels CANNOT
                                  route to it (quantizer skips it).
                                  Range: 0,1,5-10 / -5 / 5- (open ends)
  --pin-index-at, --pia <id> <x> <y>
                                  Swap pixel (x,y)'s slot with <id>

Search quality:
  --best                          Multi-restart search (~20–30× slower).
                                  Works with plain HAM/EHB/lores/hires,
                                  --sliced / --strips, Thomson 320x16
                                  and nibnib (palette/objective sweep).

Image processing:
  --brightness <float>            -1.0..1.0 (default: 0.0)
  --contrast <float>              0.0..3.0 (default: 1.0)
  --saturation <float>            0.0..3.0 (default: 1.0)
  --gamma <float>                 0.1..8.0 (default: 1.0)
  --hue-shift <float>             -180..180 degrees (default: 0)
  --sharpen <float>               -1.0..2.0 (default: 0.0)
  --black-point <float>           0.0..0.5 (default: 0.0)
  --white-point <float>           0.0..0.5 (default: 0.0)
  --match-range                   Stretch source chroma per-(L, hue) onto palette gamut
  --crop <x,y,w,h>                Manual crop region (pixels)
  --crop-auto                     Auto-crop to mode aspect ratio
  --trim                          Auto-crop to non-transparent bbox
                                  (pair with --transparent-color for
                                  opaque sources)
  --flip-x, --flip-y              Mirror over Y / X axis
  --rotate <0|1|2|3|0|90|180|270> Rotate clockwise before crop/scale

Transparency:
  --alpha-threshold <-0.5..0.5>   Offset from 0.5 midpoint (default: 0)
  --alpha-dither <method>         Dither alpha (default: none)
  --alpha-dither-strength <float> Alpha dither strength (default: 1.0)
  --transparent-output-slot <N>   Write slot N (not 0) for alpha=0 pixels in
                                  .idx / --output-each output. Pair with
                                  --reserve-range N <color> so no opaque
                                  pixel ever routes there.
  --transparent-color, --tc <hex> Treat sentinel RGB as alpha=0
                                  (repeatable, e.g. magenta atlases)
  --mask <file>                   Export transparency mask
                                  (.png/.iff/.raw/.h by extension)
  --mask-invert                   Invert mask polarity
  --mask-layout <which>           Embed mask in .bpl/.raw/.bin output:
                                  appended | replicated. Mask is drawn
                                  from alpha; for opaque sources pair
                                  with --transparent-color RRGGBB.

Sliced palette (Amiga, per-line swaps; aka SHAM / DHIRES):
  --sliced                        Per-scanline palette swaps
  --slice-changes <0-16>          Swaps per line (0 = auto)
  --sliced-vertical-dither        Spread copper transitions across rows
  --copper-wait-h-only            EXPERIMENTAL: mask V comparator on per-
                                  line WAITs past the first. Drops the
                                  0xFFDF line-255 wrap marker.

Strip palette (mid-line swaps, OCS lores):
  --strips                        Mid-line swaps (lores 1-4 planes, --dpf, ehb, ham6)

Seamless tile:
  --tile                          Replicate input 3x3 before dither, export center
                                  tile only. Lores/hires/EHB only.

Cross-fade (lores/hires/EHB; --preview animates):
  --fade-to <target.png>          Target image to fade INPUT into (INPUT is the start).
  --fade-frames <2-256>           Frames per segment (default: 16)
  --fade-loop                     Loop forward (source→...→target→source); else
                                  ping-pong (source→...→target→...→source).

HAM:
  --ham-beam <1-256>              DP search beam (default: 48)
  --ham-triple <0-256>            Triple-pixel refinement (default: 16)
  --ham-fast                      Greedy encoder (no DP search)
  --ham-metric <oklab2|srgb-mse>  Op-selection metric (default: oklab2)

Platform-specific:
  --native-par                    Letterbox / pillarbox to preserve
                                  source aspect on fixed-buffer hardware
  --tile-budget <N>               Max unique tiles for charset / tile modes
  --tile-reserve <N>              Reserve N tile slots from the budget
  --cga-palette <p>               auto | p0-low | p0-high | p1-low | p1-high
  --cga-bg <0..15>                CGA background color
  --cell-refine                  Refine supported cell modes across boundaries (slower)
  --cga-text-metric <m>           blur (default) | mse
  --cga-text-kernel <k>           Blur kernel: auto | binomial | aniso53 |
                                  aniso73 | aniso35 | aniso37 | wide55 | wide77
  --cga-composite-card <c>        old (1981 IBM, default) | new (1983+)
  --c64-palette <p>               pepto | vice | colodore (default) |
                                  deekay | godot | c64wiki | levy
  --c64-metric <m>                blur (default) | mse
  --c64-petscii-graphics          Restrict PETSCII to graphics glyphs

Output:
  --symbol <name>                 Base symbol name (default: from filename)
  --fade-in                       Fade in/out on viewer entry / exit
  --layout <which>                auto | interleaved | standard |
                                  word-interleaved
  --non-interleaved, --planar     Alias for --layout standard
  --interleaved                   Alias for --layout interleaved
  --output-indexed <file>         Raw chunky indices: 1 byte/pixel,
                                  scan order, no header (post-pin)
  --output-zones <prefix>         Depth zones: <prefix>_zoneN.png and .iff
                                  per zone (its rows, planes and palettes)
  --preview                       Inline preview (iTerm2, kitty, sixel)
  --preview-scale <1-8>           Preview display scale
  --preview-video                 Batch only: loop frames inline
  --preview-video-fps <fps>       Playback rate (default 12.5)
    Extensions:
      .png                          Preview (24-bit)
      .iff / .ilbm                  Amiga IFF ILBM
      .h                            C header (Amiga UWORD bitplane arrays)
      .cpp / .c                     Amiga cpp viewer (build-amiga.sh);
                                    DOS C viewer with PC modes (ia16-elf-gcc)
      .raw / .bin / .bpl            Raw bitplanes (writes .pal sibling;
                                    embeds mask if --mask-layout set)
      .pal                          OCS palette only (big-endian 0x0RGB words)
      .idx                          Raw chunky indices (1 byte/pixel, scan order);
                                    also via --output-indexed / --output-each .idx
      .pi1 / .pi2 / .pi3            Atari Degas (STF/STE low / med / hi)
      .k7                           TO7/70 tape picture viewer (LOADM"",,R)
      .prg                          C64 PRG (autostart)
      .koa                          C64 Koala paint
      .hir                          C64 hires bitmap

Batch (multi-frame, shared palette / copper):
  --batch <dir>                   Encode N inputs as a horizontal atlas;
                                  emit per-frame outputs into <dir>
  --batch-format <ext>            h (default) | iff | png | raw | cpp

Build integration:
  -q, --quiet                     Suppress stdout status (errors → stderr)
  --json                          JSON status output (implies --quiet)
  --depfile <path>                Write a Make-format depfile
  --list-modes                    Print supported modes and exit
  --list-dithers                  Print supported dither methods and exit
  --report-rows                   List scanlines that are not 1:1 with the
                                  source (Amiga modes)
  --profile <N>                   Run encode N times for sampling profilers
  --score-vs <ref>                Score input against reference (no encoding).
                                  Input may be a .png OR a .idx (raw chunky
                                  bytes); .idx requires --palette and inherits
                                  dims from <ref>.

Exit codes (sysexits.h):
  0 ok    1 internal    64 usage    66 no input    73 cannot create
```

## License

MIT

