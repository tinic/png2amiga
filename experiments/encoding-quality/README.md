# Encoding quality research

## 2026-12-13 · Plain OCS HAM6

Baseline is main at 78e54d9b, Apple Clang Release, native ARM64. Test the
CLI and API together. Compare the rendered hardware output against the same
prepared source using SSIMULACRA2 (S2, higher is better). Record runtime,
inspect representative wins and losses, and check exported bytes separately.
Keep one previously shipped candidate in quality searches. Avoid changing
the meaning of explicit settings or using a weaker quality threshold.

The first screen used 23 top-level examples and the local 25-image
test-suite-ham6 bucket, scaled to 320 pixels wide at the source aspect
ratio. Default Floyd–Steinberg, strength 0.80, clamp 0.08, beam 16.
Taking the high nibble yields mean S2 65.50. Rounding the byte to the
nearest multiple of 17 yields 66.01 but loses on 14 images. Nearest OCS
color in OKLab yields 65.55 but loses on 18. The per-image maximum is
66.30, with 38 wins and 10 ties at CLI precision. The preliminary 16-image
beam-width experiment found essentially no mean gain from 16 to 48.

## Work queue

- Measure the Best held-channel fit at full resolution, including an
  independent corpus. Test a second beam pass with the improved palette.
  Compare a second coordinate sweep and joint changes to two channels
  against the extra S2 scoring cost. Cache the decoded operations across
  trials and update only pixels that still depend on the edited channel.
- Check the cost of the normal challenger on mobile WASM. Compare sharing
  the final SSIMULACRA2 score with the pipeline against computing it twice.
  Test a cheap rejection rule before spending time on unchanged targets.
- Check repeated Best trials when diversity is pinned or strength clamps.
  Compare deduplicating identical trials and sharing the source score cache.
  Include progress callbacks and deterministic tie handling in these tests.
- Investigate beam pruning with a one-pixel continuation cost and a spatial
  residual term. Compare against the existing triple-pixel refinement.
- Check HAM8, sliced and strip pre-dithering separately. The sliced OCS
  path already uses perceptual snapping. The strip planner needs identical
  targets during planning and encoding. Require replay checks.
- Evaluate low-depth indexed palette fitting and EHB pair search on images
  with steep edges, gradients and dark backgrounds. Check that explicit
  dithering patterns survive refinement.
- Check other encoders for tile reuse, cell boundaries and palette reuse
  opportunities. Record evidence for rejecting unproductive ideas.

## First implementation

The plain OCS HAM6 branch of the CLI and WASM pipeline now scores additional
candidates after encoding. It keeps the old result on ties. Greedy mode,
sRGB-MSE, zero strength, non-diffusion methods, transparent images, AGA,
sliced and strips bypass the extra search. The original diffusion callback
is deliberately separate. Combining its math with the new callback changed
the unmodified output for 0167.png from 61.42 to 61.31 on Apple Clang.

- The normal challenger rounds sRGB bytes to multiples of 17. Diffuse
  the full residual, then mix 75% of the snapped target with 25% of the
  source in linear RGB for the beam search. Reuse the palette. In the
  48-image screen, comparing this candidate against the baseline gained
  0.686 S2 at full effort. A four-state beam without the triple pass
  kept 0.593 S2 of that gain at much lower cost.
- Best keeps the original sweep, includes the exact normal challenger
  and tries 0%, 25%, 50% and 75% original color at full effort plus
  nearest OKLab snapping. Full-effort trials share the unperturbed palette.
  Higher source fractions alone can badly damage gradients, so retain
  each candidate only if its decoded S2 improves.
- Best also tracks the three channels of each SET across subsequent
  MODIFY operations. For each active channel, fit the mean source byte
  across its lifetime to the closest multiple of 17. Accept each slot
  independently after decoding. Never move slot zero or a supplied palette.
- The row loop now reuses the nested parallelism guard so parallel Best
  trials do not each start another full set of workers. Sum errors in
  row order for reproducibility.

### Results from the integrated encoder

[Native comparison](ham6.json) against the unmodified Release CLI, 320 px
wide. All gains use the rounded scores from the CLI.

| Inputs | Baseline S2 | New S2 | Wins | Ties | Losses |
| --- | ---: | ---: | ---: | ---: | ---: |
| 23 examples | 71.502 | 71.973 | 15 | 8 | 0 |
| 25 local HAM6 images | 59.979 | 60.687 | 16 | 9 | 0 |
| All 48 | 65.500 | 66.095 | 31 | 17 | 0 |

The largest gain is +3.21 on chuck29.png. The overall mean gain is +0.595.
This corpus helped select the target weights. Test independent inputs before
generalizing the result. A second pass after compilation and tests
finished reproduced all 48 score deltas. The saved JSON uses that second
pass. Median elapsed time increased from 237 ms to 272 ms (15%). Total
time over 48 encodes increased from 13.40 s to 15.49 s. This is a single
local comparison, including startup and I/O.

Best spot checks at 320 px gave 63.06 to 63.06 on chuck29.png,
67.53 to 68.04 on space3.png, and 73.21 to 73.66 on makena.jpg. These
were repeated after separating the callbacks. They include the full search and cannot
isolate the gain from the held-channel fit.

### Reproducing the screen

Save a baseline Release CLI before editing. From the repository root run

```sh
python3 experiments/encoding-quality/bench.py /tmp/png2amiga-before build/png2amiga \
  --inputs examples test-suite-ham6 --out /tmp/ham6.json
ctest --test-dir build --parallel 3 --output-on-failure -R 'ham6|ham8|amiga-export-replay'
node experiments/encoding-quality/check-wasm.mjs
```

Omit the local test-suite-ham6 directory if unavailable. The optional
`--flags` argument takes all remaining CLI options and replaces the defaults.
Reported times include I/O and process startup. Use an idle machine for
performance comparisons. Use the same compiler and optimization settings
for both binaries. The PNG previews may be scaled for display. The replay
tests decode the exported ILBM independently at native resolution.

The Node check needs both local WebAssembly builds. On this host use
`PATH=/opt/homebrew/opt/python@3.14/libexec/bin:$PATH cmake --build build-wasm -j 4`.
The system Python 3.9 is too old for the installed Emscripten. Native
Ninja has reported a truncated dependency log in the existing build tree.
Use a fresh out-of-tree build for timing compiler changes.

### Verification

All 42 focused CTests passed. These cover HAM6 and HAM8, CLI/API agreement,
quality thresholds, fixed palette preservation, preview consistency, strip
planning and replay. The two new ILBM tests decode 97×55 plain HAM6 outputs
in Python including ByteRun1, word padding, per-row resets, the CMAP and
each of the three MODIFY operations. Both normal and Best matched the PNG
pixel for pixel. The full cross-platform test suite has not been run.

Local Emscripten SIMD and scalar builds passed the Node smoke check.
Both produced 62.063 on chuck29 at 320 px. At 96 px normal scored 35.115
and Best scored 38.574. The web bundle was subsequently pushed in 360bb4af.

## 2026-12-13 · Best HAM6 channel search

The first fit changed each whole palette entry at once. One poor channel
could veto a useful change to the other two. Now, after completing the
original pass, try increasing and decreasing each channel by one OCS level
(17 in byte space). Both directions start from the same center. Keep only
strict improvements in the decoded S2 score. The operation stream stays
fixed during this search. Slot zero, unused entries and supplied palettes
are left alone. The normal path is unchanged.

The added work is at most 90 decode-and-score trials per eligible Best
encode. The SIMD binary was already within 27 KiB of its size budget after
the first HAM6 work. Recheck size alongside quality and runtime in future
passes. Potential optimizations include reusing decoded bitplane indices,
estimating changes on affected rows before full scoring and skipping
moves whose rendered colors cannot change.

On the 30-image 128×88 Best screen in [ham6-best.json](ham6-best.json),
the channel search improved 27 images and tied on three. Mean gain was
0.397 S2 over the first release. Builds and other tests ran concurrently,
so the timings in this screen should only be used for orientation.

## 2026-12-13 · Path inventory

The mode picker in `web/src/lib/options.ts` lists 80 canonical modes.
The native API parser also recognizes two alternate CGA names. Use
`python3.14 experiments/encoding-quality/survey.py` from the repository
root with Pillow, NumPy, the native CLI and api_pipeline_smoke built.
It checks the CLI preview against the shared API after undoing display
scaling. The first run exposed a geometry mismatch for nibnib. The CLI
keeps source dimensions by default, while the web API caps width at 320.
Explicit 128×88 output matched byte for byte. Preserve both defaults.

Run `node experiments/encoding-quality/survey-wasm.mjs` against the two
local Emscripten builds. It exercises convertRGBA, dimensions, RGBA buffer
length and score reporting. The tests use small Amiga frames and the fixed
native dimensions of other machines. A mode smoke test cannot establish
quality, file compatibility, hardware timing or all combinations of flags.

### Further experiments from the code review

- **Amiga indexed and EHB** — compare the palette actually active after
  Copper clipping with the one used by the dither picker. Check EHB's
  per-row base refinement against the register changes emitted to ILBM
  and C headers. Bound each refit to the time that register is active.
  Keep exact depth zones and reserved slots in the replay suite.
- **HAM6 and HAM8** — group held pixels by the last SET or MODIFY that
  supplies each channel. For sliced and strips, stop each group when the
  register is overwritten. Estimate a good replacement from every use
  before testing it on decoded pixels. Also screen alternate serpentine
  starting directions and look ahead through the next one or two SETs.
- **Atari ST and STE** — Spectrum's 48 register slots start as three
  copies of a single bank. Seed empty slots from the worst residual in
  their visible interval during Lloyd fitting. Preserve the locked
  registers 0 and 15. Compare with a fresh seed per bank.
- **C64 and TED** — check the metric arguments that the C64 brute-force
  pickers currently discard. Score the best few per-cell candidates with
  the actual renderer. For TED, shortlist alternate global colors from
  residuals after fitting local colors. Check charset and FLI restrictions
  separately, including the left edge.
- **MSX, Thomson and ZX** — MSX1 and Thomson share an 8×1 two-color
  solver. Try following the residual across adjacent spans with a small
  beam. On ZX retain BRIGHT consistency across the full 8×8 cell. For
  MSX2 SCREEN 8 use the four real blue levels when measuring residuals.
- **VGA, EGA, CPC and CPC Plus** — rank unused colors by the area and
  error of nearby pixels after quantization. Test replacing duplicate
  entries after DAC snapping. Exclude pinned and reserved slots, then
  redither and compare the full frame.
- **CGA and Tandy** — check runner-up glyph and foreground/background
  combinations across text-cell boundaries. For composite output, measure
  the visible color change across the byte boundary with both neighbors.
  Compare grouped Tandy palettes on fine repeated patterns.
- **Genesis, SMS and Game Gear** — Genesis documents a regression from
  reassigning tiles by nearest-color error. Evaluate the dithered tile
  plus a one-pixel border, including shadow states. Compare against the
  current assignment. On SMS and Game Gear include the cost of tile
  merging after the palette choice, especially for rare high-detail tiles.
- **SNES Mode 7** — score tile merges by the number of visible uses of
  each pattern. Track the error of rare shapes separately. For direct
  color, include saturation cases where the top red/green and blue
  levels differ.
- **GBA** — test a 32³ table of decoded BGR555 colors and OKLab values
  against calculating eight neighbors per pixel. Compare speed and memory
  on scalar WASM. Keep the packed-word replay as an independent check.
- **nibnib** — measure how often distinct beam states decode to the same
  RGB565 pair and have identical future transitions. Only merge states
  after proving that equivalence. Compare full-resolution CLI results
  with browser-sized frames using equal geometry.

## 2026-12-13 · Sliced, Strips, HAM8 and GBA

The first plain HAM6 release left the Sliced and Strips paths unchanged.
They have separate planners. A new final pixel search keeps every register
value and Copper instruction fixed. It replays the hblank snapshots and
visible HAM6 strip writes, then runs the HAM beam against the active
palette for each pixel. A SET sees the new palette at the landing pixel.
MODIFY carries the held channels across boundaries.

On 16 image/kernel pairs including web examples, the four-state HAM6
Sliced trial with 25% original signal improved 3 pairs by 0.056 S2 on
average across all pairs. Twelve states with 75% original improved 10
by 0.564 on average. Sixteen states added just 0.022. HAM8 Sliced
benefited most from a 50% blend and eight states. Cap searches at the
requested beam. For HAM6 Strips retain 25% source and eight states.
The original result wins all ties. These trials only run for opaque
positive-strength diffusion with the OKLab metric and beam search.

For indexed Sliced and Strips, try starting serpentine diffusion from the
other side of the screen. The picker still sees the original coordinates.
Strips reuses the same exclusions, half-brite partners and timing guards.
Sliced skips mixed-depth zones, transparency and reserved entries and
compares previews after clipping indexed palette writes. The standalone
indexed CLI has its own sweep. The first CLI screen gave 12 ties because
only the API called the new search. Calling the same function before DPF
expansion in the CLI produced the results below.

For GBA direct color, test the eight surrounding BGR555 colors in OKLab.
Diffuse the residual of the selected hardware color and score the entire
result against the original channel-rounding pass. Replace the preview,
packed words and error together. The new raw-file test covers Modes 3
and 5 and Mode 4's separate palette.

### Native comparison

Against 360bb4af, 12 example images per row. Higher decoded S2 wins.
The [per-image results](mode-comparison.csv) include exact flags.
The 132 comparisons include 72 wins, 60 ties and zero losses at CLI
precision. Short frames stress swaps and can crop the image substantially.
The 32-line HAM6 Strips screen limits visible swaps to one per line.
These numbers do not predict the gain for an unrestricted 320×256 image.
Concurrent builds make wall-time comparisons unreliable here.

| Mode | Size | Wins | Mean S2 gain |
| --- | --- | ---: | ---: |
| HAM6 Sliced | 224×144 | 6 | 0.542 |
| HAM6 Sliced Atkinson | 320×200 | 5 | 0.213 |
| HAM6 Strips | 320×32 | 9 | 3.319 |
| HAM8 | 224×144 | 2 | 0.034 |
| HAM8 Sliced | 224×144 | 1 | 0.098 |
| EHB Sliced Sierra Lite | 320×96 | 7 | 0.072 |
| EHB Strips Sierra Lite | 320×96 | 6 | 0.130 |
| Lores 3 planes Sliced | 320×96 | 7 | 0.149 |
| Lores 3 planes Strips | 320×96 | 5 | 0.054 |
| GBA Mode 3 | 240×160 | 12 | 0.807 |
| GBA Mode 5 | 160×128 | 12 | 0.623 |

Next, measure the cost of HAM8's low win rate. Test predicting likely
wins from an inexpensive sample of scanlines, keeping full scoring for
final acceptance. For Strips Best, check whether scoring the second
direction once after the sweep can save work on jittered trials.

## 2026-12-13 · Atari ST and STE Spectrum

Baseline is ff627421 (encoder abe87528). The previous pass's follow-up
on full web examples compared HAM6 Strips with 360bb4af at width 320,
Atkinson and the default swap budget. S2 rose from 79.25 to 79.67 on
fantasy.jpg and 66.99 to 67.22 on photo.jpg. These are two full-frame
measurements separate from the 32-line screen.

Code inspection found that Spectrum 512 and 4096 duplicate a single
14-color seed across three banks. Lloyd updates only registers that win at
least one pixel. An idle register can instead cover a missed color within
its horizontal lifetime. Test that on native crops as well as whole images.

### Trials

On 23 full examples per mode, fill idle slots once after the first
assignment and keep iterating Lloyd to get +7.233 ST and +11.516 STE
mean S2. This lost 0.25 on the separate ST chuck30 crop. Waiting for
convergence instead gave +11.230 and +11.238 on full images, with lower
strong-edge error on both sets of crops. Use the latter schedule. If the
12-pass limit is reached with a palette still moving, skip the fill.
Leave registers 0 and 15 black. Only consider a slot while it is live at
the sample position. Update residuals in that interval after every fill.

Doubling priority for horizontal edges (adjacent OKLab lightness jump
of at least 0.08 on either side) reduced crop edge error from 11.539 to
11.443 on ST and 7.399 to 7.231 on STE. Full-frame gains fell to +10.836
and +10.838 and STE dark error increased. Drop the weighting. Instead
compare the eight surrounding ST DAC colors in OKLab for replacements
only. STE already uses perceptual OCS snapping. This leaves all dither
choices and the packing code alone and requires no extra dither pass.
The residual measures distance to the nearest available color before
dithering. It cannot guarantee monotonic S2 on arbitrary inputs.

### Native detail measurements

[details.py](details.py) takes two CLIs, writes a lossless RGB center
crop for both and inverts the CLI preview scale, checking all repeated
pixels. No resampling, preprocessing or alpha mixing. On both axes,
take signed differences in byte luma (0.2126 R + 0.7152 G + 0.0722 B).
For source differences of magnitude at least 20, report mean absolute
gradient error and split it into contrast lost and excess in the source
direction. Excess can include dither noise and does not prove ringing.
The dark subset includes all pairs with both source values below 32.
Empty subsets stay blank. Average images equally and require 100 dark
pairs for dark means. Run the analytical checks and save native PNGs
outside the repository with

```sh
python3 -B experiments/encoding-quality/test_details.py
python3 -B experiments/encoding-quality/details.py BEFORE AFTER \
  --layout plain --size 320 199 --modes stf-spectrum512 ste-spectrum4096 \
  --inputs $(find examples -maxdepth 1 -type f \( -name '*.png' -o -name '*.jpg' -o -name '*.webp' \) \
    ! -name logo.png ! -name brick.png) --save /tmp/spectrum-crops
```

The 21 crops omit brick (too narrow) and logo (alpha). Use the default
arguments for the original four Amiga Sliced images and four modes.

### Quality of the selected implementation

A fresh native Release build against the unmodified tree won 46 of 46
whole-example comparisons at default settings. Mean gain was +12.975 ST
and +11.313 STE. The final code retains the chosen replacement and its
OKLab value during the search. The STE scores differ slightly from the
prototype above (largest difference +1.21 on photo.jpg). Use the final
[per-image results](spectrum.csv) for comparisons. On 25 additional
local test-suite-lores inputs, all 50 comparisons improved, by +12.749 ST
and +8.505 STE on average. The smallest gains there were +2.21 and +2.23.

A separate local chart combines 9 px lettering, single-pixel rules and
repeated bars on color ramps and a near-black pattern. ST S2 went from
5.50 to 34.91 and strong-edge error from 21.942 to 15.008. STE S2 went
from 38.32 to 62.83 and error from 14.200 to 8.634. Dark error fell from
19.340 to 14.541 and 5.445 to 5.153 respectively. Inspection still shows
noise in the lowest-contrast lettering. This measures contrast, not OCR.

| Native mean | ST before | ST after | STE before | STE after |
| --- | ---: | ---: | ---: | ---: |
| S2, whole examples | 34.332 | 47.307 | 55.560 | 66.873 |
| S2, center crops | 27.688 | 46.821 | 55.714 | 67.807 |
| Strong-edge error | 15.229 | 11.392 | 10.549 | 7.397 |
| Contrast loss | 9.738 | 6.303 | 6.998 | 4.356 |
| Excess contrast | 5.491 | 5.089 | 3.550 | 3.040 |
| All gradient error | 11.620 | 10.823 | 7.130 | 6.121 |
| Dark error (19 crops) | 11.457 | 10.183 | 6.701 | 5.368 |

All 42 crops improved S2, strong-edge error and contrast loss. Excess
rose on four ST and two STE crops. Dark error rose on ST ocs_4096 (+0.166),
lovers (+0.114) and macaw (+2.348). On macaw ST, strong-edge error
improved by 3.104 while overall gradient error rose by 1.140. Inspect the
red feathers alongside the hairlines on shooter and the stars on chuck31.
The local review copies are under `build/encoding-quality/ff627421-atari`.

### Sliced guard experiment

Use the saved pre-abe87528 CLI and this pass's baseline to replay the
choice offline for lores and EHB. Compare 224×144 center crops on asterix,
chuck29, space3, ramps, fromthe, shooter, grungy, fantasy, macaw and photo.
The portable measurements use fixed-point luma so exact 20-level jumps
count consistently. This adds two pairs on both asterix and space3
compared with the original floating-point threshold.

Rejecting an S2 win if edge error rises more than 0.05 rejected just
lores asterix. Mean lores gain fell from +0.053 to +0.034 S2 as the mean
edge reduction grew from 0.0215 to 0.0278. A strict veto also rejected
EHB space3, reducing EHB gain from +0.139 to +0.120 for just 0.0003 extra
edge improvement. Both rejected previews actually lost less contrast
(5.464 to 5.438 and 4.132 to 4.047), with increased excess. Keep the
existing Sliced decision. Next try limiting diffusion overshoot specifically
beside flat regions and compare secondary edges one pixel from the source
edge. Carry that test over to indexed Strips with the same register plan.

### Verification and further work

- **Export replay** — decoded all 42 final CLI crop exports separately
  from their 51,104 raw bytes. Checked the blank first line, four big-endian
  planes, per-register boundaries, reserved black slots, valid DAC bits and
  STE bit rotation. Every pixel matched its saved native preview and the
  raw encode reported the same S2. This does not test physical video timing.
- **Regression tests** — four focused native CTests passed, including
  the ZX and Atari screen contract with none, opt-checker and Floyd–Steinberg
  and all three CLI/API comparisons. A new 24-stripe test requires at least
  80% exact hardware colors with dithering off. Exact pixels per 320-wide
  line went from 217 to 279 on ST and 167 to 306 on STE. Five independent
  Python detail checks passed.
- **Dithering** — five full examples (asterix, chuck29, space3, macaw and
  photo) gained with all three additional methods in both modes. Mean ST
  / STE S2 gains were 15.030 / 9.490 with none, 12.122 / 6.902 with
  bayer4x4 and 13.706 / 11.196 with Atkinson. All six CLI/API comparisons
  on space3 also matched at strength 0.6 and error clamp 0.07.
- **Inventory smoke** — final Release CLI and API matched on all 135
  survey.py paths with space3.png, including Sliced and Strips. No shared
  dispatch changed. SIMD and scalar WASM passed check-wasm.mjs, including
  the new Atari S2 floors, raw length and first-line checks. Both scored
  7.263 ST and 66.183 STE on chuck29. The lores Strips scores still differ
  between SIMD (78.716) and scalar (78.487), exactly as in the previous
  release log. These checks are separate from exported frame replay.
- **Size and speed** — local SIMD WASM grew 4,122 bytes to 3,664,581,
  leaving 5,435 bytes. Scalar grew 2,409 to 3,374,738. After builds and
  surveys finished, alternating the CLIs on the 21 native PNG crops with
  raw output gave median elapsed times of 133.08 to 137.43 ms ST and
  130.32 to 137.52 ms STE. Mean process CPU time rose from 159.74 to
  179.30 ms and 155.36 to 165.32 ms respectively. Single run including
  startup, I/O and scoring. For speed, try sharing a small table of decoded
  ST colors and OKLab values across all rows before extending this search.
- **Local review** — the existing current and previous preview directories
  matched the asset hashes of ff627421 and 360bb4af. Sandbox access to
  loopback ports 4173 and 4174 failed. The wrapper rebuilds and switches
  the previews after this pass. Check their live manifests on the next run.

Next rotate to the shared 8×1 MSX1 and Thomson solver. Measure contrast
loss separately at cell joins and in the six neighboring columns. Try a
runner-up color pair only where a thin stroke continues across the join.
Use native export replay and compare with ZX's shared-BRIGHT 8×8 cells.
For Atari, try allocating the shortest-lived slots first, and measure
whether that reduces the remaining near-black error on macaw.

## 2026-12-13 · Regular Amiga palettes and error diffusion

Compared with ff627421 in native Release builds on Apple Silicon. This
pass covers plain Lores and Hires (including interlace), their 1–5 plane
auto palettes and OCS EHB. Copper planners retain their own searches.
The normal result stays eligible throughout. Each alternative must beat
the current decoded frame by more than 0.001 SSIMULACRA2 (S2) points.
Plain OCS EHB Best compares the population winner with the regular encode
when the source and palette constraints match.

- Start with the existing fitted palette. Rank 4,096 OKLab bins by
  residual error on up to 8,192 stratified samples. Snap the twelve
  leading weighted centroids to register values. Score the net gain of
  adding each color and removing each unlocked register using nearest and
  runner-up distances. Count an EHB register and its half-brite color as
  a single unit. Redither and score the full image after 1, 3 and up to
  6 swaps (12 for EHB). With dithering off only the palette can change.
- Starting from the best EHB palette, invert the half-brite shift for
  dark targets. Compare all eight bright partners that produce the same
  four-bit half-brite value. Test up to six more exchanges. This added
  0.60 S2 on average (10 wins and 8 ties) over the first EHB search.
- For Floyd–Steinberg, Atkinson, Sierra Lite, Stucki and Jarvis, try
  carrying less chroma than luma, reversing the initial serpentine
  direction, and reducing transfer across sharp source edges. Keep the
  chosen kernel, strength multiplier and per-channel receiving clamp.
  Trying luma gains of 1.15 and 1.30 helped small palettes. Increasing
  the gain to 1.50 added little. Reuse the prepared sRGB source and
  keep only three rows of residuals.
- At one bitplane retain the fixed black and white registers, carry
  luma alone, and compare OKLab selection against the sRGB luma midpoint.
  Shifting the threshold toward black or white helped some scores but
  risked losing contrast. Keep the midpoint. With dithering off there
  is no search at this depth.
- Skip user palettes, reserves, transparency, ordered patterns and
  unsupported kernels. Honor locked registers in the exchange. Keep
  zero strength or zero clamp on their original diffusion paths.

### Results

See [all 198 paired runs](regular.csv). Each row uses the same flags
and default geometry for both builds. Every group has ten examples
and eight held-out local test-suite images. Each mean includes ties.
At CLI precision 183 improved, 15 tied and none fell. The mean gain
was 4.21 S2 and the median 1.62. The 88 held-out runs averaged +3.11.
The first 144 color runs improved in 129 cases, up from 109 before
the wider luma search. Gradients can have large negative starting
scores. A large gain on a ramp need not carry over to photographs.

| Mode and colors | Diffusion | Wins / 18 | Mean ΔS2 | Held-out ΔS2 |
| --- | --- | ---: | ---: | ---: |
| Lores 2 | Floyd–Steinberg | 18 | 7.69 | 2.24 |
| Hires 2 | Floyd–Steinberg | 18 | 6.52 | 1.40 |
| Lores 2 | Atkinson | 18 | 7.50 | 2.39 |
| Lores 4 | Floyd–Steinberg | 18 | 5.66 | 5.66 |
| Lores 8 | Floyd–Steinberg | 18 | 3.58 | 3.80 |
| Lores 32 | Floyd–Steinberg | 16 | 1.06 | 1.25 |
| Hires 16 | Floyd–Steinberg | 15 | 2.65 | 3.24 |
| OCS EHB | Floyd–Steinberg | 18 | 4.82 | 7.13 |
| Lores 16 | Atkinson | 15 | 3.10 | 3.22 |
| Lores 32 | None | 14 | 0.80 | 1.07 |
| Lores 16 | Sierra Lite | 15 | 2.97 | 2.79 |

Median end-to-end CLI time was 187 ms before and 252 ms after. Runs
alternated execution order with other builds active. Remeasure on an
idle machine before drawing performance conclusions. The browser builds
compile the JavaScript bindings with -Os and keep core encoding at -O3.

Using details.py on plain, unscaled 224×144 center crops of asterix,
chuck29, fantasy, grungy, space3, ramps and shooter, strong-edge mean
absolute error fell by 0.291 in Lores, 0.537 in Hires and 0.388 in EHB.
Check individual images too. On grungy, Hires rose from 5.63 to 5.97
while EHB fell from 6.00 to 5.95. EHB fantasy fell from 7.34 to 7.09. Lores
dark-pair error increased by 0.019 on average. A separate one-bit check
on the ten example crops in Lores and Hires measured absolute error in
8×8 mean sRGB luma against the source. Average error fell from 31.49
to 11.45 byte levels, with a regression on grungy in Lores.

### Next experiments

- A 24-variant screen of boosted luma and different chroma weights on
  ten examples at each of 64, 128 and 256 AGA colors gained only 0.010,
  0.073 and 0.009 S2 on average even taking the best per image. Try
  splitting clusters with high local variance, followed by merging
  nearby clusters that rarely appear on the same edge. Test on AGA
  gradients and text before enabling it.
- Compare the strongest few candidates on both full-frame S2 and local
  contrast. Test a penalty for ringing on flat sides of edges with the
  three crops above. Separate repeated texture from isolated boundaries.
- In EHB, check coupled swaps that can merge two dark targets when one
  is the exact half-brite of the other, then spend the freed register
  on a color missed by both. Validate the palette and bitplane replay.
- Compare spatially adaptive chroma attenuation with a fixed gain on
  near-black ramps. Try phase decorrelation between scanlines in 1bpp
  and measure both small-text legibility and 8×8 brightness error.

### Verification

The CLI and native API matched on 20 targeted cases including one-plane
Best, interlace, dual playfield, a locked EHB slot and AGA. Twelve
bypass cases produced byte-identical IFF files against ff627421,
including fixed palettes, ordered patterns, reserves, zero strength,
zero clamp and high-depth AGA. The independent ILBM decoder now checks
plain Lores, Hires, black and white and EHB against the PNG preview.
For EHB it derives the dark entries directly from the 32 stored colors.
The WebAssembly smoke test covers all four paths in both builds.

The integrated Release build passed all 87 selected CTests, including
the replay checks and Best score comparisons. The complete native
survey matched on 135 of 135 CLI/API paths.

## 2026-12-13 · Lightness, error feedback and palette fitting

Start from ff5f539e. The previous pass varied how much error traveled
to other pixels. This pass also varies how the receiving pixel uses
that error to pick a register. Test extra weight on OKLab lightness
and scale the incoming offset for the decision only. Propagate the
residual from the original clamped target. This preserves the requested
kernel and avoids accumulating the extra decision bias.

The best new pixel pattern can imply a different optimum palette.
Refit its unlocked registers together using the existing 5×5 spatial
fit and the same decision rule that produced that pattern. Keep the
previous frame if the result does not improve decoded SSIMULACRA2 by
more than 0.001. The 64–256 color AGA path skips the small-palette
register exchange. The 64-entry OCS EHB path still operates on 32
hardware pairs. The new pass starts at eight colors and only runs for
the five supported diffusion kernels with positive strength and clamp.

### Experiments

- Tested stronger and weaker lightness weighting, including a separate
  sRGB luma term. The latter added little on AGA. Tried four variants
  of weighted Lloyd clustering (uniform, smooth regions, dark colors,
  edges) with one and four iterations. None beat the previous encoder
  on the ten Hires 16-color or ten AGA 64-color samples. At 256 colors
  the mean gain was just 0.002 on Lores.
- In a 70-case development screen the spatial refit improved the
  decision-only result on 34 cases. For example, 64-color AGA went
  from +0.67 to +0.99 mean S2 over baseline and OCS EHB went from
  +1.30 to +2.11. These are development measurements.
- [80 held-out comparisons](lightness.csv) used eight different images
  per configuration from the local test-suite buckets, selected by
  taking every third filename starting with the second. There were
  67 wins and 13 ties at CLI precision. Mean gain was 1.03 and median
  gain 0.71 S2. AGA accounted for 30 wins and two ties, averaging
  +0.96. Median wall time was 711 ms before and 961 ms after, with
  concurrent local builds during part of the run.
- [35 unscaled center crops](lightness-detail.csv) used the previous
  seven examples and 224×144 geometry. Strong-edge luma error fell
  on 25 crops, tied on nine and increased on one. In Hires the grungy
  crop improved from 5.97 to 4.64. The 32-color ramps crop gained 0.06
  S2 while edge error rose from 2.71 to 4.27. Its contrast loss fell
  to zero but was replaced by excess contrast at the steps.

### Makena shootout

The cached target matched both the source SHA-1 and a fresh Lanczos
resize pixel for pixel. [Updated png2amiga rows](shootout.csv) use the
PNG-producing commands and timer in tools/shootout/run.sh. Score those
previews with tools/shootout/scripts/psnr.py and its external SSIMULACRA2
binary. Skip duplicate IFF encodes and reuse all 22 third-party rows.
HAM6 and EHB Strips use the already built ff5f539e binary, as this patch
does not change their paths. The other six rows use the updated Release
encoder. The 256-color Best row gained 1.96 S2 but lost 1.99 dB PSNR
against the previous README. These results describe a single image.

### Next experiments

- Estimate the local direction of an edge before picking a register.
  Test a lower feedback gain normal to an edge beside a flat area and
  preserve the along-edge gain. Check both contrast loss and overshoot
  on ramps, antialiased lettering and 1-pixel lines.
- Compare the top two decision rules after palette fitting when the gap
  between them is small. Quantify the number of rank reversals and the
  change in color error as well as S2.
- Share the prepared source and reference across the two spatial fits.
  Vectorize weighted nearest-color lookup for large palettes and check
  ties against the scalar picker before adopting it.

## 2026-12-13 · Directional feedback and competing palette fits

Baseline d5f528bc (encoder 96becfad). Code inspection found that the
lightness search fits just the highest-scoring initial decision rule.
The existing edge attenuation trial uses RGB distance and a different
picker. Test attenuation per kernel tap using the source luma change
along that tap. Compare matching the residual on the already decoded
side of a step and fitting a second pixel pattern from the same starting
palette. Check the two-color midpoint separately.

For continuity, the full-frame HAM6 Strips follow-up recorded above
compared abe87528 to 360bb4af at width 320 with Atkinson and the default
swap budget. The web examples gained from 79.25 to 79.67 on fantasy.jpg
and 66.99 to 67.22 on photo.jpg. These are reused results.

### Development trials

- Screened ten full examples each in Hires 16, Lores 8 and 32, EHB
  and Lores AGA 64, 128 and 256. In 17 of 70 runs the second distinct
  index pattern, refitted independently, beat both the original search
  and the refitted winner. The largest initial gap among those wins
  was 0.386 S2. Use a 0.5 window (61 eligible in this screen). Always
  fit the original winner first so the additional trials cannot displace
  it before fitting. Keep the existing lock mask, grid and EHB pairs.
- For each tap, multiply its weight by `1 / (1 + k × ΔY²)` using
  normalized sRGB luma. A change of 32 byte levels roughly halves the
  tap at k = 64, and 11 levels at k = 512. Flat taps are unchanged.
  Test those two settings with different decision gains. Fit the
  strongest directional pattern separately. The original kernel, user
  strength and receiving clamp still apply.
- Also tried moving the decision toward the luma error of already
  decoded neighbors across a step. Full correction never beat baseline
  before refitting in the 70 cases. Reject it. Adding horizontal and
  vertical difference terms to the spatial least-squares system helped
  13 of 35 color crops when taking the best of five weights, averaging
  +0.048 S2 across all 35. Even the best ramps result (66.52) retained
  4.27 edge error. Leave this out for now. Try fitting residuals on
  flat pixels immediately beside edges instead.
- With fixed black and white, combine a forward initial row with luma
  attenuation and a midpoint picker. Across ten examples in Lores and
  Hires Floyd–Steinberg and Lores Atkinson, the best of 36 variants
  averaged +0.575 S2 including ties. A separate 18-variant screen
  restoring the outgoing weight sum up to a factor of three averaged
  +0.239. Keep the simpler unnormalized taps. Both are exploratory
  maxima over different grids, before the edge guard.
- Measure strong-edge error only for new S2 winners. Reject an increase
  above 0.05 byte levels relative to the previous search, using one
  fixed limit for all challengers. On EHB fantasy this forgoes +0.15 S2
  to avoid 5.98 → 6.32 edge error. On AGA 256 chuck29 it forgoes +0.03
  to avoid 1.62 → 1.75. These are center crops, not the full images.

### Native detail

[49 paired crops](directional-detail.csv) cover asterix, chuck29,
fantasy, grungy, space3, ramps and shooter at 224×144, centered and
unscaled, default Floyd–Steinberg. Compare both decoded previews with
the same lossless input using details.py. Reused the previous 35 color
previews after checking the source pixels and edge measurements. The
other 14 baselines use the saved Release binary. Native RGB review
copies are under `build/encoding-quality/d5f528bc-indexed` locally.
The CSV also records average absolute RGB byte error and the absolute
error of mean luma in disjoint 8×8 blocks.

| Group | S2 wins / ties | Mean ΔS2 | Δ edge MAE | Δ loss | Δ excess | Δ dark MAE | Δ block MAE | Δ RGB MAE |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 16–256 colors including EHB | 10 / 25 | +0.164 | −0.357 | −0.188 | −0.169 | −0.083 | +0.018 | +0.060 |
| Lores and Hires monochrome | 6 / 8 | +0.501 | −8.154 | −3.742 | −4.412 | 0 | +0.957 | −0.451 |

Edge MAE fell on 15 and tied on 34. The largest color improvements
were in Hires, including space3 (18.15 to 12.65) and asterix (16.67
to 13.69). Dark MAE excludes crops with no adjacent pair below 32.
In 32-color space3 it rose from 5.28 to 5.60 despite a 2.19 S2 gain.
On monochrome Lores chuck29, block brightness error rose from 6.29
to 10.16 while strong-edge error fell from 158.65 to 131.71.

The 32-color ramps crop rose from 66.51 to 66.53 S2 but retained
4.27 excess contrast. The source red-to-black step uses (238,17,0)
in place of (255,0,0). Forcing pure red scored 64.98 in the directional
trial, and removing just the green scored 66.497, below 66.508 before
this change. Reject the isolated register edit. Test a paired change
to that endpoint and the adjacent darker red instead.

The portable comparison now accepts depth and chipset and reports the
two extra errors. For example, from the project root run
`python3 experiments/encoding-quality/details.py OLD NEW --layout plain --modes lores --chipset aga --depth 8 --inputs examples/chuck29.png --save build/review`.
Seven analytical tests passed. Recomputed all CSV detail metrics from
98 saved native RGB previews. Visual review of Hires asterix still shows
speckling in the red fill despite the better average edge score. The
upper-right dot pattern on shooter remains visible in both Hires crops.

A separate 224×144 diagnostic used repeated 3×5 digits, single-pixel
rules and a checker texture with a dark lower third. All four native
outputs were byte-identical to baseline (Hires 16, Lores 32, AGA 64
and Lores monochrome). This gives no evidence of better lettering.
Keep it as a local review case with the other crops.

### Scope and ideas from inspection

Both regular API search and the CLI call the same indexed refiner.
The added trials run on black and white or 8–256 colors with positive
strength and clamp for Floyd–Steinberg, Atkinson, Sierra Lite, Stucki
or Jarvis. Four colors keep the previous transport search. No changes
to mode dispatch, ordered patterns, palette formats, HAM6/8, Sliced
or Strips. The latter two have their own planners. Check tap damping
there with a fixed palette plan before changing planning costs.

MSX1 and Thomson still decide an 8×1 pair from a blurred target and
discount pairs shared with a previously decided cell. The diffusion
path steers the decision with part of the first pixel's residual.
Try suppressing the coherence discount when an actual color boundary
coincides with the cell boundary. Score joins separately from strokes
crossing an otherwise flat pair of cells. This is code inspection only.

### Full frames and verification

- [80 held-out comparisons](directional.csv) reuse the candidate column
  of lightness.csv as the baseline with the same input paths and flags.
  17 wins, 63 ties and no losses at CLI precision. Mean gain was 0.105
  S2 and median gain zero. EHB won four of eight (+0.426 mean), including
  45.17 to 47.50 on 0610. Hires 16 won one (+1.31 on 0651). Lores AGA
  won three at 64, two at 128 and one at 256 colors. All eight Hires
  AGA 256 cases tied, bringing the mean gain over 32 AGA cases to 0.042.
  For 16-color Lores, Sierra Lite won twice and Atkinson always tied.
- Inventory smoke used the final encoder linked into both Release
  executables with the original build's other objects. Ran survey.py's
  135 cases on the asterix crop through check_api_equiv in one Python
  process. All CLI and API native previews matched, including HAM6/8,
  Sliced, Strips and the non-Amiga families. This checks parity only.
- The fresh CMake Release build produced identical indexed objects and
  matching executable code sections in both binaries. The only changed
  data section contained the updated build version. All 37 focused CTests
  passed including Best comparisons, AGA 64–256 scores, explicit locks,
  pins and reserves, and CLI/API checks including Jarvis and Stucki.
  The two new Hires score gates cover shooter at one plane (−86.23
  to −82.46) and maui at four planes (37.30 to 38.53).
- Export replay within that suite independently decoded eight ILBMs
  and compared them with native previews. These cover black and white,
  Lores, Hires, EHB, AGA 64 and 256, plus OCS and AGA Sliced with
  palette changes. Strips coverage here is inventory smoke only.
- Verified the existing local comparison snapshots against the committed
  asset hashes for d5f528bc and ff5f539e. Live checks of loopback ports
  4173 and 4174 were blocked in the sandbox. The wrapper builds both
  WASM variants, checks the release and switches the local sites after
  this pass. Verify the new live manifests when access is available.

### Cost and Makena shootout

Alternating the two Release CLIs on eight unscaled native crops after
the other runs gave median elapsed time of 682 → 830 ms and median
process CPU time of 1.177 → 1.306 s. One pair per setting, including
startup and PNG output. At 256 colors, Lores chuck29 went from 2.45
to 3.05 s elapsed. Use paired results to assess cost. The machine was
slower throughout this session than in the last published timings.

[Refreshed six rows](shootout.csv) for plain EHB and Lores 32 and
256, each with and without Best. Checked the Makena source stamp and
byte identity of the cached target with the previous comparison.
Used the tools/shootout PNG commands and timer, skipped duplicate IFF
encodes and ran psnr.py with external SSIMULACRA2 on those six only.
Plain AGA 256 improved from 85.14 to 85.81 S2 but lost 1.37 dB PSNR
(31.03 to 29.66). The other five kept their scores. Checked all 13
png2amiga rows, the 22 unchanged external rows, descending S2 order
and the 32/256-color comparisons in the project README.

### Next step

For regular palettes, try jointly moving the two high-red registers
on ramps and rerun the native digit fixture with antialiased strokes
at several phases. For one plane, test returning damped error only to
later pixels on the same side of a step when an 8×8 patch has a
persistent brightness bias. Check chuck29 and space3 first. For the
Hires AGA ties, try splitting a register with high signed local error
variance and merging two similar low-use colors. Keep the edge guard,
measure color error separately and share the 5×5 source blur across
the competing fits.

## 2026-12-13 · High-color AGA and separate lightness feedback

Start from 43114991 (encoder 00e295b5). The last pass tied on all
eight Hires 256-color frames. Test two changes on plain AGA with the
same prepared pixels, hardware grid and requested diffusion kernel.

- Split a frequently misrepresented register across the sign of its
  sRGB luma residual. Free a slot by merging the pair with the lowest
  population-weighted OKLab cost, weighting squared lightness by three.
  Test disjoint changes after 1, 4 and 16 such splits, redithering
  with the leading decision rule from before the spatial fits.
- Vary feedback on lightness independently of chroma for register
  selection. Compare OKLab lightness with a cube root of the mean of
  the two linear opsin responses, including the shadow offset. The
  latter approximates the brightness channel used by SSIMULACRA2.
  Check whether the spatial refit changes the outcome.

### Development trials and selection

- Compared 32 full frames across Lores 64, 128 and 256 and Hires 256
  at height 128. Each group used chuck29, fantasy, maui, asterix,
  space3, shooter, photo and grungy with Floyd–Steinberg. One split
  won 17 times before edge checks, four won 12 and sixteen won seven.
  Mean raw changes were +0.043, −0.087 and −1.514 S2. The 0.05 strong
  edge limit left 10, six and three wins respectively. Keep one split
  for now. The 16-way trial lost on every 64-color image. Four splits
  still helped Lores 256 space3 more than one (+0.43 versus +0.08).
  Recompute assignments after each successful split before testing
  more. The disjoint batch could not fix earlier merge mistakes.
- One split on Lores 64 space3 gave +1.715 S2 with −0.070 strong-edge
  MAE. The same method on Hires 256 maui gave +0.587 but added 0.231
  edge error, so reject that frame. In the integrated search, skip
  locks for both operations, prefer a vacant slot to a merge and require
  samples on both sides of the split. Round back to AGA RGB888.
- Compared two brightness models on 12 of these frames (fantasy,
  space3, chuck29 and maui at Lores 64 and 128 and Hires 256).
  For each, screen lightness weights 3 and 6, lightness feedback
  0.5 and 0.8, and chroma feedback 1 and 1.4. Fit the highest S2
  pattern per model against the original spatial reference. With
  the edge check and ties included, the OKLab fit gained 0.586 S2
  on average and the approximate opsin fit gained 0.363. Keeping
  the better acceptable fit gave +0.661. Every winning OKLab rule
  used 1.4 chroma feedback before fitting. Keep that value and try
  four settings per model. The feedback adjustments affect the
  decision only. The residual still starts at the clamped target.
- Share the original S2 reference and 5×5 blurred sRGB target across
  competing fits. Keep the earlier winner, runner-up and directional
  search intact. The new trials require a further gain above 0.001 S2.
  Limit edge MAE to 0.05 above the old result or the existing ceiling,
  whichever is lower. Edge error uses absolute horizontal and vertical
  luma difference errors where the source step is at least 20 bytes.
  This limits the average and can still allow individual edges to worsen.

### Scope and opportunities from inspection

Only regular indexed palettes above 32 colors get the new decisions
and split. The existing positive diffusion, opaque image and automatic
palette checks still apply. The Best PNN sweep includes the normal
bin count and passes every bin count through this search. The fit
helper is shared with smaller palettes and other machines. Mode dispatch
and HAM6/8, Sliced and Strips planning are unchanged.

Classic CPC Mode 2 reduces 640×200 to 80×50 when ranking all 351
pairs of firmware inks. The score weights the 3×3 blurred proxy and
adds 10% pixel error. The best pair alone seeds the full-size spatial
fit. Try rescoring several pairs at native resolution on lettering
and vertical lines that vanish in that 8:1 horizontal reduction.
Compare against Mode 1's 4:1 reduction. For Thomson and MSX1, the
cell-entry offset moves all eight targets equally. Test using the
median pending error on the row instead of extrapolating one pixel.
These observations are from inspection only.

### Native detail

[24 paired crops](aga-detail.csv) use 224×144, no scaling, Lores AGA
at 64, 128 and 256 colors with default Floyd–Steinberg. Reused 14
decoded baselines after checking every source pixel and local metric
against directional-detail.csv. Encoded the other ten with the saved
Release CLI. Kept the RGB inputs and both sets of output crops under
`build/encoding-quality/43114991-aga` for local review.

| Colors | S2 wins / ties | Mean ΔS2 | Δ edge MAE | Δ loss | Δ excess | Δ dark MAE | Δ RGB MAE |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 64 | 5 / 3 | +0.335 | −0.182 | −0.081 | −0.101 | −0.064 | +0.081 |
| 128 | 7 / 1 | +0.418 | −0.152 | −0.056 | −0.095 | −0.073 | +0.180 |
| 256 | 7 / 1 | +0.345 | −0.126 | −0.042 | −0.084 | −0.253 | +0.144 |

Mean gain across the crops was 0.366 S2. Strong-edge error fell on 15,
tied on five and rose on four. All three grungy crops lost contrast on
their 146 strong edges. The largest edge MAE increase was 2.636 to
2.685 on 256-color fantasy, mostly excess contrast. Mean 8×8 brightness
error increased by 0.009 and RGB MAE rose by 0.135. Dark errors exclude
grungy, which had no qualifying pairs. chuck29 had just three, so give
more weight to space3 when inspecting dark texture. At 128 colors
asterix gained 0.36 S2 but dark error increased by 0.188. At 64 colors
the asterix red fill still shows speckling. The fine lines crossing
the helmet on space3 survive in both versions.

[Generate the digit target](detail_fixture.py) with horizontal coverage
at four quarter-pixel phases, a dark lower third, one-pixel rules and
repeating checks. The generated PNG matched the experimental input
byte for byte. The region scores use all adjacent pairs within each
marked area, including subthreshold changes. Reproduce from the root
with two Release executables, substituting their paths for OLD and NEW.

```sh
python3 -B experiments/encoding-quality/detail_fixture.py --save build/digits-aa.png
python3 -B experiments/encoding-quality/details.py OLD NEW --inputs build/digits-aa.png \
  --layout plain --modes lores --chipset aga --depth 8 --save build/review
python3 -B experiments/encoding-quality/detail_fixture.py build/review/digits-aa.png-lores-aga-d8-*.png
python3 -B experiments/encoding-quality/test_details.py
```

At 256 colors S2 rose from 92.81 to 93.12. Dark digit error fell from
0.745 to 0.486, horizontal line error from 0.820 to 0.628, vertical
line error from 0.793 to 0.192 and checker error from 0.605 to 0.546.
The 128-color result improved on dark digits but slightly worsened dark
checks (1.396 to 1.405) and brighter digits (1.135 to 1.136). At 64
colors the fixture tied. These are contrast measurements. The bottom
digits still look faint at native size. All nine analytical tests passed.

### Held-out frames

[32 paired comparisons](aga.csv) reuse the matching AGA rows of
directional.csv, with the same inputs and settings. The new CLI links
the final indexed object into the previous Release build. The fresh
CMake build produced byte-identical indexed objects for both native
executables. The decoded S2 score improved on 29 frames and tied on
three with no losses at CLI precision. Mean gain was 0.478 S2 and
median gain 0.375. Every Hires case that tied last time now improved.

| AGA mode | Colors | Wins / 8 | Mean ΔS2 |
| --- | ---: | ---: | ---: |
| Lores | 64 | 8 | +0.608 |
| Lores | 128 | 7 | +0.448 |
| Lores | 256 | 6 | +0.498 |
| Hires, height 128 | 256 | 8 | +0.360 |

The largest win was Lores 64 on 0331 (66.67 to 68.28). Lores 128
on 0251 and Lores 256 on 0457 and 0543 still tied. The local edge
measurements above are separate encodes and do not describe those
full frames.

### Verification

- The fresh Release CLI reproduced one score from each held-out
  configuration, including the 256-color tie on 0457. Compared the
  fresh CLI against the saved trial RGB for space3 at 64, digits-aa
  at 128 and chuck29 at 256. Every native pixel matched. Independently
  rechecked all CSV gains and all local metrics from the saved crops.
- All 54 selected CTests passed. The two new quality gates cover
  Lores AGA 64 space3 (74.04 to 75.75) and Hires AGA 256 maui at
  height 128 (85.25 to 86.57). The other gates include the earlier
  AGA tests, ordinary OCS modes, monochrome and EHB.
- Hardware replay in that suite independently decoded ILBM bitplanes,
  CMAP and applicable palette changes for 16 Amiga cases including
  all three AGA depths, plain and Sliced HAM6/8, EHB and DPF. Also
  ran default Strips replay for HAM6, EHB and DPF and packed GBA
  replay. These compare exported pixels with the encoder preview.
- Eight 96×56 AGA 64-color IFFs matched the baseline byte for byte
  on asterix. Tested none, Bayer 4×4, opt-checker, zero strength,
  zero clamp, a reserved range, a fixed palette and Sliced Atkinson.
  Checked locks and a pin in the exported CMAP, including slot 63.
  Native CLI and API also agreed for Atkinson, Sierra Lite, Stucki
  and Jarvis at strength 0.67 and clamp 0.055.
- Inventory smoke ran all 135 survey.py cases through check_api_equiv
  in one Python process on the final CMake binaries, using the asterix
  crop. Native CLI and API pixels agreed on every path including HAM6/8,
  Sliced, Strips and the non-Amiga families. This establishes parity
  only. The quality measurements here are for regular AGA.

### Other diffusion kernels and cost

After the other checks finished, alternated the baseline and fresh
Release CLI on six unscaled crops. Timed one PNG encode per setting
including startup. Median elapsed time rose from 1.507 to 1.906 s and
median process CPU time from 2.436 to 2.888 s. Five improved both S2
and edge error and one tied. The native crops are with the other
local review files.

| Image | Colors | Dither | S2 before → after | Edge MAE before → after |
| --- | ---: | --- | ---: | ---: |
| chuck29 | 64 | Atkinson | 85.82 → 86.81 | 2.978 → 2.581 |
| space3 | 64 | Sierra Lite | 75.28 → 76.09 | 6.988 → 6.752 |
| asterix | 128 | Stucki | 87.61 → 87.83 | 4.536 → 4.290 |
| shooter | 128 | Jarvis | 89.68 → 89.78 | 3.142 → 3.126 |
| grungy | 256 | Atkinson | 93.42 → 93.56 | 1.215 → 1.078 |
| fantasy | 256 | Sierra Lite | 90.34 → 90.34 | 2.679 → 2.679 |

Sierra Lite on space3 increased RGB MAE from 6.75 to 7.47 and
dark-pair error from 2.769 to 2.795. Atkinson on chuck29 also
increased RGB MAE from 4.16 to 4.86.

### Makena and local previews

[Two affected rows](shootout.csv) use the cached tools/shootout
320×213 target. Checked the Makena source stamp and byte identity of
the target with the preceding run. Used the same PNG commands and
timer, skipped duplicate IFF output and measured only these previews
with psnr.py and its external SSIMULACRA2. AGA 256 rose from 85.81 to
86.75 S2 and Best from 86.35 to 86.87. PSNR fell from 29.66 to 29.19
and 29.51 to 29.11 dB respectively. The new times were 6.06 and
16.08 seconds. Verified descending README order, both comparisons
and all 13 CSV entries. Retained the other 11 png2amiga and 22
external results.

Checked the previous release's successful web build log and verified
the current and previous preview trees against the committed manifests
for 43114991 and d5f528bc. Live loopback access on ports 4173 and 4174
was blocked and the request for network access failed. The wrapper
builds and checks both WASM variants and updates the previews after
this handoff. Verify the live URLs after that switch.

### Next step

Try weighting chroma feedback by local color variation to reduce RGB
drift in flat areas. Start with Sierra Lite space3 and Atkinson chuck29.
For grungy, test a separate limit on contrast loss when the image has
very few strong edges. Try choosing the second split from residuals
after redithering. Check the Lores 256 ties and the dark checker in
128-color output. Then test the CPC pair shortlist and the one-plane
brightness correction proposed in the previous entry.

## 2026-12-13 · Monochrome tone and detail

Baseline 83500d3e (encoder 1fc3aba5). The previous web release passed
its manifest check and the heartbeat recorded a verified push. The
plain one-plane path in both native entry points uses black and white.
With the midpoint picker, damping error across edges can leave patches
too dark or too light. Start with the chuck29 and space3 crops and test
whether a slow, signed local error signal can recover that brightness.
Compare against the previous winner on S2, strong edges and 8×8 means.

### Development experiments

- In a temporary build, send a second signal along the user's kernel.
  Mix one eighth of the current source-minus-decoded luma with seven
  eighths of the previous signal. Add it before the receiving clamp.
  Compare four strengths, two damping factors for that signal, three
  for ordinary diffusion and two residual gains. The 48 trials gave
  only three S2 wins across 37 cases. Requiring the old edge tolerance
  and no increase in 8×8 error left just one (+0.195 S2). For example,
  on chuck29 the first setting cut block error from 10.16 to 4.74 but
  increased edge error from 131.71 to 161.33 and lost 2.95 S2. Reject.
- The 37 cases were seven native Lores crops and ten examples each
  with Lores and Hires Floyd–Steinberg and Lores Atkinson. Compare
  midpoint selection using the difference from the four axial neighbors
  and an alternating threshold. A 48-way screen including smoothing
  gave 13 S2 wins, seven with the same two checks. On grungy the top
  S2 candidate gained 1.36 but raised edge error by 24.64. Try positive
  detail gains and alternate phases separately. The follow-up tested
  36 combinations on the 27 Lores cases. A phase amplitude of 0.24
  never led after the checks.
- For the integrated version use six decisions. Scale the local contrast
  and alternating offset by the requested strength and bound their sum
  by the receiving clamp. Apply this only when choosing black or white.
  The user's diffusion kernel still carries the residual from the
  original target. Compare all six to the same previous winner and
  require an S2 gain above 0.001, no increase in strong-edge MAE, in
  dark-pair MAE or in absolute 8×8 mean luma error. The encoder counts
  partial border tiles by area. The exploratory screen and details.py
  use complete blocks only. All saved crop sizes divide evenly by eight.
- Also tested the AGA lightness picker on four, eight and sixteen
  registers. Compare chroma feedback 0.5, 1.4 and 2.5 with both lightness
  models and refit the top pattern for each. Across ten examples with
  each setting, there were no wins in Lores four or eight colors with
  Floyd–Steinberg or sixteen with Atkinson. In Hires sixteen, fantasy
  gained 0.85 S2 and edge error fell from 16.07 to 14.10 at 1.4 with
  the opsin approximation. OKLab gained 0.81 with 13.85 edge error.
  Asterix still tied at 49.16. Test the existing AGA feedback search
  at sixteen colors, retaining its 0.05 edge tolerance. Register
  splitting remains exclusive to the larger AGA palettes.

### Classic Amstrad CPC

Code inspection found that a single 80×50 proxy winner seeds the full
palette fit. Measured 16 additional ink sets in proxy score order at
native size after the existing fits. All ten Mode 2 examples failed
to improve jointly on S2, edges and 8×8 means. For example, the S2
leader on space3 gained 35.50 but increased edge MAE by 23.59 and RGB
MAE by 16.02. Keep Mode 2 unchanged.

For Mode 1 the same search found five of ten S2 wins after checking
edges and brightness. On shooter, dark-pair error rose by 29.09
despite lower edge error and +2.55 S2. Use the same three checks as
the new monochrome decisions. On photo the +9.23 trial added 7.57
dark error, while a +2.08 trial reduced it by 0.16. These screening
figures use floating-point source luma. The final guard uses rounded
bytes. Keep the fully refitted incumbent and compare whole palettes
of four distinct firmware colors with the requested dither at 320×200.

### Guard revisions and native review

[48 crop comparisons](ink-detail.csv) use 224×144 Amiga and 320×200
CPC center crops with `--no-scale`. The source is the lossless RGB
input to both CLIs. Reverse nearest-neighbor display scaling before
measuring. Used seven examples and the antialiased digit fixture for
each setting. For CPC extend the fixture on the bottom and right by
reflection to the native raster. Use the original top-left 224×144
for region_errors. Saved the source and both native previews locally
in `build/encoding-quality/83500d3e-ink`. Reused matching, pixel-checked
baselines from directional-detail.csv. The nine analytical tests passed.

- On the 16-color Lores Sierra Lite chuck29 crop, the initial search
  gained 0.16 S2 and cut edge MAE from 8.45 to 7.08 but raised dark
  error from 3.14 to 45.82. There were only three qualifying pairs.
  Require no increase in either edge or dark error for the extra
  16-color fits. This restores the previous frame here and on Hires
  grungy, where edge error increased by 0.001. Allow block means to
  shift for these color fits. On Hires fantasy the crop gained 0.13 S2,
  edge MAE fell from 9.42 to 8.82 and dark MAE from 8.29 to 7.37,
  while block error rose from 0.71 to 1.08 and RGB MAE from 9.07 to 9.46.
- Both 16-color ramps crops improved. Hires went from 45.97 to 48.00
  and Lores Sierra Lite from 46.66 to 47.50 S2. Edge MAE fell from
  7.34 to 4.94 in each, with excess contrast down from 4.27 to 2.47
  and loss down from 3.07 to 2.47. This does not resolve the separate
  32-color ramps issue.
- Monochrome grungy gained 0.77 S2 in Lores and 1.01 in Hires. Lores
  block error fell from 7.16 to 4.12 and strong-edge error from 194.68
  to 183.45. The diagonal crack is more visible in the native preview,
  along with a more regular checker. The 146 strong edges show less
  lost contrast but more excess (+1.37 Lores, +7.93 Hires). All-pair
  gradient error rose by 33.41 and 34.48 respectively. Monochrome
  chuck29 and space3 tied, so the original brightness problem remains.
- The CPC fantasy crop initially gained 3.72 S2 but a conspicuous
  orange and cyan shift raised RGB MAE by 12.44. Require no increase
  in mean absolute sRGB error for the CPC shortlist. This restored
  the original crop and changed the selected inks on the digit fixture.
  The full fantasy frame uses a different palette from the crop.
- The final CPC fixture gained 0.49 S2. Strong-edge error fell from
  61.70 to 56.40. On the brighter portion, digit error fell from 49.89
  to 47.52, horizontal rules from 51.44 to 49.05, vertical rules from
  49.98 to 46.67 and checks from 60.46 to 57.40. Dark rules improved
  in both directions but dark digits worsened from 24.14 to 24.52 and
  checks from 16.16 to 18.19. They remain hard to distinguish at native
  size. All five Amiga digit previews were unchanged.
- Recomputed every local metric from 96 saved previews. Eight crops
  changed, all with higher S2 and lower edge error. Across all 48
  the mean S2 change was +0.172, edge MAE −0.573, contrast loss −0.609
  and excess +0.036. All-pair error rose 1.347, mostly on grungy.

### Held-out quality

[56 full frames](ink.csv) use the same eight test-suite images at each
setting. Reuse the 24 matching 16-color baselines from directional.csv.
The other pairs use the saved Release binary from the start of the pass.
Compare the CLI's decoded native S2 at default geometry. After tightening
the guards, reuse ties where the only change rejects more candidates.
Recheck the affected improvements. Six wins, 50 ties, no losses to two
decimals. Mean gain +0.187 including ties, median zero.

| Setting | Wins / 8 | Mean ΔS2 | Largest ΔS2 |
| --- | ---: | ---: | ---: |
| Lores one plane, Floyd–Steinberg | 0 | 0 | 0 |
| Hires one plane, Floyd–Steinberg | 0 | 0 | 0 |
| Lores one plane, Atkinson | 0 | 0 | 0 |
| Hires 16, Floyd–Steinberg | 0 | 0 | 0 |
| Lores 16, Atkinson | 1 | +0.163 | +1.30 |
| Lores 16, Sierra Lite | 3 | +0.490 | +3.24 |
| Classic CPC Mode 1, Floyd–Steinberg | 2 | +0.654 | +3.09 |

On 0331 the 16-color Lores score went from 27.98 to 29.28 with
Atkinson and 30.73 to 33.97 with Sierra Lite. CPC Mode 1 went from
−38.72 to −35.63 on 0331 and −41.06 to −38.92 on 0543. The plain
one-plane improvements seen on some examples and crops did not extend
to these held-out images.

### Verification and scope

- Release testing used the starting CLI and relinked builds with the
  changed encoder objects. After a Ninja dependency-file warning and a
  full rebuild, verified both modified objects byte for byte against
  the final CMake CLI and API builds. All 67 focused CTests passed.
  New score gates cover Atkinson monochrome grungy (−68.53 to −66.85),
  Hires 16 fantasy (36.67 to 37.52) and CPC Mode 1 fantasy (−54.88 to
  −51.63). The CPC photo result rose from −33.65 to −31.56.
- Hardware replay in the suite includes 16 independent ILBM decodes,
  covering monochrome, EHB, DPF, AGA 64–256, plain and Sliced HAM6/8,
  plus separate default Strips replay for HAM6, DPF and EHB. All six
  CPC and CPC Plus modes, SMS and Game Gear also passed their export
  checks. Additionally replayed the four full examples just listed.
  ILBM or raw CPC screen and ink bytes decoded to the same native pixels
  as the previews. The API matched each of those frames.
- Fifteen Asterix IFFs were byte-identical to the baseline, covering
  mono none, Bayer, opt-checker, zero strength, zero clamp, mono and
  Hires Sliced, Hires none, fixed and reserved colors, Lores 32,
  AGA 64–256 and EHB. The one-plane Strips preview also matched.
  The CLI declined IFF for Strips, so this comparison used PNG.
  Raw screen and palette files matched on CPC Mode 2, CPC Mode 1
  without dithering and CPC Plus Mode 1. Checked native CLI/API
  parity with strength 0.67 and clamp 0.055 in five additional cases,
  including Jarvis, Sierra Lite, Atkinson and Stucki.
- The extra searches use the same diffusion eligibility checks. No
  dispatch changes. The three affected paths are plain black and white,
  plain 16-color Amiga and classic four-ink CPC. No Makena shootout
  encode changed. Verified all 13 png2amiga entries against shootout.csv,
  descending order of all 35 rows, both narrative comparisons and
  preservation of the 22 external results. No duplicate timing runs.
- The prior release passed the manifest check. Recomputed the asset
  digests and checked the local comparison snapshots against 83500d3e
  and 43114991. Live loopback requests on ports 4173 and 4174 were
  blocked and the request for network access failed. The wrapper
  rebuilds and checks both WASM variants and switches the local
  previews after handoff. Verify the live manifests after the switch.
- Inventory smoke on the final CMake binaries matched native CLI and
  API pixels in all 135 survey.py cases on the 224×144 Asterix crop.
  This includes HAM6/8, Sliced, Strips and the non-Amiga families.
  It establishes parity only. Quality results here apply to the
  measured indexed settings. Packed GBA replay also passed.

### Cost and other kernels

Alternated baseline and final Release executables after the test runs.
Each time includes startup and one PNG encode of an unscaled crop.
Median elapsed time across eight cases rose from 0.490 to 0.587 s.
Median process CPU time rose from 0.580 to 0.693 s. These small groups
give an indication of cost on this machine.

| Cases | Median elapsed before → after (s) | Median CPU before → after (s) |
| --- | ---: | ---: |
| Three one-plane | 0.132 → 0.190 | 0.123 → 0.177 |
| Three 16-color | 0.574 → 0.650 | 0.743 → 0.861 |
| Two CPC Mode 1 | 5.081 → 5.308 | 15.019 → 15.387 |

Hires 16 Jarvis on space3 gained from 40.80 to 41.11 S2, with edge
MAE down from 15.55 to 11.82 and dark error from 7.47 to 6.38.
Block and RGB errors each rose by about 0.02. Hires 16 Atkinson on
grungy went from 80.45 to 80.53, with edge MAE down from 4.15 to
4.06 but excess up from 1.77 to 1.88. The other six tied. These
were one-plane Sierra Lite grungy, Jarvis photo and Stucki shooter,
Lores 16 Stucki fantasy and CPC Atkinson chuck29 and Sierra Lite
fantasy. The crops are saved alongside the other review files.

### Next step

- In regular 16-color output, test a joint fit of two nearby colors
  against the residual across the first refit. Try preserving the
  local mean at the same time. Check the Hires Asterix tie, fantasy
  brightness drift and 32-color ramps separately. Revisit chroma
  feedback on the AGA ties with a flat-region RGB check.
- For one plane, test moving dots along rather than across source
  contours in midtones. Measure checker energy separately in flat
  and textured areas. Try choosing phase per region on grungy and
  returning brightness only inside persistent dark or bright regions
  on chuck29 and space3.
- On classic CPC Mode 2 screen pairs by the reachable luma range of
  their mixture on each 8×8 tile before ranking by proxy error. For
  Mode 1 try grouping dark errors by source step size, so a reduction
  on smooth gradients cannot hide extra noise in faint repeated checks.
  Compare CPC Plus and the two-ink Thomson mode with the same fixture.

## 2026-12-13 · Fitting the colors of a finished diffusion pattern

Start at dfd8ceef (encoder 54302d16). The previous wrapper finished
its web build, manifest check and push. In regular indexed output the
existing pair and joint fits regenerate the index map after each palette
change. A single register change can move dots far from the feature
that motivated the change. Test fitting the final hardware colors while
holding the selected diffusion pattern fixed. Check strong steps, dark
texture and local brightness against that same winner. Start with Hires
16 Asterix, Lores 32 ramps and high-color AGA.

### Development trials

- For each unlocked register, try the 27 combinations of staying put
  or moving one hardware level in each channel. Estimate the change in
  squared sRGB error from the assigned pixels, mean color in each 8×8
  block and luma differences on strong steps. Choose all register changes
  independently, then score them together. Screen weights 0, 4 and 32
  on the block and step terms, and half or full residual correction.
  On eight crops each at 4, 8, 16, 32, 64 and 256 colors, 21 of 48 had
  at least one S2 win. Requiring no increase in strong-edge, dark-pair
  or block-mean MAE left six. No 16- or 32-color win survived. On the
  32-color ramps crop one variant cut excess contrast from 4.27 to
  1.81 but lost 0.022 S2. Reject this simultaneous update.
- Instead keep the map fixed and score one channel at a time, as in
  the earlier HAM6 Best experiment. Visit used, unlocked registers
  in palette order. Try each RGB channel one hardware level down and
  up from its starting value, skipping duplicates. Keep a move only
  above +0.001 decoded S2 with edge, dark and block error no higher
  than before the sweep. Recompute the reported perceptual error
  from the final displayed colors. The full Hires Asterix image gained
  0.412 S2 and edge error fell by 0.098. The center crop still tied.
- The AGA test used 64, 128 and 256 colors on Asterix, space3 and
  the digit target. All nine improved, from +0.45 to +0.92 S2. At
  256 colors on space3, 1,207 changes reached scoring and 239 were
  accepted. This is substantially more work than on the OCS palette.
  Reuse the prepared S2 reference. A future optimization could update
  only the detail sums of blocks and steps that touch the current
  index, checking the exact totals against a full recomputation.
- MSX2 SCREEN 5–7 use the joint and pair fits on RGB333 registers.
  The plain Amiga exchange and diffusion search also works on that
  grid. Before channel fitting, the unguarded search improved 11 of
  12 full examples with one tie. On SCREEN 5 Asterix, S2 rose 53.39
  to 53.74 but edge error increased 17.75 to 18.13. On fantasy it
  gained 6.74 but increased dark error. Require every new MSX2 trial
  to preserve the original edge, dark and local brightness errors.
  Then anchor channel moves to the surviving winner. Use 1/7 steps,
  compared with 1/15 on OCS and 1/255 on AGA. Leave SCREEN 2 cells
  and the SCREEN 8 fixed GGGRRRBB palette unchanged.

### Native detail

The first [41 paired crops](channels-detail.csv) use identical unscaled, opaque
224×144 RGB inputs, Floyd–Steinberg and the same seven center crops
plus detail_fixture.py at each of 4, 8, 16 and 32 colors. At each of
64, 128 and 256 use Asterix, space3 and the fixture. Hires at 16,
Lores otherwise. Reuse matching decoded baselines from the directional,
AGA and ink experiments after checking source pixels and all local
metrics. Use the starting Release CLI for the others. Kept the native
sources and previews in `build/encoding-quality/dfd8ceef-channels`
locally. Recomputed all metrics with details.py from the saved previews.
Nine analytical tests passed.

| Colors | Wins / cases | Mean ΔS2 | Δ edge MAE | Δ loss | Δ excess | Δ dark MAE | Δ block MAE | Δ RGB MAE |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 4–32 | 15 / 32 | +0.205 | −0.310 | −0.175 | −0.135 | −0.118 | −0.033 | +0.083 |
| 64–256 | 9 / 9 | +0.611 | −0.010 | −0.016 | +0.006 | −0.003 | −0.001 | +0.016 |

- Include ties in the means. Omit empty dark masks from dark means.
  No crop increased strong-edge, dark-pair or block MAE. Contrast
  loss rose in seven, excess in twelve, all-pair error in ten and RGB
  MAE in 21. On 32-color Asterix, S2 rose 71.67 to 72.85 and block
  error fell 0.61 to 0.57. The dots remain visible in the red fill.
  Hires fantasy recovered some local brightness (1.081 to 1.052)
  while RGB MAE rose from 9.46 to 9.60.
- At eight colors the fixture gained 1.76 S2. Step error fell from
  14.66 to 14.39 on digits, 15.10 to 14.89 on horizontal rules,
  13.91 to 13.75 on vertical rules and 16.61 to 16.24 on checks.
  Dark digits improved from 5.74 to 5.62. Dark checks stayed at 5.61
  and remain hard to read. A blue tint is visible in the midtones.
  RGB MAE rose from 10.26 to 10.61. Hires digits went the other way
  (6.83 to 6.86) despite the better frame score. At AGA 64, digits
  rose from 2.35 to 2.38 and horizontal rules from 1.45 to 1.48.
  At AGA 256, vertical rules fell from 0.81 to 0.80. Dark digits,
  rules and checks all tied there.
- Lores 32 ramps rose from 66.53 to 66.55 and block error fell from
  0.80 to 0.76. Excess stayed at 4.27. In a separate decoded PNG
  experiment try moving both (238,17,0) and (204,0,0) to other nearby
  grid colors. Combine red levels 221/238/255 and 204/221 respectively
  with green and blue 0/17. Require distinct new colors and both
  entries to change. Of 33 pairs passing the three guards, the best
  scored 66.51 with 1.81 edge error using (238,0,0) and (204,0,17).
  The same CLI --score-vs comparison on the unmodified PNG gave
  66.54. Use that control for this test since decoding the bytes back
  to linear RGB changes the last decimal. Reject the paired update.

### Other kernels and MSX2 detail

The last ten rows of channels-detail.csv add five more Amiga settings
and five native MSX2 cases. Checked all saved previews again. Alternated
CLI order and measured child CPU time for one PNG including startup.
Builds ran concurrently. Median CPU time rose from 1.31 to 1.48 s on
these Amiga crops and 0.64 to 1.55 s on MSX2. This small timing sample
does not include AGA 128 or 256.

- Hires 16 Jarvis space3 gained 0.50, Lores 32 Stucki Asterix 0.18,
  Lores 8 Atkinson chuck29 1.03 and AGA 64 Jarvis fantasy 0.41 S2.
  Lores four-color Sierra Lite shooter tied. On chuck29 the three
  dark pairs still have large error (41.36 to 38.95). All-pair
  error increased from 10.52 to 10.70 on this crop.
- For MSX2 use 256×212 center crops on SCREEN 5. Reflect the fixture
  at the right and bottom edges to fill 256×212 on SCREEN 5 and
  512×212 on SCREEN 6 and 7. Measure regions on the original upper
  left 224×144. The encoder includes partial bottom blocks by area,
  whereas details.py reports only complete blocks.
- SCREEN 5 Asterix gained 10.37 S2. Strong-edge error fell 18.16 to
  13.98, with less loss but more excess (6.53 to 6.83). Dark error
  fell 8.53 to 3.53. The pale fill on the left has more dots and
  the bottom green strip looks darker. Fantasy tied. SCREEN 5 digits
  gained 10.43 S2. All eight region measurements improved, including
  dark digits (20.75 to 16.24) and dark checks (28.26 to 21.29).
  A dark teal background is visible in place of gray.
- SCREEN 6 digits tied. On SCREEN 7 they gained 7.04 S2. The four
  dark regions improved but the four brighter regions worsened.
  Digit error rose 14.42 to 14.59 and checks 15.24 to 15.28. RGB
  MAE rose 14.20 to 14.70. A guard on the combined average does
  not guarantee preservation of each feature.

### Full frames

[69 paired encodes](channels.csv) at default geometry. The first 57 are
held-out Amiga frames using the same files and flags as regular.csv
(four colors), directional.csv (8 and 32), ink.csv (16) and aga.csv
(64–256). Reuse the latest matching candidate column in each case.
For AGA use the first three sorted filenames at each depth. Compare
with the Release channel trial. The integrated version also recomputes
the reported quantization error after a change. That update does not
change the preview. The final 12 rows are MSX2 development examples
using the starting binary and the integrated guarded search.

| Mode | Wins / cases | Mean ΔS2 |
| --- | ---: | ---: |
| Lores 4 | 2 / 8 | +0.083 |
| Lores 8 | 6 / 8 | +0.498 |
| Hires 16 | 5 / 8 | +0.353 |
| Lores 32 | 6 / 8 | +0.290 |
| Lores 16 Atkinson | 4 / 8 | +0.471 |
| Lores 16 Sierra Lite | 3 / 8 | +0.246 |
| Lores AGA 64 | 3 / 3 | +0.557 |
| Lores AGA 128 | 3 / 3 | +0.717 |
| Lores AGA 256 | 3 / 3 | +0.753 |
| MSX2 SCREEN 5 | 3 / 4 | +4.393 |
| MSX2 SCREEN 6 | 4 / 4 | +2.358 |
| MSX2 SCREEN 7 | 3 / 4 | +1.723 |

Rows without a named kernel use Floyd–Steinberg. No losses at CLI precision.
Across the held-out images the mean was +0.379 and median +0.27 S2.
On 0376 Hires rose 22.94 to 24.64 and Atkinson 31.00 to 32.71.
On MSX2 space3 gained 12.11 on SCREEN 5 and 5.01 on SCREEN 6.
The latter still scored −48.50. On SCREEN 7 fantasy gained 6.57.
Asterix on SCREEN 5 gained 0.60 with the guard, more than the
unguarded trial. Keeping a different intermediate palette changed
subsequent searches.

### Scope and verification

- Code inspection places the new Amiga sweep after the existing
  searches for plain, opaque automatic indexed output. It excludes
  EHB and leaves monochrome, HAM6/8, Sliced and Strips untouched.
  For MSX2 the extra search runs after the earlier RGB333 fit and
  before VRAM packing. The same positive-strength, positive-clamp
  checks apply to the five diffusion methods. No mode dispatch change.
- The eight-color fixture regression failed on the baseline and passed
  after the change. Independently decoded six integrated CLI ILBMs
  with the bitplane reader against saved trial pixels. Checked 8–256
  colors including Hires 16. Also replayed the BLOAD screen files on
  space3 for SCREEN 5, 6 and 7. Parsed the end address, palette bits
  and packed indices and compared each RGB byte to the native preview.
- Twelve IFFs were byte-identical to the baseline, covering monochrome,
  none, ordered and checker patterns, zero strength or clamp, two
  Sliced paths, fixed and reserved colors, AGA without diffusion and
  EHB. The 4-plane Strips PNG matched too. Unchanged MSX screen files
  covered SCREEN 5 none, 6 Bayer, 7 opt-checker and 8 default.
- Ninja recovered a truncated dependency file and rebuilt the targets.
  The first link mixed objects from before and after the header change
  and failed on the changed signature. Rebuilt both Release targets
  with the final sources. Checked the four objects borrowed for the
  early MSX2 and export measurements byte for byte against the CMake
  CLI, then checked the entire executable code section. All matched.
  The final eight-color fixture emitted the same 32,256 chunky indices
  as the baseline despite its higher S2. PSNR fell 30.94 to 30.15 dB.
- All 66 focused CTests passed. They include four new regressions,
  16 ILBM replay cases covering plain and Sliced HAM6/8, DPF, EHB
  and indexed depths, three default Strips replays (HAM6, EHB and
  DPF), GBA export and the MSX VRAM contract. The latter tests
  opt-checker. The three space3 replays above cover the changed
  diffusion path separately. Native CLI/API pixels also matched
  in seven custom cases at strength 0.67 and clamp 0.055 including
  Jarvis, Stucki, Sierra Lite and Atkinson.
- The final Release CLI and API matched in all 135 survey.py cases
  on the 224×144 Asterix crop. This smoke coverage includes HAM6/8,
  Sliced, Strips and non-Amiga families. Only the indexed Amiga
  and MSX2 cases measured above have new quality results.
- Recomputed asset digests and checked the comparison snapshots
  against the committed manifests for dfd8ceef and 83500d3e. The
  sandbox blocked loopback and the access request failed, so live
  URLs could not be verified. Check ports 4173 and 4174 after the
  wrapper builds both WASM variants, checks the production release
  and switches the previews. No generated files in this handoff.

### Makena shootout and cost

The [four affected rows](shootout.csv) use the cached 320×213
tools/shootout target. Checked the source SHA-1 stamp and byte
identity of target.png with the previous AGA run. Used the same
PNG arguments and timer, skipped IFF, and ran psnr.py with its
external SSIMULACRA2 on those previews only. Verified the ordering
of all 35 README rows, both comparisons and agreement with the
13 CSV entries. Kept all 22 external measurements and the nine
unaffected png2amiga rows.

| Makena | S2 before → after | PSNR dB before → after | Elapsed s before → after |
| --- | ---: | ---: | ---: |
| Lores 32 | 57.53 → 58.67 | 23.33 → 23.18 | 1.40 → 2.33 |
| Lores 32 Best | 60.08 → 60.08 | 22.61 → 22.61 | 65.28 → 65.74 |
| AGA 256 | 86.75 → 87.32 | 29.19 → 29.19 | 6.06 → 17.66 |
| AGA 256 Best | 86.87 → 87.54 | 29.11 → 29.10 | 16.08 → 38.85 |

These are times from different sessions. The sweep may run up to
six detail checks per used unlocked register, with a full S2 score
for each passing change. AGA Best repeats the search on competing
palettes. Keep the measured gains and investigate exact incremental
scoring. The previous SIMD bundle occupied 3,625,713 bytes of a
3.6 MiB allowance, leaving about 146 KiB. The existing allowance should suffice.

### Next step

- The 32-color Best tie suggests another test. Inspection of api.cpp
  shows that the ordinary candidate gets the fit but the competing
  population winner and the separate jitter sweep can win without
  it. Try fitting just the winning OCS Best pattern after selection.
  Exclude reserved and transparent pixels and do it before pinning
  or update all remappings. Test against the unchanged Best winner.
- To reduce AGA scoring time without approximating the decision, cache
  which horizontal and vertical pairs and 8×8 blocks use each register.
  A pair using the edited register twice has an invariant difference.
  A block's signed error changes by the count of that index times its
  luma change. Then investigate sharing unchanged S2 filter regions.
- Try a second phase of red ramp diffusion with one endpoint pinned
  to the source and alternate mixtures on the preceding step. A
  palette-only correction cannot split the 1,799 decoded pixels
  sharing the (238,17,0) register in this crop. Compare 32-color
  ramps, Hires digit contrast and dark repeated regions separately.
- On SCREEN 7 separate dark and midtone gradient checks for thin
  strokes. Test changing the RGB333 channel order and a coupled
  green/blue move to reduce the shadow tint on SCREEN 5. Contrast
  this with SCREEN 8's uneven blue spacing. For the latter try
  scaling blue feedback by the distance between the reachable
  levels. Keep the fixed 256-code replay ramp.

## 2026-12-14 · OCS Best winners and regular Atari palettes

Start at 6c8eee86 (encoder ef525c85). The prior wrapper verified the
release manifest and origin/main. Reuse the full-frame abe87528 HAM6
Strips measurements on the web images at width 320 with Atkinson and
default swaps. Fantasy rose 79.25 to 79.67 and photo 66.99 to 67.22 S2.
No new HAM search in this pass.

Inspect the four-way OCS Best selection and fit the winning diffusion
pattern when it missed the previous channel search. Separately test the
MSX2 guarded search on STF and STE Low and Medium. The Degas writer
rotates STE nibbles in the opposite direction from Spectrum. Verify
exported words and bitplanes independently of the preview.

### Baseline hardware replay

The [STE register layout](https://alive.atari.org/alive6/tt3.php)
puts the least significant bit at bit 3 of each nibble. The old Degas
writer moved the most significant bit to bit 0 instead. Independently
unpack the screen as groups of big-endian words, plane zero first. Use
a lookup table for each nibble. On the reflected digits fixture every
STE pixel differed from the preview at both resolutions. Low scored
−174.29 when replayed against the source with --score-vs, compared with
60.24 reported for the preview. Medium scored −288.25 versus 14.58.

STF revealed a second problem. Its exported registers were correct,
but render_preview snapped the RGB333 colors again onto Amiga RGB444.
On the Low fixture 60,788 of 64,000 pixels differed. The file scored
40.42, the preview 39.64. Use the actual register values for STF
comparisons. This affects even fixed palettes and disabled diffusion.

### Comparison design

Use 224×144 opaque center crops with --no-scale for OCS Best. For
Atari use 320×200 and 640×200 with --no-scale. Center crop each source,
reflect at the right or bottom when it falls short, and reflect the
lettering fixture from its original top left. This avoids a padding
border in the reference. Keep native PNGs locally under
`build/encoding-quality/6c8eee86-winner`.

For Atari compare the two actual files as well as the two intended
palettes. To isolate the STE search, rotate each old register nibble by
two bits to correct the writer, keeping the file's index map. Verified
that these corrected pixels exactly matched all 14 old Floyd–Steinberg
previews. Use --score-vs on decoded PNGs on both sides. STF uses the
actual Degas data throughout. Keep S2 for the original files separately.
Use details.py on the same source and native output, including both
contrast loss and excess. Avoid interpreting dither noise as definite
ringing. For OCS use the CLI's native frame score and the decoded PNG
for detail. Nine analytical metric checks passed.

### Code paths and first checks

- OCS Lores and Lores Interlace Best already compare the plain
  candidate to a population search, a jitter sweep and sometimes a
  constrained seed. When the population or sweep wins at 2–5 planes,
  reuse the channel fit without changing the bitplanes. Keep locked
  black fixed. Skip pins, explicit locks, reserves and transparency.
  Leave the plain winner alone since its palette has already been fit.
- STF and STE Low and Medium now try the residual exchange and
  diffusion variants on the original hardware grid. Protect strong
  steps, dark pairs and local brightness throughout, then try fixed
  pattern channel moves against the resulting winner. The CLI and API
  share this decision. Both new searches are for automatic palettes
  with positive strength and clamp and one of the five supported
  diffusion methods. The separate Degas packing and STF preview
  fixes apply regardless of the dither.
- At (720,496) on Asterix, a 96×64 OCS Best crop at 32 colors
  improved 79.05 to 79.25. Replayed both ILBMs against the indexed
  output and CMAP. The 6,144 indices were identical. Loss fell from
  7.095 to 7.046 but excess rose from 6.979 to 7.023. Edge MAE
  fell 14.074 to 14.070. All-pair MAE rose 7.037 to 7.038.
- On STE Low the fixture improved 60.24 to 61.51. In the original
  224×144 area digit error fell 7.12 to 6.31, horizontal rules 6.05
  to 4.46, vertical rules 7.32 to 6.53 and checks 9.63 to 9.15.
  Dark vertical rules worsened 3.84 to 4.07. The lower rows retain
  a colored dot pattern on a nearly black background. On STE Medium
  checks worsened 23.15 to 23.58 despite a 1.77 S2 gain.

### Measured quality

[All 39 pairs](winner-detail.csv). The flags column follows --mode.
Every case uses --no-scale. The s2 columns compare intended colors.
The hardware columns include the old STE packing error and cover
Degas files only. The detail columns compare intended colors to
isolate palette and diffusion changes. Average each image equally,
including ties. Exclude fewer than 100 dark pairs from dark means.

| Mode | Wins / cases | Mean ΔS2 | Δ edge MAE | Δ loss | Δ excess | Δ dark MAE | Δ block MAE | Δ RGB MAE |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| OCS Best | 3 / 7 | +0.223 | −0.022 | −0.015 | −0.007 | −0.056 | −0.011 | +0.045 |
| STF Low | 6 / 7 | +6.581 | −2.129 | −1.232 | −0.897 | −1.793 | −0.502 | −0.361 |
| STE Low | 7 / 7 | +3.491 | −2.320 | −1.855 | −0.465 | −0.565 | −0.341 | +0.052 |
| STF Medium | 3 / 7 | +1.609 | −0.167 | +0.028 | −0.195 | −0.638 | −0.450 | −0.032 |
| STE Medium | 6 / 7 | +3.393 | −1.820 | −1.762 | −0.058 | −1.765 | −1.917 | −0.382 |
| Atari other kernels | 4 / 4 | +1.573 | −1.411 | −1.012 | −0.399 | −1.554 | −0.558 | −0.093 |

- OCS Best gained 1.04 on Asterix and 0.36 on fantasy at 32
  colors, and 0.16 on space3 at 16. Strong-edge error on Asterix
  fell 11.82 to 11.74 and dark-pair error 4.08 to 3.80. Fantasy
  RGB error rose 8.07 to 8.38. The eight-color fixture, Jarvis
  chuck29, four-color Atkinson shooter and 32-color ramps tied.
  The last still has 4.27 excess. Fitting just the selected pattern
  does not address the missing transition on this ramp.
- On the 32 Atari cases S2 rose by 3.494 on average. The four
  alternate kernels gained 1.28 on Atkinson, 1.44 on Jarvis, 1.30
  on Stucki and 2.27 on Sierra Lite. No increase in edge, dark
  or block error. STF Low Asterix rose 33.13 to 46.42 with fewer
  cyan dots in the shadows. The green strip looks more yellow.
  STF Low digits and dark digits improved 14.70 to 12.24 and
  15.05 to 10.66. STF Medium digits tied with high errors.
- Atari contrast loss increased in one case (STF Medium space3,
  17.35 to 17.96), excess in five, all-pair MAE in six and RGB MAE
  in eight. On STE Low ramps S2 rose 2.28 to 18.15 and loss fell
  10.25 to 3.04. Excess rose 1.24 to 2.47. The gray ramp has
  conspicuous zigzags. Protecting combined error leaves room to
  exchange some excess contrast for less loss.
- Measured child CPU time including startup on the 16 Atari pairs
  with timing on both sides (fantasy, shooter and chuck29 at four
  settings plus the alternate kernels). Median time per Degas
  encode rose from 0.67 to 1.59 seconds. Compilation and other
  encodes ran concurrently. Keep the gains.

### Verification

- Native Apple Clang Release. Ninja recovered a truncated dependency
  file. The first build had already begun compiling the CLI before
  the STF preview correction. The Atari measurements decode its
  Degas bytes directly. The OCS trials used the updated fit object
  from the API target with the CLI link command. Rebuilt both targets
  from the final C++ sources. Rechecked all four alternate-kernel
  files against the updated CLI preview. Every pixel matched. The
  locally linked CLI for this check had the same code and constant
  sections as the final CMake CLI.
- Replayed the final CLI's 224×144 OCS Best Asterix ILBM against the
  saved 74.67 trial preview. Verified RGB444, black slot zero and
  agreement of every CMAP lookup with the chunky index file.
- Checked ten Atari bypasses including disabled diffusion, opt-checker,
  Bayer, zero strength or clamp, an external palette, reserves and both
  monochrome modes. Compared raw files, correcting only the known STE
  nibble rotation on the baseline. All matched. Independently replayed
  the eight color files against their final CLI previews.
- Twelve more files matched the baseline byte for byte. They covered
  OCS Best with disabled diffusion, locks, reserves, pins or zero
  strength, Lores monochrome, Sliced and Strips, 64- and 256-color
  AGA, EHB and MSX2 SCREEN 5. Five CLI/API comparisons at explicit
  0.67 strength and 0.055 clamp matched, including OCS Best and four
  Atari kernels. These are parity and bypass checks.
- All 68 selected CTests passed, including five new regressions,
  16 ILBM replays (plain and Sliced indexed, DPF, EHB and HAM
  variants), three default Strips replays (DPF, EHB and HAM6) and
  four new Degas replays. Also checked the independent Degas decoder
  on hand-built ascending gray ramps for all eight or sixteen levels.
- The pre-release comparison snapshots for 6c8eee86 and dfd8ceef
  matched the committed manifests and recomputed asset digests. The
  sandbox blocked loopback and the approval request failed. Live URLs
  on ports 4173 and 4174 remain unverified. The heartbeat wrapper
  rebuilds both WASM variants and updates the comparison sites after
  this handoff. The prior SIMD binary occupied 3,630,268 bytes.
- All 135 survey.py CLI/API comparisons matched on the final Release
  binaries with the 224×144 Asterix source. That inventory includes
  HAM6/8, Sliced, Strips and the non-Amiga families. This is smoke
  coverage. Only the cases measured above and Makena below have
  new quality data.

### Makena shootout

Only Lores 32 Best changed. Checked the Makena source SHA-1 stamp
and byte identity of the cached 320×213 target with the previous
run. Used the tools/shootout PNG command and timer, skipped IFF,
and used its psnr.py and external SSIMULACRA2 for this row alone.
S2 rose **60.08 to 60.56**, PSNR fell 22.61 to 22.50 dB and elapsed
time went from 65.74 to 68.27 seconds across sessions. Verified that
the external metric inputs equal the native pixels. Strong-edge MAE
fell 12.728 to 12.668, loss 6.690 to 6.641 and excess 6.039 to 6.027.
Dark-pair MAE stayed at 10.346. All-pair MAE rose 9.703 to 9.713.
Checked all 35 README rows in descending S2 order, both narrative
comparisons and the 13 [CSV entries](shootout.csv). Preserved 12
unaffected png2amiga rows and all 22 external rows.

### Next steps

- Start with the four-color STF Medium ties. Try replacing the weakest
  register with one of the eight RGB333 neighbors of a residual
  centroid. Test the pair of slots with the largest shared residual
  on the dark digit strokes, then redither with the original kernel.
  Keep the original result eligible. Include the STE Medium checks.
- On OCS 32 ramps and STE Low ramps, try damping feedback only on the
  darker side of a saturated color step. Measure both directions on
  mirrored crops. Test an excess limit separately from total edge MAE
  so a reduction in lost contrast cannot hide new ringing. Compare
  with high-color AGA and two-color regular output on the same inputs.
- Audit the VGA 6-bit DAC path next. Its plain preview also passes
  through the chipset-dependent renderer. Decode a register ramp and
  planar graphics against the CLI and API before trying palette moves.
  For Sliced and Strips, test a fixed-pattern color change across
  the actual lifetime of a register, starting with the Lores Asterix
  and EHB space3 edge regressions. Include Copper replay.

## 2026-12-14 · VGA planar and chunky indexed output

Start from 09edd7ad (encoder 67891e48). The previous wrapper verified
the web assets and origin/main. The worktree and wrapper input list
were clean. Reuse the HAM6 Strips follow-up at 320 pixels, Atkinson
and default swaps. Between 360bb4af and abe87528, web fantasy.jpg
went from 79.25 to 79.67 and photo.jpg from 66.99 to 67.22 S2.

### Inspection and baseline replay

- VGA 10h and 12h pass their RGB666 palettes through the plain
  preview renderer. With the default chipset this rounds them again
  to Amiga RGB444. Mode 13h looks up the final colors directly.
  Planar locks and reserves also go through the OCS quantizer
  before DAC conversion. Test these separately from automatic fits.
- Decode the four contiguous planes of a 640×350 or 640×480 raw file
  in order from bit zero, high pixel bit first in each byte. For
  320×200 Mode 13h read one index per pixel. Validate the length and
  the 16 or 256 six-bit DAC triples, expanding each channel by
  copying the top two bits to the bottom of the byte.
- On the 10h digits fixture 223,973 of 224,000 baseline preview pixels
  differed from the exported image. The preview reported 47.51 S2.
  The file scored 54.90. Compare decoded files on both sides using
  the same baseline --score-vs so the preview fix gets no credit.

### Experiment

Test the guarded automatic palette search on the six-bit grid. Start
with the existing joint and pair fits. For planar output try residual
exchanges and alternative ways of diffusing luma and chroma. For
chunky output try splitting a high-error register and merging a cheap
pair. Both compare lightness and feedback variants, then try one DAC
step in either direction per channel with the winning indices fixed.
Require a decoded S2 improvement over 0.001 and protect strong steps,
near-black pairs and local tone. Use only the five regular diffusion
kernels with positive strength and clamp. Keep the mask of fixed slots.

The baseline replay differed from the reported S2 by +1.26 to
+27.97 on the 21 planar cases, including other kernels. The ten chunky
comparisons agreed within 0.01. Pipeline inspection explains the
difference. Depth eight selects the AGA fallback so its locked colors
avoid OCS rounding. Its final DAC snap still occurs after deduplication.
On both planar locked ramps 36 of 45 channel values differed from the
requested DAC values. The reserved #0c799a became (4,29,38) instead of
(3,30,38). Snap to VGA before palette assembly for all three modes.

### Spare register trial

Count distinct indices in the baseline 13h files. The digit target
used 72 slots, chuck29 113, grungy 21 and ramps 57. Shooter used
all 256. Test filling unused, unlocked slots in one pass. Group
source pixels by nearest DAC code and sum squared sRGB error against
the current assignments. Skip represented colors and sort by decreasing
loss, breaking ties by increasing code. Compare fresh diffusion on
this palette with the unchanged frame.

In a development driver starting from the exported baseline palette
and indices, compare the default picker, three OKLab feedback gains
and three separate lightness gains using the opsin approximation.
The best eligible candidates raised grungy from 83.65 to 94.80,
ramps from 79.74 to 89.51, chuck29 from 84.23 to 88.22 and fantasy
from 82.13 to 85.29. All seven alternatives on digits would have
improved S2 (up to 89.97 from 86.14) but failed the detail checks.
Do not weaken the checks. Keep the weighted OKLab picker at unity
feedback and the separate lightness picker with gains 1 and 0.5.
Test these after the other decision rules, using the original unused
slots, before the final channel moves.

### Explicit settings

Code inspection found two issues specific to the separate 13h API
branch. It quantized even when supplied a palette and missed the
post-dither pins. Route supplied palettes through the common path,
keep VGA DAC order, apply reserve colors and retain chunky indices
for export. Validate automatic locks and pins and apply pins after
the search. Reject an empty candidate set after reserved slots and
transparency are excluded. Test a five-color supplied palette, a lock,
a reserve and a pin against both interfaces.

The local native-size source and replay PNGs are in
`build/encoding-quality/09edd7ad-vga`. Use --no-scale on a centered
crop, reflecting on the right and bottom if smaller than the screen.
Use photo.jpg and the PNG examples. Reflect the unscaled digits
fixture from its top left. Use the same lossless source PNG for both
builds, the score reference and details.py. The 350-line case has
a partial last block row. The encoder guard includes those six lines
weighted by area and details.py counts complete 8×8 blocks only.

### Detail observations

On the unreflected 224×144 portion of the digit target, measure
horizontal and vertical luma differences within the regions in
detail_fixture.py. These include weak steps which fall outside the
strong-edge test.

| Mode | Digits | Horizontal line | Vertical lines | Checker | Dark digits |
| --- | ---: | ---: | ---: | ---: | ---: |
| 10h | 7.31 → 7.09 | 4.55 → 4.74 | 6.56 → 6.32 | 10.19 → 10.01 | 4.25 → 4.22 |
| 12h | 8.16 → 8.14 | 6.01 → 5.96 | 8.30 → 8.22 | 11.04 → 11.02 | 4.22 → 4.22 |
| 13h | 3.25 → 2.81 | 3.19 → 2.63 | 2.33 → 2.07 | 3.95 → 3.70 | 1.71 → 1.77 |

Dark checker error on 10h increased from 5.76 to 5.97. On 13h dark
horizontal strokes also suffered a small increase from 1.79 to 1.84.
Aggregate dark error can conceal individual regions with worse
legibility. Looking at the native 13h images, the bottom bands of
the fixture are still hard to read. Asterix has a subtle change in
the stipple on the face. Its 13h RGB MAE rose by 0.59 even as edge
and shadow errors fell.

### Measured quality

[31 decoded file pairs](vga-detail.csv) compare the 09edd7ad Release
binary with the trial. The s2 columns come from replay. The reported
columns retain the CLI preview scores for comparison. All trial
scores agree with replay to 0.01. Each mode used Floyd–Steinberg
(fs) on nine inputs. Four more runs used Atkinson on 10h Asterix,
Sierra Lite on 10h digits, Jarvis on 12h space3 and Stucki on 13h
shooter. No other dither overrides. These are native screen sizes,
with no simulated CRT or pixel aspect correction in the scores.

| Mode | Wins / cases | Mean ΔS2 | Δ edge MAE | Δ loss | Δ excess | Δ dark MAE | Δ block MAE | Δ RGB MAE |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 10h | 8 / 9 | +1.338 | −0.773 | −0.296 | −0.477 | −0.307 | −0.144 | +0.315 |
| 12h | 8 / 9 | +1.379 | −1.229 | −1.110 | −0.119 | −2.309 | −0.091 | +0.067 |
| 13h | 9 / 9 | +4.298 | −0.727 | −0.371 | −0.356 | −0.174 | −0.026 | −0.069 |
| Other kernels | 4 / 4 | +1.843 | −0.128 | −0.055 | −0.072 | −0.533 | −0.171 | −0.128 |

- Mean gain was 2.274 S2, with 29 wins and two ties on planar
  chuck29. No aggregate strong-edge, dark-pair or block-mean error
  increased. Dark means exclude crops without dark pairs. Take care
  with 12h grungy. It has only five such pairs and accounts for
  most of the apparent dark improvement at that resolution.
- Three increases each in contrast loss and excess, at most 0.014
  and 0.061 respectively. The largest increase in excess was on
  12h grungy, where loss fell from 3.50 to 3.08. Excess includes
  dither noise and does not establish ringing by itself.
- All-pair step error rose on three images. On 10h and 12h ramps
  it rose by 0.95 and 0.77 even though the strong steps improved.
  RGB MAE rose on 13 images, most on 10h fantasy (+0.98). In
  contrast, 13h ramps went from 79.74 to 90.92 S2, dark-pair error
  fell from 0.283 to 0.093 and strong steps stayed exact.

### Isolating the refill

Link the same trial without the spare-slot candidate and replay four
13h files. With the rest of the guarded search and channel moves in
place, the refill increased S2 from 80.22 to 90.92 on ramps, 85.84
to 95.27 on grungy, 87.29 to 89.13 on chuck29 and 84.60 to 86.26
on fantasy. The blue bands of the ramp and gray surface of grungy
have less speckle. On chuck29 the number of indices in use went
from 112 to 255. Shadow error rose from 1.76 without the refill to
2.12 with it, still below the original 2.42. Keep the improvement
against the released baseline. In future try ranking missing DAC
colors within the shadow and highlight groups separately.

### Verification

- Nine analytical tests of the metrics passed. Rechecked all 62
  decoded PNGs against the CSV. The independent VGA decoder replayed
  hand-built ascending indices in all three layouts and rejected short
  files, extra bytes and out-of-range channels. The trial reproduced
  the locked ramps and their reserve values exactly.
- The trial matched 12 baseline VGA raw files byte for byte. These
  cover none, opt-checker, Bayer, zero strength, zero clamp, a
  supplied palette and reserves. Replayed all seven planar bypasses
  against the corrected preview. Also checked identical outputs for
  monochrome, 16-color Hires, AGA at 64/128/256, EHB, HAM6/8,
  Lores Sliced and Strips, STF Medium, SCREEN 5 and EGA Hi.
- All 135 survey.py CLI/API paths matched on the final binaries
  using the 224×144 Asterix crop. This is preview smoke coverage
  across the mode inventory, including Sliced, Strips and HAM6/8.
  The measured gains above apply only to the decoded VGA files.
- On the final native builds all 57 focused CTests passed. These
  include the three [VGA replay tests](check_vga.py), the quality
  floors for digits and 13h ramps, 16 Amiga ILBM replays (including
  HAM6/8 and Sliced) and default Strips replays for DPF, EHB and HAM6.
  The Amiga checks here are regression and export coverage.
- All three modes passed additional API ramp tests. Compared the
  API render to the CLI raw replay on Asterix with a locked slot,
  0.67 strength, 0.055 clamp and Sierra Lite, Jarvis or Stucki
  respectively. Every pixel matched. Also checked a short supplied
  palette, including its DAC order, chunky indices and pin. Both
  interfaces rejected a short palette with all entries reserved.
- No Makena shootout path changed. Reused all external metrics and
  the 13 png2amiga rows. Verified all 35 README rows in descending S2
  order and both narrative comparisons against the table. No duplicate
  IFF timing or shootout run.
- Both local comparison snapshots (09edd7ad and 6c8eee86) matched
  their committed manifests and recomputed asset hashes. Loopback was
  blocked and the approval request failed, so the live sites could
  not be checked. The wrapper updates ports 4173 and 4174 after the
  WASM builds, smoke tests, manifest verification and push. The prior
  SIMD binary was 3,629,867 bytes.

### Cost and reproducibility

The first build recovered a truncated Ninja dependency file. While
the API target compiled, linked a trial CLI with the Release link
command and the updated indexed_refine object. That object was byte
identical to the final CMake object. The later API palette and pin
handling and empty-candidate checks do not affect these opaque
automatic encodes. Rebuilt both targets after those edits.

On the final CLI, time the following four pairs in alternating order,
including startup and writing the raw file. Both sides of each pair
matched the corresponding benchmark bytes exactly. Median child CPU
time rose from 2.39 to 9.35 seconds. Other tests ran concurrently.
The full 30 pairs with both wall times recorded during compilation
had medians of 7.66 and 17.03 seconds. Load differed between builds.

| Screen and source | Baseline CPU (s) | Trial CPU (s) |
| --- | ---: | ---: |
| 10h Asterix | 3.06 | 7.37 |
| 12h space3 | 4.67 | 13.29 |
| 13h chuck29 | 1.72 | 11.33 |
| 13h ramps | 1.00 | 5.20 |

### Next experiments

- Start with the AGA 256-color digit fixture. The cached channel-fit
  crops have 63, 127 and 191 distinct displayed colors at depths
  6, 7 and 8. Asterix and space3 use all colors at each depth.
  Inspect the actual indices and locks before assuming an unused
  color is a free slot. Test spare-slot filling on the grid of
  byte RGB values, including a separate ranking on weak dark steps.
  Compare against the finished channel fit to keep its wins eligible.
- For fully occupied 64–256 color palettes, rank several low-cost
  merges at once, penalizing pairs that occur on opposite sides of
  a thin stroke. Test a batch of 2–4 replacements from the residual
  ranking on VGA shooter and the full AGA cases. For 4-color STF
  Medium try the neighboring RGB333 replacements proposed above.
- For the planar ramps and OCS 32-color ramps, distinguish high
  frequency noise in flat bands from lost contrast at the steps.
  Try reducing only the component of feedback that would reverse
  a weak source gradient. Test both directions on mirrored bands,
  two-color output and the dark text fixture before generalizing.
- Rotate to GBA Mode 4 next for a non-Amiga replay. Count duplicated
  BGR555 words and unused slots after the existing joint fit. Keep
  the Mode 3 and 5 direct-color results separate. The Sliced Lores
  Asterix and EHB space3 lifetime fits still need Copper replay.

## 2026-12-14 · GBA Mode 4 and spare AGA registers

Baseline 6bd70f84 (encoder 5754c494). The previous wrapper completed
the web checks and verified origin/main. No pending release or dirty
inputs. Reused the 320-pixel HAM6 Strips follow-up with Atkinson and
default swaps from 360bb4af to abe87528. The two web examples scored
79.25 → 79.67 on fantasy.jpg and 66.99 → 67.22 on photo.jpg.

### Inspection and initial replay

The common GBA Mode 4 pipeline runs a joint fit and pair search on a
256-entry BGR555 palette. It has no equivalent of VGA's refill after
snapping. Modes 3 and 5 are packed direct color and cannot use it.
In the Mode 4 baseline, the raw 240×160 digit pattern used 70 indices
and the companion palette contained 71 distinct words. Ramps used 42
indices, grungy 16, fantasy 172 and space3 252. Unused slots may be
locked. Exclude those before ranking missing colors. Test regular AGA
against its finished channel fit as a separate experiment.

### Development screen

Using the decoded baseline indices and palette, compare the existing
VGA ranking (sum of squared sRGB error per missing hardware code)
with three alternatives. Multiply the cost of samples below 32 luma
by 12, or add six times the squared luma step error to the left and
above, either on dark pairs only or on all pairs. For each palette
try ordinary diffusion, OKLab lightness weight three with feedback
1 or 0.5, and separate opsin feedback 1 or 0.5 with chroma gain 1.4.
Require higher S2 and no increase in strong edge MAE, dark pair MAE
or 8×8 brightness error. These are screening scores before integration.

- On GBA fantasy the best eligible scores in that order were 87.32,
  86.40, 86.64 and 87.91. On shooter they were 88.95, 88.94, 89.28
  and 89.38. All-step ranking also beat ordinary ranking on chuck29
  (90.01 vs 89.00). The dark-pair version narrowly led on space3
  (83.66 vs 83.58 for all steps). Neither shadow-specific ranking
  helped the digit fixtures. Skip both for now.
- AGA digits at 256 colors preferred the original residual ranking
  (94.63 vs 94.46 with all steps). At 64 and 128 colors its only
  unused slot was the locked black background. On grungy, the
  all-step version led at 128 and 256. No candidate beat the
  finished fit at 64. Asterix and space3 had no spare slots at any
  of the three depths. Exact decoded ramps already scored 100.
- Keep both the plain and all-step rankings for AGA and GBA.
  Preserve the existing VGA selection. Try the three pickers used
  on VGA, keeping the requested kernel, strength and clamp.

### GBA digit follow-up and explicit palettes

The first integrated version left Floyd–Steinberg digits at 81.23.
Screened 180 pickers with the original residual refill. Vary lightness
weight (1, 3, 6), model (OKLab or opsin), chroma gain (0.7, 1, 1.4),
edge attenuation (off or 512) and lightness feedback (0.25, 0.5, 0.75,
1, 1.3). Only 17 passed all three detail checks. With opsin weight
three and chroma 1.4, gain 0.5 missed the block limit and 1 increased
dark error. At 0.75 the same palette scored 83.73 and reduced edge
MAE by 1.87. Include this midpoint on BGR555. Also try the winning
index pattern with single channel steps on the five-bit grid.

In a separate supplied-palette check, the previous Mode 4 path skipped
the reserved index but exported the original word at that position.
With index 4 reserved for #0c799a the 16-color test palette still
exported yellow (0x03ff). Supplied palettes bypass the automatic
assembly step. Apply the requested reserve there as well and check
the word, lock, pin, excluded index and API palette together.

### Measurement protocol and native review

Kept sources and decoded PNGs under
`build/encoding-quality/6bd70f84-refill`. Use the 224×144 fixture
in detail_fixture.py and the centered crops of the PNG examples
plus photo.jpg. For GBA take 240×160 at native scale, reflecting
only the digit fixture on the bottom and right. For the four
`full_` rows resize the complete RGB examples once to 240×160 with
Pillow Lanczos. All encodes use --no-scale on these lossless files.
Compare the same inputs with details.py and the baseline --score-vs.
Use default Floyd–Steinberg unless specified, with kernel defaults
on the other four runs.

Decode the GBA raw stream directly with its 256 little-endian BGR555
words. For AGA unpack the ByteRun1 ILBM rows in bitplane order and
look up the resulting indices in CMAP. Count indices used separately
from distinct palette colors. Scores in the CSV use decoded pixels.
On the exact AGA ramps replay scores 100, while both CLIs report
99.85 on their internal representations.

The new GBA digits have clearer midtone checker cells. The last four
bands are still difficult to read at native scale. On chuck29, the
specular streaks are cleaner and the surface looks less grainy.
On AGA grungy the change in stippling is subtle. In the following
table measure all luma steps within the fixture regions, including
weak ones. Use only the unreflected area for GBA.

| Mode | Digits | Horizontal | Vertical | Checker | Dark digits | Dark checker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| GBA 4 | 2.793 → 1.233 | 1.823 → 0.840 | 2.769 → 1.277 | 3.256 → 1.325 | 3.034 → 2.905 | 3.468 → 3.153 |
| AGA 256 | 0.984 → 0.759 | 0.717 → 0.607 | 0.800 → 0.582 | 1.280 → 1.022 | 0.486 → 0.019 | 0.546 → 0.013 |

### Decoded quality

[35 paired exports](refill-detail.csv) cover 18 plain Lores AGA cases
and 17 GBA Mode 4 cases. AGA uses depths 6, 7 and 8. GBA also includes
Atkinson on Asterix, Sierra Lite on digits, Jarvis on space3 and
Stucki on shooter. All scores compare the whole frame. Changes in
the error columns below are in byte luma except for RGB MAE.
Exclude images without near-black pairs from dark means.

| Group | Wins / ties | Mean ΔS2 | Δ edge MAE | Δ loss | Δ excess | Δ dark MAE | Δ block MAE | Δ RGB MAE |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| AGA | 3 / 15 | +0.115 | −0.050 | −0.018 | −0.032 | −0.026 | −0.001 | −0.066 |
| GBA native FS | 9 / 0 | +5.337 | −1.115 | −0.599 | −0.516 | −0.608 | −0.042 | −0.253 |
| GBA other kernels | 4 / 0 | +4.075 | −1.113 | −0.664 | −0.449 | −0.619 | −0.083 | −0.124 |
| GBA full frames | 4 / 0 | +3.298 | −1.194 | −0.602 | −0.593 | −1.045 | −0.048 | +0.357 |

- GBA gained 4.56 S2 on average. Full-frame gains ranged from
  1.58 on fromthe to 6.22 on chuck30. Grungy gained 11.43 on the
  native crop. Relative to the first integrated GBA search, adding
  the 0.75 picker and final channel fit improved 11 of 13 native
  cases, with two ties. On chuck29 this took S2 from 90.01 to
  90.68 but edge MAE from 2.058 to 2.147, still below 3.586 in
  the release. Both search stages enforce detail limits. Separate
  diffusion candidates can win under the same original ceiling.
- AGA 256 digits went from 191 to 253 indices, S2 from 93.83 to
  94.63, and dark error from 0.427 to 0.039. Grungy gained 0.45 at
  128 colors and 0.82 at 256. Keep the old pattern at 64.
- RGB MAE rose in seven cases, all GBA. The largest increases
  were 1.215 on full Makena and 1.176 on native space3. On both,
  the dark and strong-edge errors fell by more than one level.
  A better luma match can come with chromatic noise or a hue shift.
- No measured increase in strong edge loss, excess, dark error,
  all-pair step error or local brightness error. Additionally
  measure the next step on either side of each strong edge if its
  source luma changes by at most two levels. Subtract the source
  slope and count only error back toward the other side of the
  edge in `edge_return`. Average over all qualifying triples in
  both axes. This detects one-pixel reversals including dither noise
  and cannot prove the absence of ringing. The return fell in 19
  comparisons and tied in 16. GBA digits fell from 0.782 to 0.543.
  AGA 256 digits fell from 0.279 to 0.183.

### Additional inspection and export probe

- EGA Hi constructs its automatic histogram on a pre-snapped image.
  Its lock conversion lacks a matching EGA branch in palette_locks.
  On the **baseline** CLI make 16 vertical bars of width 40 at
  640×350. For index i use RGB (16i+12, 35i+7, 53i+1) modulo 256
  for both the source and --lock-index. With none and --no-scale,
  decode the contiguous planes and final 16 palette bytes. Per
  channel the lower three primary bits give 170 each and the upper
  three secondary bits give 85. All 224,000 preview pixels differed
  from replay. The first bar previewed as (17,0,0) and exported as
  black. With the same image and no locks, all pixels matched.
  This is a pre-existing export discrepancy on a separate path.
  No claim of EGA quality improvement here.
- CPC Plus starts with OCS brute force and refits the palette twice.
  The classic four-ink alternatives also limit absolute RGB error.
  The two-ink Plus mode has programmable colors. The regular
  two-color decision rule assumes fixed black and white, so evaluate
  the learned endpoints before trying midpoint thresholds there.

### Makena shootout

Checked the cached Makena SHA-1 stamp and byte identity of the
320×213 target with the last AGA run. Only Lores AGA 256 and
AGA 256 Best can reach the new search. Both cached previews use
all 256 colors. Ran the two PNG commands from tools/shootout
with the same target, no scaling and explicit Floyd–Steinberg.
Both PNGs were byte-identical to the cached results. Reuse 87.32
and 87.54 S2, their PSNR and existing timings. Concurrent compilation
distorted the verification timings. Skipped IFF and redundant
external metrics. Confirmed all 35 README rows in descending order,
13 exact CSV matches, 22 unchanged external rows and both narrative
comparisons. The separate full-frame GBA Makena test uses 240×160.

### Verification

- The 11 analytical tests pass, including edge returns in both
  directions and axes, and a slope that continues away from the
  edge. Recomputed the detail columns from 70 saved PNGs and checked
  the new measurements against an independent three-pixel walk.
- Both families matched baseline exports byte for byte for none,
  opt-checker, Bayer 4×4, zero clamp, zero strength, reserved ranges
  and supplied palettes alone. Also checked unchanged GBA Modes 3/5,
  VGA 13h, monochrome, 16-color Hires, Lores 32, EHB, HAM6/8,
  3-plane Lores Sliced and a 3-plane Lores Strips PNG.
- Verified the requested GBA reserve, lock and pin on supplied
  palettes. With automatic palettes, pinned locked index 219
  to (9,12) at strength 0.67 and clamp 0.055. The CLI replay,
  API pixels and raw indices agreed with Sierra Lite and Atkinson.
- With those explicit strength and clamp settings on AGA 256 digits,
  Atkinson and locked slot 249 (#c30841), the CLI score rose from
  93.53 to 94.26. API pixels matched ILBM replay. An initial check
  for identical slot order failed. The API sorts unlocked colors
  by brightness and remaps indices, while the CLI preserves their
  order. Slot order differed on 254 entries before and 252 after.
  Both builds matched on all colors with multiplicity, the requested
  slot and every displayed pixel. Preserve these export conventions.
- Ninja recovered a truncated dependency file during the Release
  builds. To measure while compilation continued, linked the
  updated objects with the Release CLI link command. The final
  CMake CLI objects for api and indexed_refine match the second
  trial objects byte for byte. AGA measurements used the first
  integrated trial. The additional GBA picker, BGR555 step and
  supplied-palette fix are GBA-specific. The final AGA guard sets
  the edge ceiling directly from its completed channel fit.
- The linked trial and final binaries matched on their executable
  code sections for both CLI and API. Rechecked the final exports
  byte for byte on all four AGA cases with eligible missing colors
  (digits at 256 and grungy at all depths) and the four GBA cost
  cases below, including their companion palettes.
- All 81 selected CTests passed on the final binaries. These include
  the new indexed-refill-detail regression, VGA replays, GBA Modes
  3/4/5 replay, 16 Amiga ILBM replays including HAM6/8 and Sliced,
  and default Strips replay for HAM6, EHB and DPF. This is regression
  and hardware export coverage. The measured quality gains in this
  pass apply to GBA Mode 4 and regular indexed AGA.
- Ran all 135 survey.py cases through check_api_equiv on the
  final Release binaries with the native 224×144 Asterix crop.
  All CLI and API previews matched, including Sliced, Strips and
  both HAM families. This is mode inventory smoke coverage.

### Cost

Alternate baseline and final binary order on identical unscaled
sources. Times include startup and writing the exported image.
Use child CPU seconds because other tests ran concurrently.
Median GBA time on the four inputs rose from 1.48 to 5.29 seconds.
The extra BGR555 channel search can require six full detail checks
per used, unlocked register and an S2 evaluation for each passing
move. The AGA search stops before building the residual histogram
when every unlocked register is in use.

| Mode and source | Baseline CPU (s) | Final CPU (s) |
| --- | ---: | ---: |
| GBA grungy | 0.579 | 2.632 |
| GBA digits | 1.560 | 5.467 |
| GBA chuck29 | 1.399 | 5.112 |
| GBA space3 | 1.827 | 8.375 |
| AGA 256 digits | 6.026 | 6.582 |

### Local comparisons

Both existing comparison snapshots matched the committed manifests
and recomputed asset hashes for 6bd70f84 and 09edd7ad. The current
SIMD WASM is 3,636,659 bytes. The live loopback check failed and the
request to run it outside the sandbox was rejected. The wrapper
rebuilds both variants, checks WASM and manifests, pushes and updates
the local sites after handoff. Verify ports 4173 and 4174 after that
switch. No deployment.

### Next experiments

- Start with the EGA Hi locked ramp above. Snap locks, reserves
  and supplied colors on the 64-color hardware grid before palette
  assembly. Check all three EGA screens separately since the two
  200-line modes have different palette constraints. With the
  corrected replay, screen the residual exchanges and guarded
  diffusion decisions for 16 of 64 colors. Compare an exhaustive
  single exchange against the twelve residual centroids.
- On full GBA Makena and native space3 separate the chroma drift
  from the brightness error. Try one shared gain for chroma on
  flat regions and a second at chromatic edges. Rank candidates
  with lower RGB error at tied S2. Measure dark strokes separately
  since Sierra Lite dark checker error on digits barely changed.
- For the full AGA palettes keep the finished fit and try freeing
  two slots where co-occurring colors have little step contrast.
  On the two-color Amiga case test the edge return metric against
  repeated lines before changing phase. For Sliced Lores Asterix
  and EHB space3, measure one-pixel returns around the previously
  observed regressions and test changes during the actual Copper
  register lifetime. Include Strips replay at the first and last
  use of each replacement.

## 2026-12-14 · EGA graphics and indexed diffusion

Baseline 8ae19460 (encoder ffcdf48b). The wrapper finished the previous
pass, verified origin/main and left a clean tree. Reuse the full-frame
HAM6 Strips measurements at 320 pixels, Atkinson and default swaps, from
360bb4af to abe87528. Fantasy.jpg rose from 79.25 to 79.67 S2 and
photo.jpg from 66.99 to 67.22.

### Inspection and baseline replay

Reproduced the previous EGA Hi locked ramp. All 224,000 preview pixels
differed from the exported four planes and 16 attribute bytes. With
automatic colors on the same image every pixel matched. Inspect the
200-line modes separately. Their C viewers write IRGB by slot position
but raw exporters use the 350-line encoding, and API brightness sorting
can reorder the slots. Check brown and bright colors in particular.

EGA Hi already uses the joint and pair fits. Compare the additional
guarded regular diffusion search on that result with two exchange
strategies. Score twelve residual centroids or all 64 legal colors per
exchange on the same stratified samples, then replay the exported frame.

### EGA Hi development trials

- Replay each baseline with its original palette and slot zero locked.
  Sample 8,192 pixels from the unsnapped source with the existing regular
  stratification. For each addition use nearest and runner-up OKLab
  errors to rank all unlocked removals. Test up to six successive swaps.
  Each swap is exhaustive over hardware colors in the 64-color variant,
  **not** exhaustive over decoded S2 or sequences of swaps.
- On nine 640×350 development targets, try default diffusion and eight
  lightness variants at every successful exchange. Require better S2 and
  no increase in strong-edge, dark-pair or 8×8 luma error against the
  unmodified result. None of the twelve-centroid swaps produced a win.
  The full gamut improved digits from −24.91 to −13.06 at swap four,
  grungy from −13.68 to −6.00 and shooter from 6.99 to 8.88. Both latter
  wins were at swap one. On digits ordinary diffusion reached just
  −24.60 with the expanded search.
- On the initial palette test luma transport gains 1.15, 1.25 and 1.30,
  lightness feedback 0.5, 0.8 and 1, OKLab and opsin lightness weights
  3 and 6, chroma decision gain 1.4. Weight three won every improvement
  in this screen. Asterix and shooter still tied. Asterix had ten
  detail-eligible alternatives, all worse in S2. On chuck29 gain 1.30
  and feedback 0.5 reached −22.37. Space3 favored full feedback.
- The first integrated trial used the 64-color search, weight three,
  ordinary OKLab decisions and separate opsin decisions at gains 1.15
  and 1.30 with full lightness feedback. Mean S2 rose from −5.68 to
  −1.26 over 17 cases. Digits improved to −9.64 but dark horizontal
  step error increased from 12.64 to 13.21 and dark checker error
  from 13.09 to 16.15. Mean dark error alone missed this.
- Test scaling the incoming lightness offset at black by 0, 0.25, 0.5
  and 0.75, rising linearly to full feedback at luma 42.5, halfway to
  the first EGA channel level. Leave the outgoing residual unchanged.
  On Asterix in the standalone screen, full feedback scored 21.14,
  half scored 22.60 and quarter scored 22.79. Quarter lost on space3,
  fantasy and chuck29 compared with half. Retain the half-to-full ramp
  and full feedback, plus a flat 0.5 at transport gain 1.30.
- Require a decoded S2 improvement above 0.001 over the released frame
  and preserve the same three detail limits. Among passing EGA frames
  add up to two ranking points proportional to the fraction of original
  dark error removed. No bonus for zero initial error. This improved S2
  over the first integrated trial in seven cases, tied seven and traded
  0.09, 0.11 and 0.25 S2 for less dark error on full Makena, space3
  and photo respectively. All three still beat the release. For example
  on photo, dark error went from 11.61 to 10.63 to 8.21.
- Keep the selected kernel, strength multiplier, receiving clamp,
  locked registers and pin step. The extra search runs on automatic
  EGA Hi with the five regular diffusion kernels. Supplied palettes,
  reserves, transparency, ordered patterns, none, zero clamp and zero
  strength bypass it. The two fixed IRGB modes have no exchange search.

### Decoded quality and native review

[All 17 comparisons](ega-detail.csv) use unscaled lossless RGB targets.
Take 640×350 center crops of the examples, using the whole available
dimension when smaller. Reflect on the right and bottom where needed
for photo.jpg, space3.png, ramps.png and the detail_fixture.py digits.
For the four full frames, resize once to 640×350 with Pillow Lanczos.
Use default Floyd–Steinberg (fs) or the named kernel at its defaults.
Read four contiguous MSB-first planes with plane zero as the low index
bit. Expand attribute bits 2,1,0 at weight 170 and 5,4,3 at weight 85.
Run the baseline --score-vs and details.py on both replays against the
same source. Both scores agreed with the corresponding CLI reports at
two decimals. Kept sources, baseline, first trial and final PNGs locally
in `build/encoding-quality/8ae19460-ega`.

| Group | Wins | Mean ΔS2 | Δ edge MAE | Δ loss | Δ excess | Δ dark MAE | Δ edge return | Δ RGB MAE |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Native FS | 9/9 | +5.22 | −2.69 | −1.10 | −1.59 | −3.51 | −1.29 | +0.73 |
| Other kernels | 4/4 | +5.89 | −3.89 | −2.00 | −1.89 | −4.91 | −1.23 | +1.18 |
| Full frames | 4/4 | +3.10 | −3.62 | −1.92 | −1.69 | −5.34 | −1.48 | +1.51 |
| All | 17/17 | +4.88 | −3.19 | −1.51 | −1.68 | −4.31 | −1.32 | +1.02 |

- Mean S2 is still low at −0.80. Photo gained 0.61 and digits gained
  17.05. All 16 images with dark pairs improved there. Grungy had none.
  Strong edges improved on 16, with ramps still at zero error. Its
  all-pair gradient error rose by 0.39. Asterix Atkinson gained 2.33 S2
  but excess contrast rose by 0.11. On shooter FS one-pixel returns
  rose by 0.036. This proxy includes dither noise as well as ringing.
  The Python block measure drops the last six rows. The guard includes
  partial tiles weighted by area. Both measures improved or tied.
- In the original 224×144 digits region the FS error for small numbers
  fell from 26.74 to 19.35, horizontal lines 30.60 to 21.22, vertical
  lines 28.22 to 21.84 and checker 37.10 to 27.87. In the dark band
  the same four went from 20.73 to 10.90, 12.64 to 5.57, 29.55 to
  15.79 and 13.09 to 7.33. Sierra Lite improved in all eight regions.
- Lower error can still hide missing texture. Within each digit region
  use detail_fixture.py --contrast on steps of at least four luma levels
  and average the displayed step in the source direction. Dark checker
  contrast on FS was 5.36 in the source, 11.99 before and 8.36 after.
  The fraction of those pairs with identical output levels increased
  from 20% to 53%. Dark horizontal contrast went from 12.04 to 7.08
  against 8.00 in the source. Dark verticals still overshoot at 18.23
  against 5.56. In the light checker region the equal-level fraction
  fell from 22% to 8%.
- RGB MAE rose in 15 cases, most on full fromthe (+2.52). At native
  size Asterix shows less blue speckling in the black shirt. The dark
  part of the digits fixture looks visibly redder. Its mean RGB went
  from (42.6, 7.2, 27.1) to (66.5, 3.7, 13.9) against neutral 16.1.
  Avoid interpreting lower luma noise as more accurate color.
- Median child CPU per CLI export went from 1.25 to 3.97 seconds,
  including startup and I/O, during concurrent compilation. At most
  six swaps with seven diffusion checks per swap plus six initial
  alternatives. Reject failed detail checks before evaluating S2.

### Chroma follow-up

Screened extra chroma transport gains of 1.15, 1.25 and 1.30 on the
exchange sequence in a separate native harness. Use the half-to-full
ramp or constant half feedback, luma transport 1.15 or 1.30 and the
same three limits. No extra trial beat unit chroma gain. The best
eligible stronger gain on digits was 1.15 at swap four. It reduced
mean red bias below luma 32 from +45.9 to +10.4 levels relative to
the best unit-gain pattern in this screen, but S2 dropped from −7.83
to −13.00 and dark error approached the baseline again. On Asterix
21.59 lost to 22.60. On space3 and fantasy no stronger-gain pattern
both passed the detail limits and improved baseline S2. Leave this
out. These exploratory scores use the harness directly on decoded
palettes, separate from the final CLI file scores.

### EGA export corrections

- At 350 lines snap explicit locks and reserves to the same 85-level
  spacing as supplied and automatic colors. The supplied palette path
  also needs to apply the API reserve color. Preserve supplied slot
  order on both sides, including short files. Automatic EGA Hi in the
  API may still brightness-sort unlocked colors and remap the indices.
- At 200 lines replay bits 2–0 as RGB and bit 4 as intensity with the
  repository's measured IRGB display model. Bits 5 and 3 cannot provide
  extra colors here. On 16 equal bars of the default palette the old
  raw files used attribute 20 for brown instead of 6. This produced
  bright red on 4,000 pixels at 320 and 8,000 at 640. The high eight
  colors also set ignored bits. The corrected files have zero bad
  pixels. Use the same attribute conversion for raw and DOS C viewers
  after pins. Keep fixed IRGB order, apply any explicit locks and use
  nearest OKLab IRGB for supplied colors. Ordinary reserved positions
  stay excluded in this fixed palette.
- The first short-palette regression exposed an additional OCS snap
  in the preview on both 200-line modes. For instance green displayed
  as (0,170,17) instead of (0,166,0). Render the final palette directly.
  This matters for IRGB. The 350-line colors already lie on the OCS
  grid. These are byte replays using a display model, without physical
  monitor measurements or running a DOS executable.

### Measured IRGB replay

Take native centered 320×200 and 640×200 crops of four PNG examples,
default FS and --no-scale. The index planes stayed byte-identical on
all eight. Mask the old attributes with 0x17 to model the actual IRGB
inputs. Decode both files with the same IRGB table and use the baseline
--score-vs. These gains come from the raw attribute correction. The
original C viewer already emitted the correct default slot assignments.

| Example | 320 S2 before → after | 640 S2 before → after | Δ edge MAE 320 / 640 | Δ edge return 320 / 640 |
| --- | ---: | ---: | ---: | ---: |
| asterix | 2.18 → 7.85 | 3.84 → 11.81 | −0.305 / −0.196 | −0.009 / +0.040 |
| chuck29 | −8.86 → −3.95 | −33.63 → −32.34 | −0.102 / −0.096 | −0.063 / −0.041 |
| fantasy | −17.35 → −8.47 | −15.51 → −6.87 | +0.013 / +0.141 | +0.149 / +0.189 |
| shooter | 1.59 → 10.04 | −2.45 → 3.99 | −0.787 / −0.577 | −0.113 / −0.100 |

Mean gain 6.53 S2. RGB MAE fell in every case. Average contrast loss
fell by 0.114 and excess by 0.124. On fantasy the 640-pixel-wide
version increased excess by 0.140. Dark error was unchanged except
for a 0.00005 increase on Asterix at width 640.

### Verification and release scope

- All 13 analytical detail tests passed. The new contrast checks cover
  reversed and flattened strokes, both edge directions and the exact
  four-level cutoff. Rechecked the original region errors and detail
  columns from 34 saved EGA Hi PNGs against independent raw replays.
- Ninja recovered a truncated dependency log. The first build linked
  a newer API object against an earlier palette lock object during
  editing and failed. Rebuilt both Release targets from the completed
  sources. The EGA Hi benchmark used the new indexed_refine object
  linked with the Release CLI while compilation continued. Both final
  targets contain byte-identical indexed_refine objects. The later IRGB
  and preview edits affect 200-line colors and explicit settings. On
  the final CLI, raw bytes matched the benchmark again for digits FS,
  Asterix Atkinson, full fromthe FS and space3 Jarvis.
- EGA Hi outputs matched the release byte for byte for none, opt-checker,
  Bayer 4×4, zero strength, zero clamp, an on-grid reserved range and a
  supplied palette alone. On digits with Atkinson, strength 0.67, clamp
  0.055, lock 9 at #0c799a and pin 9 at (4,17), verified slot 9 at
  (0,85,170), the pinned pixel and all API pixels against raw replay.
  Also verified the same with slots 14–15 reserved and excluded.
- Linked a separate native probe against the final Release objects to
  call api::convert_raw and api::convert_viewer on all three EGA modes.
  The unordered five-entry palette, lock, pin and reserve case from
  check_ega.py matched CLI bytes for both, including zero padding for
  the viewer only. This checks the API used by WASM on native hardware.
- Compared baseline and final output bytes on small inputs for 1 and
  5 planes, Hires 4, AGA 64 and 256, HAM6/8, EHB, Lores Sliced 3 and
  a Lores Strips 3 PNG. All matched. No changed search is reachable
  from the Makena shootout. Reused the cached rows without any new
  timing or external runs. Confirmed 35 rows in descending S2 order,
  all 13 CSV matches, 22 unchanged external rows and both narrative
  comparisons. The root README edits describe the EGA hardware modes.
- Recomputed the two local comparison snapshots' asset hashes and
  checked their manifests against 8ae19460 and 6bd70f84. The current
  SIMD binary is 3,637,371 bytes under a 3.60 MiB allowance. Live
  loopback reads failed in the sandbox and the approval request was
  rejected. Recheck ports 4173 and 4174 after the wrapper refreshes
  the sites. The wrapper handles both WASM variants, web tests, assets,
  manifests, commits and push after handoff. No deployment.
- All 60 focused CTests passed on the final binaries. These include
  the three new EGA replays, VGA replays, 16 Amiga export replays with
  HAM6/8 and Sliced, and default HAM6, EHB and DPF Strips replays.
  The Amiga tests are regression coverage. This pass measured quality
  on EGA graphics.
- All 135 survey.py cases matched on the final native CLI and API
  binaries with the 224×144 Asterix crop. Ran each case through
  check_api_equiv in a single Python process. This is preview smoke
  coverage including HAM6/8, Sliced, Strips and the non-Amiga families.

### Next experiments

- On regular Amiga two-color, Hires 16 and AGA 64–256, compare
  detail_fixture.py --contrast on existing saved native crops first.
  Identify weak source strokes with correct average brightness but
  missing steps. Test feedback scaled by the local spacing of available
  dark colors. For two colors use the measured near-black step.
  Include gains and losses in
  repeated dark patterns, ringing and mean RGB over neutral shadows.
- For EGA Hi, keep the best palette after exchanges and try targeting
  chroma on neutral shadows only. Fit a pair of complementary dots
  to an 8×8 neutral mean, then test the pair in the original diffusion
  order. Require recovered stroke contrast and compare against the
  brighter red shift on digits. For EGA 200-line fantasy try the same
  decision search on the fixed IRGB slots, without any exchanges.
- For Sliced Lores Asterix and EHB space3, apply a weak guard to
  contrast over the actual lifetime of each candidate Copper change.
  Compare one-pixel returns at strip boundaries and replay first and
  last uses. Include HAM6 and HAM8 as controls. Rotate to CPC Plus
  two-ink learned endpoints or SMS RGB222 next among other families.

## 2026-12-14 · Spacing and contrast in regular indexed output

Starting from 43a8bc15 (encoder d3284c95), with a clean wrapper
snapshot and a successful web build and push. Retain the earlier
full-frame HAM6 Strips result at 320 pixels with Atkinson and default
swaps, from 360bb4af to abe87528. Fantasy.jpg improved from 79.25 to
79.67 S2 and photo.jpg from 66.99 to 67.22.

### Baseline inspection

Reused native 224×144 digit crops with detail_fixture.py --contrast.
Of the 4,449 dark digit steps of four or more byte levels, 100% were
flat at one plane, 58.5% at Hires 16 and 5.75%, 0.58% and 0% at AGA
64, 128 and 256. Mean signed contrast was 0, 6.10, 6.19, 6.36 and
6.63 respectively, against 6.64 in the source. A good mean can hide
missing strokes. One plane is constrained to black and white. Each
new white dot on a uniform dark patch introduces a large step. At
Hires 16 the first two neutral inks were black and #111111. Check
whether a picker aware of the spacing of nearby inks can preserve
more strokes, and compare against changing the inks themselves.

### Development screens

- Reconstruct a palette from each saved preview's unique colors plus
  black. Keep black fixed. The screen omits unused colors and sorts by
  RGB, so confirm integrated winners separately. Compare all trials
  to the finished frame on S2, strong steps, dark steps and 8×8 tone.
- Bracket source luma in the sorted palette and use the gap to scale
  the lightness decision offset. Try damping by up to 60% at gaps
  smaller than 16 or 4 byte levels and the converse for wide gaps.
  No win over constant feedback at Hires 16 or Lores 8 on eight crops
  each. At AGA 64–256 only grungy at 256 improved (+0.067 S2).
  For black and white the gap is constant. Screening 120 midpoint
  variants varying gain, feedback, scan phase and tap attenuation
  helped only shooter (+0.65 S2). Drop these full-frame searches.
- Also try up to four more palette exchanges, scaling OKLab lightness
  by 1, 1.73 or 3 for both addition and removal costs. Grungy gained
  0.23 at Hires 16 with the largest scale. At four colors chuck29
  gained 3.07 with two ordinary exchanges, opsin lightness and luma
  gain 1.35. No wins at eight colors. Local selection below did better
  on both images without new exchanges.
- Compare patches from two full serpentine diffusion passes on the
  same palette. Never reset the residual stream at a patch boundary.
  With 8×8 or 16×16 regions, rank by squared pixel error plus weighted
  squared mean error and optionally absolute gradient error. Among
  eight images per depth the best variants helped 4, 7, 4 and 6 at
  1–4 planes. Instead require absolute mean error to stay level or
  improve separately in each patch. Test 4×4 and 8×8 regions, adding
  the squared sums of overlapping 2×2 luma residuals to the pixel cost
  to discourage clumps. The best variants helped 8, 8, 7 and 8.
- Start from the finished automatic palette. Try both lightness models,
  chroma feedback 1.4, luma feedback 0.5 or 1 and luma gains 1 or 1.25.
  On black and white use midpoint patterns with and without edge
  attenuation plus a reverse-phase stroke candidate. Compare two local
  costs in normalized sRGB luma. Add 0.25 times absolute step error
  to squared pixel error, or use 0.1 plus the 2×2 term. Test each
  against the latest winner, with all detail limits anchored to the
  pre-patch frame. Include partial patches at both borders.
- At AGA 64–256, testing 8×8 as well as 4×4 on the same diffusion
  passes raised the 64-color Asterix gain from 0.05 to 0.12 and
  128-color chuck29 from 0.11 to 0.17. At 256 the fixture's S2 tied
  at two decimals but edge error fell by 0.008. At 4–16 colors try
  refitting unlocked channels to the changed index pattern. Three
  of 36 trials gained more S2, including +1.03 on four-color digits
  and +0.39 on Hires space3. RGB MAE increased on all three.
- The first integrated 4×4 result on monochrome ramps gained 1.82 S2
  but strong-edge loss rose 13.55 → 48.93 as excess fell 86.51 → 41.31.
  At four colors the same crop gained 0.04 but the all-step MAE rose
  6.74 → 8.43. Add an all-step ceiling and tolerate at most 0.1 level
  more mean loss on strong edges, including any second channel fit.
  Keep the original strong-edge, near-black and 8×8 guards.

### Measurement protocol

Use the 224×144 opaque center crops of Asterix, chuck29, space3,
ramps, grungy, fantasy and shooter and the native antialiased digit
fixture. For AGA omit fantasy and shooter. For the four other kernels
use the fixture, Asterix, chuck29 and space3. Use --no-scale with
identical lossless inputs to both encoders. Use Hires for four planes
with Floyd–Steinberg, Lores otherwise. Chipset is AGA at 6–8 planes
and OCS below. Store native previews after inverting the CLI display
scaling in `build/encoding-quality/43a8bc15-strokes` for local review.
Use the base and guard suffixes for the released and final frames.

Reuse unchanged Floyd–Steinberg baselines from ink-detail (one plane),
channels-detail (2–5 planes) and refill-detail (6–8 planes).
Checked the source and decoded arrays against their saved metrics.
Use the starting Release CLI for the remaining baseline settings.
Score both native outputs with that binary's --score-vs. For example,
the AGA ramps are pixel exact (100), while the CLI reports 99.85
internally. Count ties at two decimals. The seam column in details.py
measures absolute luma slope error between columns 3 and 4, 7 and 8
and so on, and likewise for rows. This includes every 8×8 boundary.
The contrast and one-pixel return metrics are the same as before.
The return metric also includes dither noise and is not a direct
estimate of visible halo strength.

### Further path inspection

- CPC Plus chooses RGB444 inks by brute force, then performs a joint
  fit and a pair fit. The classic four-ink shortlist bypasses Plus.
  For Plus Mode 2 try the new local selection with the actual two
  ink lightnesses and their chroma, since a midpoint of 0.5 would
  assume fixed black and white. Measure against the GRB words.
- SMS and Game Gear choose between two palettes before mirrored cell
  diffusion and tile merging. A patch choice can increase the number
  of distinct tiles even when the local rendering improves. Try
  scoring the same 8×8 tile in both palettes after merging, with the
  original flip flags and tile ID fixed. Compare the CRAM and tilemap
  replay against the prepared source, particularly repeated lettering.
- The following measurements cover plain Amiga indexed output.
  CPC Plus and SMS observations above are code inspection only.

### Native decoded quality

[74 paired crops](patches-detail.csv) gained 0.889 S2 on average.
There were 58 wins, 16 ties and no losses at two decimals. Mean
strong-edge error fell on 59 pairs and all-step error on 60. Neither
increased on any pair. The table reports mean change including ties,
with at least 100 near-black pairs required for the dark column.
The first eight rows use Floyd–Steinberg.

| Mode | Wins / cases | ΔS2 | Δ edge MAE | Δ loss | Δ excess | Δ dark MAE | Δ 8×8 MAE | Δ return | Δ seam MAE |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lores 2 | 7 / 8 | +1.246 | −7.797 | −6.692 | −1.106 | −0.115 | −1.199 | −3.737 | −24.755 |
| Lores 4 | 8 / 8 | +2.433 | −0.448 | −0.794 | +0.346 | −2.060 | −0.281 | −1.299 | −2.648 |
| Lores 8 | 6 / 8 | +0.775 | −0.418 | −0.285 | −0.133 | −0.265 | −0.130 | −0.389 | −0.720 |
| Hires 16 | 8 / 8 | +0.779 | −0.198 | −0.137 | −0.061 | −0.385 | −0.153 | −0.376 | −0.558 |
| Lores 32 | 6 / 8 | +0.339 | −0.143 | −0.090 | −0.053 | −0.144 | −0.042 | −0.131 | −0.262 |
| AGA 64 | 5 / 6 | +0.090 | −0.094 | −0.062 | −0.031 | −0.039 | −0.026 | −0.038 | −0.069 |
| AGA 128 | 3 / 6 | +0.048 | −0.051 | −0.031 | −0.020 | −0.041 | −0.012 | −0.016 | −0.042 |
| AGA 256 | 1 / 6 | +0.012 | −0.003 | −0.002 | −0.001 | −0.0003 | −0.002 | −0.001 | −0.004 |
| Lores 2 Atkinson | 4 / 4 | +1.055 | −3.418 | −5.223 | +1.805 | 0 | −0.789 | −2.290 | −11.068 |
| Lores 4 Sierra Lite | 4 / 4 | +2.488 | −0.917 | −1.171 | +0.253 | −1.301 | −0.183 | −1.182 | −3.257 |
| Lores 8 Stucki | 2 / 4 | +0.823 | −0.305 | −0.139 | −0.166 | −0.207 | −0.107 | −0.536 | −0.564 |
| Lores 16 Jarvis | 4 / 4 | +0.720 | −0.232 | −0.091 | −0.141 | −0.348 | −0.178 | −0.308 | −0.356 |

- On Hires digits, dark stroke contrast moved from 6.10 to 6.83
  against 6.64 in the source. The flat fraction fell from 58.5% to
  52.8%. Including weak steps, digit error fell 6.86 → 6.25,
  horizontal line error 7.68 → 6.48, vertical 6.83 → 6.08 and
  checker 7.39 → 6.86. Dark digits at AGA 64 went from 5.75% to
  4.14% flat. Black and white still loses every dark fixture stroke.
- Four-color digits gained 4.02 S2. More of the midtone strokes
  survive, but the light band still washes out and the dark vertical
  lines are nearly absent. Dark digit contrast rose 3.22 → 3.45
  while the flat fraction rose slightly from 79.07% to 79.39%.
  On monochrome grungy, the regular checker gives way to short
  vertical runs. The texture is visibly coarser despite +4.19 S2.
- On Hires space3 the blue field around the helmet looks smoother.
  S2 rose 43.63 → 46.23, edge error fell 12.65 → 12.44 and dark
  error 7.36 → 6.31. It also had the largest of 18 RGB MAE increases
  (+0.185). Step error at patch boundaries increased once (+0.00017
  on AGA 256 chuck29). Contrast loss rose three times, at most 0.026.
  Excess rose 21 times, up to 4.45 on one-plane Atkinson chuck29.
  One-pixel returns increased five times, at most 0.461 on one-plane
  Atkinson space3 (+0.01 S2). Compare a guard on these returns.
- The final guard keeps the original monochrome ramps and recovers
  a +0.03 four-color win with all-step MAE 6.74 → 6.48. At 32 colors
  ramps still ties with 4.27 excess on strong edges. The patch search
  cannot invent a missing ink.

### Full frames and cost

[20 held-out frames](patches.csv) used default geometry and
Floyd–Steinberg. Take every other row within each matching mode in
ink.csv (Lores 1 plane) and channels.csv (2–5 planes), starting with
the first. Reuse the latest matching candidate as the baseline. The
final search averaged +0.324 S2, 12 wins, eight ties and no losses
at CLI precision. Both the one- and two-plane sets won four of four
(+0.258 and +0.565). Lores eight colors tied on all four. Hires 16
won once (+0.200 mean) and Lores 32 won three times (+0.595 mean).
The eight-color development crop gains did not carry over to this set.

Compare child CPU seconds including startup and ILBM writing, alternating
binary order on the unscaled Asterix and digit crops. These are means
of two inputs at each depth, with a concurrent native build. At one
plane the cost was 0.148 → 0.234, two planes 0.317 → 0.466, Hires
four planes 1.018 → 1.149, five planes 1.227 → 1.410 and AGA six
planes 2.656 → 3.045 seconds. The additional passes use the same
prepared image and S2 reference and keep one alternative and one
trial map at a time. Retain the gains despite the extra cost.

Independently replayed all 20 ILBM exports from the timing run using
check_amiga_export_replay.py. Bitplanes and CMAP reconstructed the
saved CLI pixels exactly for both builds, including black and white
at one plane and all 64 AGA entries available at six planes. Rechecked
all 74 source crops against the fixture or original image and all
148 saved native previews against the CSV detail measurements.

### Makena and verification

- Verified the cached source SHA-1 and pixel equality with a 320×213
  Lanczos resize. Timed just the four affected Floyd–Steinberg PNG
  commands with the timer from tools/shootout/run.sh, including Best
  because plain is eligible there. No duplicate IFF encodes. Used the
  same psnr.py and external SSIMULACRA2 on those previews alone.
  [Updated shootout](shootout.csv) and the root README. Lores 32 rose
  58.67 → 59.61 (23.18 → 23.22 dB), Best tied at 60.56. AGA 256
  rose 87.32 → 87.35 (29.19 → 29.31 dB), Best 87.54 → 87.59
  (29.10 → 29.17 dB). Checked all 35 rows in descending S2 order,
  13 CSV matches, 22 unchanged external rows and both comparisons in
  the text. Session timings vary, especially under parallel load.
- The final Release CLI and API indexed_refine objects matched the
  benchmark object byte for byte. The executable code, literal strings
  and constant sections of the benchmark and final CLI matched too.
  The 14 analytical tests passed, including a partial patch boundary.
- On the final binaries replayed digit ILBMs for Lores one plane
  Atkinson, two planes Sierra Lite, Hires four planes and Lores AGA
  six planes. All pixels matched both the saved CLI result and API.
  Also replayed a 96×59 crop including the last partial row of patches
  on Lores four and AGA six planes. Verified Atkinson with strength
  0.67, clamp 0.055, register 9 locked to #cc1144 and pinned at
  (4,17) against API colors and pixels.
- On the same partial crop compared OCS four-plane ILBM bytes with
  the release for none, Bayer 4×4, opt-checker, zero strength, zero
  clamp, reserved slots 14–15, a supplied palette and Sliced with one
  change. All eight matched exactly.
- All 62 focused CTests passed. These include the expanded
  indexed-channel-detail check for 1–4 planes and the monochrome
  ramp guard, AGA and GBA detail, EGA, VGA and Degas replays,
  16 Amiga export replays including HAM6/8 and Sliced, and default
  HAM6, EHB and DPF Strips replay. These are regression checks.
- Verified the two local snapshots' manifests and recomputed asset
  digests for 43a8bc15 and 8ae19460. Live loopback requests to ports
  4173 and 4174 failed in the sandbox and the attempt to request
  outside access was rejected. The current SIMD artifact occupies
  3,643,576 bytes of the 3.60 MiB allowance. After handoff the wrapper
  rebuilds and checks both WASM variants, verifies the manifest,
  commits, pushes and refreshes the sites. Verify the refreshed URLs after
  that release. No deployment.
- All 135 survey.py cases passed using check_api_equiv in one Python
  process and the 224×144 Asterix source on the final Release CLI
  and API binaries. This is preview smoke coverage, including Sliced,
  Strips, both HAM families, CPC Plus, SMS and the other non-Amiga
  modes. No conclusion about their quality follows from parity.

### Next experiments

- Start with the four tied full-frame Lores eight-color cases. Log
  how often strong-step loss, dark error or brightness vetoes the
  whole frame. Test selecting patches with a one-pixel overlap in
  the scoring window. Charge the actual transition to the existing
  neighbor on each side. Compare against moving the patch origin
  by two pixels, with special attention to the vertical runs on
  one-plane grungy and returns on Atkinson space3.
- On the 32-color ramps crop, consider an exchange that adds a
  register for the missing transition before mixing two patterns
  on that palette. Try splitting by signed luma error only for
  pixels touching a strong edge with excess contrast. For AGA
  128–256 ties, try a second fit of only registers whose assignments
  changed. Keep the original index map available when ranking Best
  candidates after channel fitting.
- Rotate through SMS palette reassignment and CPC Plus as above.
  For Sliced Lores Asterix and EHB space3, evaluate the weak
  contrast-loss guard over the affected Copper register lifetime.
  Replay the interval boundaries separately for Strips, and use
  HAM6 and HAM8 as controls.

## 2026-12-14 · Color and contrast in eight-color diffusion

Start on 56ee1c33 (encoder 4b088380). The previous wrapper verified
its web build and push. The earlier HAM6 Strips check at width 320
with Atkinson and default swaps remains 79.25 → 79.67 S2 on
fantasy.jpg and 66.99 → 67.22 on photo.jpg, comparing 360bb4af
with abe87528. Reuse those measurements.

### Why the four Lores ties persisted

Instrument the 16 local trials on each of 0069, 0331, 0422 and 0543
in test-suite-lores with default geometry, three planes and
Floyd–Steinberg. Reproduced the four baseline scores in patches.csv.
All 64 trials passed the strong-edge, loss, dark, all-step and 8×8
brightness checks. Strong-edge error fell by 0.79 to 2.87 byte
levels, but every S2 score fell too, by 0.45 to 5.11. Loosening the
detail checks would not recover a single win. The old patch selector
measures only luma. Try charging the transitions to the actual
neighbors on all four sides and measuring color error as well.

### Candidate screens

- Score the steps across all four patch borders using the current
  frame outside the patch, including any already accepted edits.
  With just this change the best eligible candidate still lost 0.78,
  0.48, 2.84 and 1.44 S2 respectively. Adding squared per-pixel RGB
  error to the pixel and gradient terms helped only 0069.
- Sum signed sRGB errors within each patch, square each channel's
  sum and add the three squares to the squared luma pixel errors and
  0.25 times absolute luma step error. Still disallow worse absolute
  mean luma within each patch. On the four frames, the best individual
  4×4 trial gained 0.86, 0.76, 0.99 and 0.69 S2. Scaling the RGB
  term to 0.2 lost on 0422. Using RGB instead of luma for the
  hard mean check left no eligible trial on 0069.
- A shared runtime cost switch disturbed the earlier result even
  before accepting any color changes. On eight-color digits the
  score went from 44.31 to 44.28, with worse edge and dark error.
  Separate the two calculations at compile time. This restored the
  original pixels on that case. Run the new trials after completing
  the original channel fit, on its actual palette.
- Test 4×4 and 8×8 at 64–256 colors. Through 32 colors compare
  4×4 alone with 2×2, 4×4 and 8×8 in succession. The latter
  recovered Hires fantasy (+0.35) and eight-color Stucki Asterix
  (+1.19). At one plane grungy gained 0.34 S2 but the mean return
  on 63 nearly flat steps adjacent to edges rose by 4.09. Test
  a direct guard using the signed return metric in details.py.

### SMS and Game Gear trial

Inspection of sms.cpp shows that tile refinement assigns each live
pattern to one palette by majority vote when reducing to 448 slots.
Test the suggested reassignment after packing. Keep all patterns,
IDs and flip bits fixed. For each 8×8 cell, compare both CRAM banks
using squared sRGB pixel error and set only bit 11 of its name-table
word to the winner, keeping ties. Use the original API with tuning,
the same seven center crops as above plus the digit target, at native
256×192 for SMS and 160×144 for Game Gear. Reflect-pad the digits
to 256×192 before cropping. Independently decoded all 16 original
raw files with check_sms_cpc_roundtrip.py and matched every API
preview byte. Decode the modified exports with the same reader
and measure against each lossless input with --score-vs.

Fourteen were unchanged. On SMS grungy, 59 switches cut edge error
by 0.35 but raised 8×8 tone error by 1.12 and dropped S2 from
−33.97 to −43.83. On Game Gear Asterix three cells switched,
raising tone error by 0.052 and dropping S2 from 58.08 to 56.57.
Reject this change. Palette indices have different meanings in each
bank. A better test would redither a cell under each palette before
deduplication, with a second check after the merge when SMS exceeds
448 patterns. Game Gear has at most 360 cells, so try that first.

### Retained search and scope

Finish the previous search before trying to match the local RGB
mix. Keep the same candidate diffusion passes, each run over the
whole image. Compare the current result to each alternative using
the sizes above, including partial patches. A different index
pattern can justify another fit of unlocked register channels at
4, 8 or 16 colors. Keep the previous frame unless decoded S2
improves by more than 0.001.

The additional guard measures a return toward the other side of a
strong step (at least 20 luma levels) when the next source step is
within two levels of flat. Subtract the source slope and measure
only the component in the return direction. Sum in both directions
on both axes, using byte-rounded sRGB. Require the sum to stay at
or below the pre-search value, even after channel fitting. Retain the
earlier checks on strong-edge MAE, near-black steps, all steps,
8×8 tone and contrast loss. The latter still allows 0.1 extra level
on average. This metric can also count ordinary dither noise.

Code inspection confines the new selection to RegularSearch::indexed
for plain Amiga automatic palettes with positive strength and clamp
and the existing five diffusion kernels. One plane still uses its
fixed pair. No changes to kernel taps, hardware grids, file writers,
mode dispatch, EHB pairs, HAM6/8, Sliced or Strips. Guarded searches
including VGA, EGA and MSX2 skip the new pass.

### Native decoded quality

[74 paired crops](color-detail.csv) use the same 224×144 opaque,
unscaled inputs, geometry, methods and ordering within each group
as patches-detail.csv. Reused the released scores and native
previews, checking the sources against the originals or digit
fixture and recomputing the local metrics for all 148 frames. For
changed outputs use the baseline --score-vs against each lossless
source after undoing CLI display scaling. Keep the original inputs
and baseline previews under build/encoding-quality/43a8bc15-strokes
and the new previews under build/encoding-quality/56ee1c33-color
locally. Use the guard suffix in both directories.

There were 29 wins, 45 ties and no losses at two decimals. Means
include ties. All columns after S2 are changes in byte luma error.
The dark column uses cases with at least 100 near-black pairs.

| Mode and kernel | Wins / cases | ΔS2 | Edge | Loss | Excess | Dark | Return | 4×4 seams |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lores 2 FS | 4 / 8 | +0.131 | −0.310 | −0.646 | +0.336 | 0 | −0.720 | −3.029 |
| Lores 4 FS | 5 / 8 | +0.299 | −0.025 | −0.084 | +0.058 | −0.181 | −0.155 | −0.463 |
| Lores 8 FS | 1 / 8 | +0.136 | −0.098 | −0.130 | +0.032 | −0.122 | −0.116 | −0.384 |
| Hires 16 FS | 1 / 8 | +0.044 | −0.003 | −0.020 | +0.017 | −0.020 | −0.016 | −0.036 |
| Lores 32 FS | 4 / 8 | +0.130 | −0.021 | −0.028 | +0.007 | −0.085 | −0.034 | −0.153 |
| AGA 64 FS | 2 / 6 | +0.035 | −0.012 | −0.002 | −0.011 | −0.027 | −0.007 | −0.033 |
| AGA 128 FS | 3 / 6 | +0.030 | −0.025 | −0.014 | −0.011 | −0.028 | −0.017 | −0.038 |
| AGA 256 FS | 2 / 6 | +0.022 | −0.010 | −0.004 | −0.006 | −0.004 | −0.010 | −0.015 |
| Lores 2 Atkinson | 2 / 4 | +0.148 | −0.468 | −0.304 | −0.164 | 0 | −0.423 | −1.232 |
| Lores 4 Sierra Lite | 2 / 4 | +0.358 | −0.034 | −0.044 | +0.010 | −0.004 | −0.266 | −0.205 |
| Lores 8 Stucki | 3 / 4 | +0.823 | −0.187 | −0.267 | +0.080 | −0.239 | −0.150 | −0.836 |
| Lores 16 Jarvis | 0 / 4 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| All | 29 / 74 | +0.159 | −0.091 | −0.133 | +0.042 | −0.063 | −0.161 | −0.569 |

- Strong-edge and return error each fell in 27 cases. Dark-pair
  error fell in 19, 8×8 tone in 28 and all-step and seam error in
  29 each. None rose. Contrast loss rose three times, at most 0.087
  on monochrome chuck29. Excess rose 15 times, at most 2.29 on
  monochrome Asterix. RGB MAE increased 19 times, at most 0.445
  on Stucki space3 (+1.92 S2). Its Floyd–Steinberg version gained
  1.09 with fewer scattered dots in the blue field below the helmet.
- Four-color digits rose 6.99 → 7.99 S2. Digit step error fell
  33.31 → 32.38, horizontal 33.59 → 33.40 and vertical 32.86 → 32.35.
  Midtone checker error rose 38.64 → 39.14. The lightest lines still
  wash out. Dark digit error fell 4.83 → 4.74 but the fraction
  flattened rose from 79.39% to 79.48%. On AGA the same fraction
  fell from 4.14% to 3.80% at 64 colors and 0.58% to 0.43% at 128,
  staying zero at 256. At 64 the signed mean dark digit contrast
  moved 6.27 → 6.22 against a 6.64 target.
- The guard kept +0.27 of the +0.34 on monochrome grungy. Return
  fell 73.086 → 73.074 and seam error fell 140.31 → 130.26. Short
  vertical runs are still visible. At 32 colors ramps gained 0.53
  S2 and all-step error fell 0.968 → 0.908. Excess on the strong
  steps remains 4.272. The missing transition still needs a new ink.

### Timing and hardware replay

Measured child CPU seconds including startup and ILBM writes on
Asterix and digits at 224×144 without scaling, alternating which
build ran first. Means of two, with other jobs running, went from
0.295 → 0.408 at one plane, 0.512 → 0.658 at two, 0.792 → 0.910
at three, 1.284 → 1.357 at Hires four and 3.292 → 3.387 at AGA
six. Retain the extra passes for their quality. They reuse the
S2 reference and prepared source, regenerating alternatives one
at a time to avoid storing eight more full-frame maps.

- Independently replayed all 20 timing exports using the ILBM
  bitplane and CMAP reader in check_amiga_export_replay.py. Every
  pixel matched its saved native preview.
- Replayed four more digit ILBMs with Atkinson at one plane,
  Sierra Lite at two, Stucki at three and Jarvis at four against
  both the API and the saved CLI pixels. On a 96×59 crop tested
  Atkinson with strength 0.67, clamp 0.055, register 9 locked
  to #cc1144 and pinned at (4,17). OCS four planes and AGA six
  both matched the API down to the last partial row of patches.
- On that partial crop the four-plane OCS ILBM bytes were identical
  to the release for none, Bayer 4×4, opt-checker, zero strength,
  zero clamp, reserved slots 14–15, a supplied palette and Sliced
  with one change. These are bypass checks.

### Full-frame quality

[24 default-geometry Floyd–Steinberg comparisons](color.csv)
averaged +0.676 S2, 16 wins, eight ties and no losses at CLI
precision. Reused the 20 matching candidate scores in patches.csv.
The final four rows are new comparisons with the starting Release
CLI on the other four eight-color images in channels.csv.

| Plain mode | Wins / cases | Mean ΔS2 |
| --- | ---: | ---: |
| Lores 2 | 0 / 4 | 0 |
| Lores 4 | 4 / 4 | +0.355 |
| Lores 8 development | 4 / 4 | +1.605 |
| Lores 8 held out | 1 / 4 | +0.153 |
| Hires 16 | 4 / 4 | +1.660 |
| Lores 32 | 3 / 4 | +0.283 |

The four ties that motivated this pass gained 1.39, 1.30, 2.85
and 0.88 S2. Only 0457 of the four extra eight-color frames
improved (+0.61). Hires gained more consistently on full images
than on crops, while monochrome went the other way.

### Verification and release

- Ninja reported a truncated dependency file and rebuilt the Release
  targets. Compared the benchmark and final CLI and API binaries.
  Both indexed_refine objects matched the measured object byte for
  byte. All eight sections of the Mach-O __TEXT segment also
  matched for each executable. The 14 analytical tests passed.
  Extended indexed-channel-detail to check four-ink lettering,
  one-plane grungy returns and eight-color space3 shadow steps.
- All 135 cases from survey.py passed through check_api_equiv
  on the native CLI and API, using the 224×144 Asterix input.
  This is preview parity across the inventory, including Sliced,
  Strips, HAM6/8, CPC Plus, SMS and Game Gear. The paired quality
  benchmarks and independent export replays above have narrower
  scope.
- Verified the committed manifests and recomputed the asset hashes
  of both local comparison snapshots, 56ee1c33 and 43a8bc15. The
  current SIMD binary uses 3,651,437 bytes of the 3.60 MiB allowance.
  Live requests to 127.0.0.1 on ports 4173 and 4174 failed in the
  sandbox. The request for outside access was rejected. Check the
  refreshed URLs after the release wrapper builds both WASM variants,
  runs the smoke and manifest checks, pushes and updates the sites.
  No generated assets or deployment in this handoff.
- Verified the source hash and pixels of the cached 320×213 Lanczos
  Makena target. Timed just the affected PNG previews using the
  tools/shootout timer, no duplicate IFF pass. Reused all external
  rows. With psnr.py and external SSIMULACRA2, all four scores
  tied. The four preview PNGs also matched the preceding run byte
  for byte. Lores 32 normal and Best took 3.35 and 63.76 seconds
  (previously 3.01 and 59.33). AGA 256 took 19.93 and 40.08
  (previously 17.47 and 35.92). These are separate sessions.
  Updated [shootout.csv](shootout.csv) and the root README.
  Checked the 35 rows in descending S2 order, 13 exact CSV
  matches, 22 unchanged external rows and both comparisons in
  the text.
- All 74 focused CTests passed on the final Release binaries.
  Coverage includes the new detail checks, AGA, GBA, EGA, VGA,
  Degas, regular and Best indexed scores, plain and Sliced Amiga
  exports including both HAM modes, Strips replay on Lores 1–4
  planes, HAM6, DPF and EHB, and SMS, Game Gear, CPC and CPC
  Plus round trips.

### Next experiments

- For eight-color 0251, 0376 and 0651, log the limiting check
  for each color trial. Test a two-pixel offset of the 4×4 grid
  against keeping 4×4 aligned and summing RGB drift over overlapping
  2×2 windows. On four-ink digits measure midtone checker error and
  the fraction of flattened dark strokes separately. On monochrome
  inspect the length distribution of vertical runs in grungy.
- For 32-color ramps split a register by the sign of its residual
  on the two sides of excessive steps. Rank which other register to
  free by measuring the cost of replacing its dots with the closest
  pair already used nearby. Check Makena on the identical cached
  target if either indexed path changes. For AGA try a channel fit
  on just the registers whose index assignments changed, guarding
  the original frame's return error. Include the high-color ties.
- Try learned two-ink endpoints on CPC Plus Mode 2. For Game Gear
  test the alternative palette with fresh indices as above. For
  Sliced Lores Asterix and EHB space3 test the return and loss
  checks over a register's lifetime, counting the first row after
  each change. Replay Strips at interval boundaries and use HAM6
  and HAM8 as controls.

## 2026-12-14 · Two programmable inks on CPC Plus

Start from a5218734 (encoder ba38478d). The last wrapper finished
its web build and verified the push. Reuse the earlier 320-wide
HAM6 Strips results with Atkinson and default swaps, 360bb4af to
abe87528. Full-frame S2 rose from 79.25 to 79.67 on fantasy.jpg
and 66.99 to 67.22 on photo.jpg.

### Scope and baseline

Inspection of cpc.cpp and the shared API shows that Plus Mode 2
gets two programmable RGB444 inks. The initial quantizer, joint
spatial fit and pair search all run before packing the 16 KiB
screen. The classic four-ink shortlist never runs here. The
two-color Amiga picker assumes black and white, so test a threshold
halfway between the two fitted lumas, including reversed ink order.

Use 640×200 opaque RGB sources without scaling. Center crop the
examples, repeat space3 and ramps twice horizontally, and tile
detail_fixture.py from the top left, clipping to screen size.
Measure the first complete 224×144 pattern separately. With
Floyd–Steinberg the old pattern had 59.07 byte levels of mean
step error on small digits and 68.81 on the checker. All 4,449
near-black digit transitions of at least four levels were flat.

### Experiments on the first eight screens

Use Floyd–Steinberg at the CLI default on digits, Asterix, grungy,
space3, ramps, fantasy, chuck29 and logo. All changes below are
against a5218734, starting at −58.803 mean S2.

- Swap adjacent dots within an 8×8 cell when the two pens are in
  the wrong order by luma or by projection onto the difference
  between their sRGB colors. Sweep both phases in each direction.
  Try whole-frame midpoint diffusion and RGB-aware patches with
  luma gains 0.85 and 1, and edge damping 0 and 64. Then step
  individual channels by one register level with fixed indices.
  Require S2 improvement, the existing detail limits, nonincreasing
  all-step and return errors, and at most 0.1 more contrast loss.
  Eight wins, mean +2.963. The swaps alone bought just 0.13 on
  digits and 0.09 on Asterix. On digits the final step error fell
  on letters and lines but excess on strong steps rose by 2.80,
  and on fantasy it rose by 4.08. On space3 mean absolute RGB
  error rose by 1.52 and on logo by 1.79. Reject this combination.
- Drop the swaps, also try edge damping 512 and guard excess as
  well as loss. Cap absolute RGB error at the original throughout.
  Mean +0.629, five wins and three ties. Both excess and loss
  fell on all five wins. Asterix improved just 0.28, entirely
  from the ink fit. The earlier patch gains disappeared.
- Keep both contrast guards. Compare the midpoint and a second
  pattern carrying full chroma, with squared OKLab lightness
  distance weighted by three. Guard absolute RGB error at the
  start of the channel fit, allowing the local RGB comparisons
  to guide dot placement. Eight wins, mean +2.224. On Asterix
  the color trials made the first six improvements before
  midpoint patches added another 4.52. Mean loss and excess
  across eight screens fell by 2.81 and 1.49 respectively.
  Retain this combination for the independent comparisons.

### Retained search

Run only for automatic CPC Plus Mode 2 with positive strength and
clamp and one of Floyd–Steinberg, Atkinson, Sierra Lite, Stucki or
Jarvis. The original encoding remains eligible. Skip indistinguishable
inks, and skip the luma-only test when both inks have equal luma.
Keep the original pen numbering. Both decision rules use the same
prepared source, serpentine setting, kernel, strength and receiving
clamp. Compare whole frames and 2×2, 4×4 and 8×8 patches. Patches
must improve the existing RGB and step cost without increasing
absolute mean luma error. Each accepted frame must beat the current
S2 by more than 0.001.

Hold the starting limits on strong-edge, dark-pair, all-step, 8×8
brightness and return errors through the last ink adjustment. Limit
each increase in mean contrast loss and excess to 0.1 byte. Finally,
try each legal ±1 change to a channel of each ink in blue, green,
red order. Keep the pattern fixed and avoid merging the two inks.
Share the absolute sRGB check with classic Mode 1. On Plus it applies
to channel changes relative to the winning pattern before refitting.

### Detail review

On the first complete digit pattern, step error fell from 59.07
to 53.24 on digits, 59.32 to 53.29 on horizontal lines, 63.93 to
57.37 on vertical lines and 68.81 to 61.85 on the checker. Fewer
stray dots in the midtones do not mean every stroke survived.
The fraction of flat digit steps rose from 65.84% to 67.44% and
the checker went from 61.66% to 66.10%. The dark band still
collapses to a single ink. On ramps the dark-pair error fell
from 13.30 to 10.14 while the strong transitions stayed unchanged.

### Measured quality and export replay

[20 no-scale comparisons](cpc-detail.csv) use the same lossless
PNG per pair. The grb_le column lists the four bytes in file order.
Independently decoded all 40 exported screens and palettes with
check_sms_cpc_roundtrip.py, including the eight unused tails and
the upper nibble of each palette word. Rescoring those PNGs with
`--score-vs` against the input reproduced every CLI S2 at printed
precision. Fifteen winners changed inks and five kept the old pair.
The final development screens and palettes matched the third trial
byte for byte. Saved sources and native decoded images locally in
the ignored build/encoding-quality/a5218734-cpc directory.

| Group | S2 wins | Mean ΔS2 |
| --- | ---: | ---: |
| Development, Floyd–Steinberg | 8/8 | +2.224 |
| Other images, Floyd–Steinberg | 8/8 | +2.314 |
| Four other diffusion kernels | 4/4 | +4.710 |
| All native screens | 20/20 | +2.757 |

The other kernels gained 2.96 on Atkinson digits, 11.53 on Sierra
Lite Asterix, 4.25 on Stucki grungy and 0.10 on Jarvis space3.
Across all 20 pairs, strong-edge MAE fell 57.275 → 53.414, loss
29.661 → 27.263, excess 27.614 → 26.151 and return 13.581 → 11.809.
Excess rose by 0.014 on grungy and 0.046 on maui. On grungy absolute
error on the adjacent flat steps rose by 0.022 even though their
mean return fell. All three increases used Floyd–Steinberg.
Dark-pair error fell on nine screens and tied on the other nine
with dark pairs, averaging 5.363 → 4.994. Grungy had no dark pairs.
Every screen improved all-step, seam, 8×8 brightness and RGB error.

Four default-size whole-image tests with Floyd–Steinberg also
improved. CLI S2 on the web examples photo.jpg and fantasy.jpg
went from −43.47 to −42.63 and −64.10 to −64.07. On the repository
examples asterix.png and chuck29.png it went from −64.23 to −62.39
and −59.79 to −57.92. Decoded these exports for local inspection.
Only the no-scale group above has independent source-step metrics.

Alternated the first executable on digits, Asterix, space3 and
grungy. Mean child CPU including startup and screen and palette
writes rose from 0.917 to 1.857 seconds. All eight repeated
exports matched the measured bytes. Keep the cost for quality.

### Stroke direction and remaining trade-offs

Extended region_contrast in detail_fixture.py to distinguish flat,
reversed and correctly oriented steps. These fractions use pairs
with at least four luma levels of source contrast. The analytical
tests include a known mixture and a fully inverted checker.

| Floyd–Steinberg region | Correct direction before → after | Reversed before → after |
| --- | ---: | ---: |
| Digits | 28.59% → 28.83% | 5.56% → 3.73% |
| Horizontal | 31.43% → 32.25% | 3.24% → 1.81% |
| Vertical | 30.01% → 31.16% | 6.69% → 4.12% |
| Checker | 35.56% → 31.61% | 2.79% → 2.28% |

The checker loses some correct transitions even though errors
and reversals fall. Atkinson also loses some correct steps on
digits (27.81% → 27.59%) and checker (29.36% → 27.37%). Dark
digit steps stay flat with both kernels. A dot of the bright
ink changes luma by far more than twice the dark strokes' eight
levels, so any such step costs more absolute error than a flat
pair. In a future test, compare a repeated stroke's integrated
contrast across copies as well as individual step error. Separate
near-black text printed on a bright screen from low-key scenes
where the two inks can both be dark.

### Low-key screen

Test that last distinction separately from the 20 comparisons.
Tile just rows 96–143 of the same fixture to 640×200 from the
top left with no resampling and default Floyd–Steinberg. Decode
the screen and both GRB words, then rescore. Both builds chose
black and #111111. S2 increased from 18.12 to 29.97. Every source
pair is near-black and none meets the strong-edge threshold.
All-step error fell 4.638 → 4.284 and 8×8 brightness error fell
2.220 → 1.700. In the first 224×48 tile, correct digit transitions
rose 13.04% → 19.83%, horizontal 30.69% → 45.98% and checker
24.70% → 32.87%. Vertical lines still entirely disappear in the
brighter half of the dark ramp. The new CPC regression test covers
both the mixed and low-key cases.

### Compatibility and scope

- Six bypasses gave byte-identical screens and palettes on the
  mixed target, using none, Bayer 4×4, opt-checker, Gilbert, zero
  strength and zero clamp. Default exports also matched for classic
  Modes 0–2 and Plus Modes 0–1. The 96×48 Lores ILBMs from that
  source matched at OCS 1–5 and AGA 6–8 planes.
- Seven CPC Plus comparisons matched the API screen and palette
  bytes and every preview pixel after independent CLI export replay.
  These used Floyd–Steinberg digits, Asterix and space3 plus all
  four alternate kernels from the table. Atkinson Asterix with
  strength 0.67 and clamp 0.055 also passed CLI/API pixel comparison.
- The native Release build initially mixed old and new objects
  during the trial. After reconfiguring and rebuilding, both
  cpc.cpp and indexed_refine.cpp objects matched those measured
  byte for byte for both executables. All eight Mach-O __TEXT
  sections matched apart from the generated version string.
  All 14 analytical tests passed. The new cpc-plus-two-ink-detail
  test rejected the old encoder on its mixed-target stroke errors.
- All 135 cases from survey.py on the 224×144 Asterix input
  matched between the native CLI and API in check_api_equiv.py.
  This covers preview parity across the inventory, including
  both HAM families, Sliced, Strips and all six CPC modes.
  It is separate from quality measurements and export replay.
- All 85 focused CTests passed on the rebuilt targets, including
  the new regression, CPC format and rejection tests, SMS, Game
  Gear and CPC round trips, and regular indexed detail and score
  checks. Amiga export replay included AGA 64–256, plain and
  Sliced HAM6 and HAM8, Sliced DPF, and Strips on Lores 1–4,
  HAM6, EHB and DPF.
- Separately exercised reversed pen order in the two-ink helper
  with the digit source, RGB444 #dbc then #212, Floyd–Steinberg
  strength 0.76 and the default Settings clamp. It retained the
  brighter first pen and improved S2 from −63.10 to −60.63.
- Makena has no affected row. Reuse the existing measurements.
  Verified all 35 rows in descending S2 order, 13 exact matches
  against shootout.csv, 22 unchanged external rows and both prose
  comparisons. The root README change describes CPC Plus only.
- Verified both local snapshot manifests against their commits and
  recomputed the asset hashes for a5218734 and 56ee1c33. Requests
  to 127.0.0.1 on ports 4173 and 4174 failed in the sandbox and the
  request for outside access was rejected. The wrapper owns both
  WASM builds, smoke tests, manifest, push and site refresh after
  this handoff. Recheck live URLs after the refresh.

### Follow-up inspection and ideas

- Thomson TO8 640×2 is another two-ink target with the same native
  dimensions. Inspection of thomson.cpp and thomson_palette_refine.hpp
  found a joint and pair fit after median cut. The result cache is
  keyed by palette alone. A new pattern with the same colors would
  return the old screen. Try midpoint and chroma patches after that
  cache, repack page B then A for each group of sixteen pixels,
  and verify both 8,000-byte pages. Move by one entry in the TO8
  intensity table for channel trials. Do not assume evenly spaced
  RGB444. Compare the two fixtures and include a pair of nearly
  equal lumas with opposite chroma. This is code inspection only.
- Return to regular indexed AGA and try a signed-stroke check for
  channel fitting just the changed assignments. For the remaining
  32-color ramps overshoot try splitting an ink by residual sign
  and charge neighboring 2×2 mean color error when freeing its slot.
  Keep the existing AGA and OCS Makena rows unless their paths change.
- For the remaining Sliced Lores and EHB edge regressions, measure
  the first step across register changes separately from continuing
  uses, then test the return limit over the affected pixels. Also
  check Strips interval boundaries in exported bytes, with both
  HAM modes as Sliced controls. For Game Gear redither each cell
  under both banks before merging and check the 360-cell case.

## 2026-12-14 · Local decisions in high-color AGA diffusion

Start from 2acd76e5 (encoder ceeab50d). The wrapper verified its
previous web build and push. Reuse the full-frame 320-wide Atkinson
HAM6 Strips results with default swaps, 360bb4af to abe87528.
Fantasy.jpg improved 79.25 → 79.67 S2 and photo.jpg 66.99 → 67.22.

### Inspection and test plan

The last color comparison left 11 of 18 AGA cases tied, including
three exact ramps. In indexed_refine.cpp the large automatic palettes
try only 4×4 and 8×8 patches. An entire patch can fail the tone test
even if two smaller changes would cancel. Try finer selections from
the requested diffusion kernel and check the 8×8 means, strong edges,
one-pixel returns and near-black strokes against the finished frame.
Keep the five diffusion kernels and the existing explicit bypasses.

### First screens

On 224×144 no-scale Lores AGA 64 with Floyd–Steinberg, use the
digit fixture and center crops of Asterix, chuck29, space3, ramps
and grungy. Checked the 18 prior high-color native images against
the source crops and every detail column in color-detail.csv.
Use the baseline CLI to rescore the decoded images against these
same lossless sources, keeping ties at two decimals.

- Try the existing eight alternate diffusion patterns, each with
  2×2 then 1×1 selection after the 4×4 and 8×8 searches. Asterix
  improved 82.91 → 82.96 S2. Strong-step error fell 6.033 → 5.998
  and return fell 1.223 → 1.170. All five other images tied.
- Replace the per-patch tone test with a running 8×8 signed sum.
  Accept a local change only if it does not increase the magnitude
  of that sum. Six ties. An early change can leave little freedom
  for later dots. Try selecting locally first, then testing the
  combined effect across the enclosing tile.
- Assemble fine changes of size 1, 2 or 4 and then compare 8×8
  tiles of that result with the current frame. This improved 14
  of 18 Floyd–Steinberg cases at two decimals across 64, 128
  and 256 colors. On 64-color digits, S2 rose 88.22 → 88.33
  and dark step error fell 1.362 → 1.288. Yet the dark checker
  went from 9.20% to 9.74% flat, dark vertical strokes from
  11.60% to 11.66% and dark digits from 3.80% to 3.82%.
- Screen an additional sign check on both patch sizes. For each
  changed pixel, consider its four neighbors, using the existing
  index outside the patch. If both source lumas are below 32
  and the step spans at least four levels, preserve any correct
  direction, including across a tile boundary. This costs 0.01
  S2 against the unguarded 64-color digit trial. It lowers those
  three flat fractions to 8.65%, 10.88% and 3.57%. On space3 it
  improves the gain from 0.15 to 0.24 S2. Keep this version.

### Retained search

Only regular automatic Amiga palettes above 32 colors reach this
new stage. The original luma and color passes finish first. Reuse
the same palette, source and S2 reference. Regenerate one alternate
pattern at a time with the selected diffusion kernel, preserving
strength, clamp and serpentine settings. At both sizes compare
local RGB sums, luma errors and horizontal and vertical steps
including the current neighbors across the border. A patch must
improve that cost without increasing absolute mean luma error.
The 8×8 decision can retain some of the finer changes and reject
others. Include partial tiles on the right and bottom.

Each accepted frame must beat the current S2 by more than 0.001.
Anchor the existing limits on strong-edge, near-black, all-step,
8×8 tone and one-pixel return errors to the finished color pass.
Keep its 0.1 byte allowance on mean contrast loss. An extra full
index map holds the finer changes during the second comparison.

### Compatibility and inspection

- On a 96×59 top-left crop of the fixture the AGA 64 ILBMs matched
  the release byte for byte with none, Bayer 4×4, opt-checker,
  Gilbert, zero clamp, zero strength, slots 62–63 reserved, a
  supplied palette and Sliced with one change. Default exports
  also matched for OCS Lores at depths 1–5, EHB, HAM6 and HAM8.
- With Atkinson at 0.67 strength, 0.055 clamp, register 9 locked
  to #cc1144 and pinned at (4,17), independently replayed the
  bitplanes and CMAP with check_amiga_export_replay.py. Every
  pixel agreed with the API at 96×59 including the last partial
  row for Hires AGA 64, interlaced Lores 128 and interlaced
  Hires 256.
- Inspection only for a future Sliced trial. In copper.cpp,
  refine_sliced_pixels already renders both serpentine phases on
  the same plan. Select between those decoded pixels locally and
  copy the corresponding indices. Repack and rerender before the
  frame test. Use the field-specific clipped preview for Lores.
  Selecting directly from planned palettes would miss writes
  dropped by the per-line cap. For HAM Strips a SET can change
  later MODIFY results, so replay to the next SET or line end.

### Decoded quality

[30 native pairs](nested-detail.csv) yielded 24 wins, six ties and
no losses at two decimals. All inputs are opaque 224×144 RGB PNGs
made without resampling. Use the same six development sources at
all three depths. Add eight other center crops with Floyd–Steinberg
and four other kernels on the original images. The latter 12
use the starting Release encoder for their baseline. Invert display
scaling before scoring. Kept sources and native previews locally
in the ignored build/encoding-quality/2acd76e5-aga directory
with base and candidate suffixes.

Changes in byte luma error include ties. Require at least 100
near-black pairs for the dark mean. Return counts the part of a
nearly flat step immediately beside a strong edge that swings back
past the source slope. It can include diffusion noise.

| Group | S2 wins | ΔS2 | Edge | Loss | Excess | Dark | Return | 4×4 seams |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 64 FS | 5/6 | +0.090 | −0.035 | −0.026 | −0.009 | −0.031 | −0.018 | −0.050 |
| 128 FS | 5/6 | +0.055 | −0.031 | −0.018 | −0.013 | −0.027 | −0.019 | −0.044 |
| 256 FS | 4/6 | +0.043 | −0.022 | −0.015 | −0.007 | −0.007 | −0.011 | −0.030 |
| Other images FS | 6/8 | +0.104 | −0.037 | −0.015 | −0.022 | −0.051 | −0.014 | −0.064 |
| Other kernels | 4/4 | +0.080 | −0.019 | −0.016 | −0.004 | −0.026 | −0.016 | −0.039 |
| All | 24/30 | +0.076 | −0.030 | −0.018 | −0.012 | −0.030 | −0.015 | −0.047 |

- The three ramps stay exact. At 256 colors macaw tied and
  Asterix and fromthe gained detail at unchanged printed S2.
  Strong-edge, seam, all-step and 8×8 mean errors fell on 26
  crops each. Dark error fell on 16 and return on 23. None rose.
  The alternate kernels gained 0.06 on Atkinson digits, 0.12 on
  Sierra Lite space3, 0.03 on Stucki Asterix and 0.11 on Jarvis
  chuck29.
- Contrast loss rose once (+0.00004 on Asterix 256). Excess rose
  twice, by at most 0.0073 on chuck29 64. Error on adjacent flat
  steps rose by 0.0025 on Stucki Asterix and 0.00275 on jungle.
  RGB MAE rose on 13 crops, most on fantasy 64 (+0.042, +0.34 S2).
- Checked the sign of every decoded near-black source step of at
  least four luma levels independently in both axes. Of 88,540
  eligible pairs, 84,976 → 85,199 had the right direction and
  reversals fell 298 → 268. No previously correct step became
  flat or reversed. Correct direction alone does not guarantee
  contrast. At 128 colors mean dark digit contrast fell from
  6.37 to 6.35 against a 6.64 source. At 64 colors digit MAE
  fell 2.21 → 2.14, horizontal 1.37 → 1.31, vertical 1.98 →
  1.92 and checker 2.50 → 2.43.
- For two additional full images resize the web JPEGs once to
  320×213 with Pillow Lanczos, then encode the lossless targets
  without scaling using Floyd–Steinberg. On fantasy 64 decoded
  S2 rose 77.08 → 77.10, edge MAE fell 7.061 → 6.998 and return
  fell 2.563 → 2.543. On photo 128 S2 rose 86.51 → 86.55, edge
  MAE fell 4.535 → 4.523 and return fell 1.468 → 1.354, though
  contrast loss rose 2.390 → 2.409. Both retained every correct
  dark step, adding nine and one respectively.

### Replay and cost

- Alternated the first Release executable on digits and Asterix at
  64 colors with Floyd–Steinberg, space3 at 128 with Sierra Lite
  and Asterix at 256 with Stucki. Mean child CPU including startup
  and ILBM export went from 5.829 to 6.106 seconds. Each pair
  took 3.10 → 3.15, 3.03 → 3.25, 5.89 → 6.49 and 11.29 → 11.53
  seconds respectively. Other jobs ran concurrently.
- Independently decoded all eight exports against the saved native
  previews. All four new results matched the API pixel for pixel.
  Recomputed the detail columns for all 60 saved images. In native
  review the changes are subtle, even on fantasy and space3 at
  64 colors. The 64-color digit pattern changes 1,292 of 32,256
  pixels.
- Replayed a ninth export for the 256-color macaw tie. Its 256
  CMAP entries contain 255 distinct colors, all visible. Slots
  zero and one both hold black. All 13 black pixels select zero.
  Index one is the only unused slot. The existing refill checks
  unused indices before patch selection and redithers the whole
  frame. Try a local cluster fit on the finished pattern with
  that slot, preserving locks and the zero register.

### Verification

- All 14 analytical tests passed. Extended indexed-refill-detail
  with the 64-color digit case, including stroke directions in
  the dark band. It rejects the starting encoder.
- All 135 survey.py cases matched with check_api_equiv on the
  224×144 Asterix target. This is CLI/API preview smoke coverage,
  including HAM6, HAM8, Sliced, Strips and the non-Amiga modes.
  Shared mode dispatch is unchanged. The crop and hardware
  comparisons above are separate.
- Ninja reported a premature end of file and rebuilt both Release
  targets. Both indexed_refine objects matched the measured object
  byte for byte. Compared all 12 file-backed Mach-O sections of
  each benchmark executable with its rebuilt counterpart. All
  matched apart from one character of the generated API version
  string. Both machine code sections matched exactly.
- All 50 focused CTests passed. These include the new regression,
  indexed and CPC Plus detail, palette fit parity and score floors,
  AGA 64–256 replay, plain and Sliced HAM6 and HAM8, Sliced DPF
  and Strips replay on Lores 1–4, HAM6, EHB and DPF.
- Verified the previous wrapper's current and previous snapshot
  manifests and recomputed the assets hashes for 2acd76e5 and
  a5218734. Live checks on 127.0.0.1 ports 4173 and 4174 failed
  in the sandbox and the approval request for outside access failed.
  The wrapper rebuilds both WASM variants and the site, checks smoke
  tests and the manifest, then pushes and refreshes those sites
  after handoff. Verify the live URLs after that refresh.

### Makena

Verified the cached source SHA-1 and pixel equality of the target
with the 320×213 Lanczos resize. Timed only the two affected PNG
commands after tests finished, using the timer and arguments from
tools/shootout/run.sh. Scored with its psnr.py and external
SSIMULACRA2. Skipped duplicate IFF timing. Regular AGA 256 rose
87.35 → 87.50 S2 and 29.31 → 29.40 dB. Best rose 87.59 → 87.72
and 29.17 → 29.28 dB. Wall times of 29.24 and 47.57 seconds
exceeded the previous session's 19.93 and 40.08. Use the paired
CPU measurements above for a closer cost comparison.

Updated [the two AGA rows](shootout.csv) and the root README.
Verified 35 rows in descending S2 order, 13 exact CSV matches,
22 unchanged external rows and both prose comparisons.

### Next experiments

- Start with the duplicate black on macaw. Try assigning the spare
  slot to the residual centroid of a high-error 8×8 tile. Compare
  nearby tiles with and without that color, protecting dark strokes
  at their boundaries. Test the same approach on 32-color ramps
  after charging the cost of freeing an occupied slot.
- Try the nested selection at four, eight and sixteen colors,
  checking whether attribution of drift to overlapping 2×2 windows
  improves the Hires and Jarvis ties. For monochrome, count long
  vertical runs on grungy before accepting local changes.
- Test the two-phase Sliced pixel selection described above on
  Lores Asterix and EHB space3. Include changes in the first row
  of a new register value separately from later rows. Replay
  Strips interval boundaries and include both HAM modes as controls.
  Also carry the shadow direction check to the low-key CPC Plus
  target and test the nonuniform TO8 table on the same source.

## 2026-12-14 · Diffusion in small indexed palettes

Start from d6d75f7b (encoder f7e038f4). The previous wrapper verified
the web assets and origin/main. Carry forward the 320-wide HAM6
Strips results from 360bb4af to abe87528 with Atkinson and default
swaps. Fantasy.jpg rose 79.25 → 79.67 S2 and photo.jpg 66.99 → 67.22.

### Inspection and plan

The color trial tied on seven of eight Hires 16 Floyd–Steinberg
crops and all four Lores 16 Jarvis crops. At small palette sizes
the last patch pass makes independent 2×2, 4×4 and 8×8 decisions.
Test fine changes together inside the 8×8 tile as in AGA. Compare
local color accounting at overlapping windows and check correct
stroke direction, especially on the dark fixture and midtone checker.

### Development trials

Use the 48 one- through four-plane rows in color-detail.csv.
Verify the original 224×144 opaque center crops and generated
digits, then recompute the baseline detail columns from the saved
native output. The previous CPC Plus and high-color AGA changes
did not touch these paths. Use the starting Release CLI to score
each new native PNG against the same source with --score-vs.

- At 1×1, 2×2 and 4×4, try changes from one alternate diffusion
  pattern and check the composite again at 8×8. Keep the AGA
  protection for near-black strokes. This won 22 of 48 at two
  decimals, gaining 0.104 S2 on average. Strong-edge MAE fell
  0.062 and return 0.082. Of 171,760 dark steps of at least
  four levels, correct signs rose 59,461 → 60,216 and reversals
  fell 1,016 → 853. No correct dark step was lost. However the
  fraction correct on midtone digits slipped 39.66% → 39.43%
  at one plane and 61.50% → 61.43% at three. Test protection
  across all brightness levels, including weak strokes.
- For 1×1 choices, require the total squared RGB drift to fall
  across the up to four 2×2 windows containing that dot. Use the
  current frame for the other three dots in each window. With
  the shadow-only check this raised the total to 26 wins and
  +0.121 S2, including six Hires wins. However 8,825 previously
  correct steps of at least four levels became flat or reversed
  outside the shadows. The first trial lost 8,464 such steps.
- Instead keep every correct step of at least four levels at
  all brightnesses, without the overlapping color check. This
  won 30 of 48 with +0.178 S2. Hires Asterix gained 0.11 and
  space3 gained 0.59. Correct steps rose 702,910 → 709,217
  out of 1,549,580, with none lost. Reversals fell 64,298 →
  62,975, but 369 flat steps went the wrong way, including 25
  in the dark band. On grungy monochrome, runs of at least four
  same-color vertical pixels went from 1,598 to 1,599. Runs
  of eight or more stayed at 80. Try forbidding new reversals
  too, both with and without the overlapping color check.
- Forbid both losses of correct steps and flat-to-reversed
  transitions. Without overlapping windows this won 32 of 48
  with +0.169 S2. Adding the window test won 33 with +0.182,
  raising the Hires average from +0.125 to +0.158, including
  two more previously tied crops (chuck29 and ramps). It gave
  up the +0.04 on Hires shooter. Across all 48, mean excess
  rose by 0.025 instead of 0.049. The version without windows
  reduced strong-edge, dark and return errors more on average.
  Keep the windows for the S2 gains and smaller rise in excess.

### Retained search

For plain indexed Amiga output with 2, 4, 8 or 16 inks, keep the
finished palette and compare the current dots against eight new
diffusion passes with that palette. Use the requested kernel, clamp,
strength and serpentine setting. Reuse the nested AGA selection,
including partial tiles, with two changes for small palettes.

- At both scales check the sign of changes in byte luma for each
  horizontal and vertical pair with source contrast of at least
  four. Check across patch boundaries using the current neighbor
  index. Protect correct and flat steps as above. Freeze register
  values after this pass so a channel fit cannot undo the check.
- When replacing a single dot, also check the surrounding mix.
  In each complete 2×2 window containing the dot, sum the four
  RGB residuals. Require the sum of squared lengths of those
  vectors over the windows to fall. This lets a dot that looks
  wrong alone stay if it compensates for its neighbors.

Keep the previous palette fit and completed color search eligible.
Each new frame needs more than 0.001 S2 improvement. Use the same
limits on strong-edge, dark, all-step, 8×8 tone and one-pixel
return error as AGA, including the 0.1 byte allowance for increased
mean contrast loss. No additional stored patterns beyond the
nested pass's temporary index maps.

### Measured native quality

[48 crop pairs](stroke-direction-detail.csv) gave 33 wins, 15
ties and no losses at two decimals. Means include ties. Each FS
group uses digits-aa, asterix, chuck29, space3, ramps, grungy,
fantasy and shooter. Other kernels use the first four. All changes
after S2 are byte luma errors. For the dark mean require at least
100 pairs where both source lumas are below 32. Return measures
a swing back toward the other side of a strong step on its nearly
flat flank and can include ordinary dither noise.

| Mode and kernel | Wins / cases | ΔS2 | Edge | Loss | Excess | Dark | Return | 4×4 seams |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lores 2 FS | 2 / 8 | +0.028 | −0.032 | −0.090 | +0.059 | 0 | −0.090 | −0.040 |
| Lores 2 Atkinson | 0 / 4 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| Lores 4 FS | 7 / 8 | +0.341 | −0.017 | −0.073 | +0.057 | −0.531 | −0.143 | −0.138 |
| Lores 4 Sierra Lite | 4 / 4 | +0.143 | −0.024 | −0.112 | +0.088 | −0.206 | −0.087 | −0.184 |
| Lores 8 FS | 7 / 8 | +0.430 | −0.061 | −0.063 | +0.002 | −0.113 | −0.081 | −0.276 |
| Lores 8 Stucki | 3 / 4 | +0.033 | −0.024 | −0.023 | −0.002 | −0.008 | −0.030 | −0.031 |
| Hires 16 FS | 7 / 8 | +0.158 | −0.041 | −0.027 | −0.014 | −0.035 | −0.028 | −0.094 |
| Lores 16 Jarvis | 3 / 4 | +0.093 | −0.013 | −0.016 | +0.004 | −0.024 | −0.007 | −0.032 |
| All | 33 / 48 | +0.182 | −0.030 | −0.055 | +0.025 | −0.133 | −0.067 | −0.112 |

- Verified the sign of every source step of at least four luma
  levels on both axes. Of 1,549,580 eligible pairs, correct signs
  rose 702,910 → 709,074 and reversals fell 64,298 → 62,803. No
  correct step became flat or reversed and no flat step reversed.
  Of 171,760 dark pairs above threshold, correct signs rose
  59,461 → 60,453 and reversals fell 1,016 → 839. On the
  430,980 strong edges (at least 20 levels), 590 more had the
  correct sign. Protection applies to the final patch search.
  It cannot restore every stroke flattened in earlier stages.
- Strong-edge MAE fell on 29 crops, dark MAE on 22, return on
  28, all-step and 8×8 tone error on 34 each. None rose. Excess
  rose on 20 crops, most on monochrome shooter (+0.469 with loss
  down 0.723). Loss rose four times, by at most 0.033 on Lores
  eight-color grungy. Adjacent-step MAE rose three times, by at
  most 0.085 on Hires grungy. Seam error rose once, by 0.009 on
  Stucki space3. RGB MAE rose 11 times, by up to 0.041 on Lores
  four-color ramps.
- On Hires digits, S2 rose 60.96 → 61.10, dark checker direction
  accuracy rose 33.71% → 37.02% and the fraction of flat dark
  digit steps fell 52.78% → 51.50%. Mean dark digit contrast
  went further past its 6.64 target, 6.83 → 7.01. Hires Asterix
  rose 56.00 → 56.04 and edge error fell 13.39 → 13.30. Space3
  rose 46.23 → 46.71, with edge error down 12.44 → 12.37.
- On Lores eight-color digits, S2 rose 44.31 → 44.69 and digit,
  horizontal, vertical and checker step errors fell from 13.71,
  13.18, 12.86 and 15.95 to 13.52, 13.06, 12.65 and 15.86.
  Just 3.97% of dark vertical strokes survive in either frame.
  At four colors Sierra Lite gained 0.19 on digits. Midtone
  checker MAE fell 40.06 → 39.95 but Floyd–Steinberg tied.
- Kept native sources and previews locally under the ignored
  build/encoding-quality/d6d75f7b-small directory with base and
  combined suffixes. At native size the eight-color digit changes
  are subtle. The bottom band still looks mostly blank. Ramps
  gained 2.10 S2 there through changes within the ramps. The
  288 strong steps still have 18.74 MAE. On monochrome grungy,
  vertical runs of four or more identical dots fell 1,598 →
  1,594. Runs of eight or more stayed at 80 (longest 16).

### Scope and other paths

- Inspected finish_plain and both native callers. The additional
  pass requires RegularSearch::indexed and the ordinary automatic
  palette path. One plane still uses black and white. It leaves
  explicit palettes, transparency, reserves, non-diffusion modes,
  zero strength and zero clamp alone. Regular 32 colors, high-color
  AGA, EHB, HAM6/8, Sliced, Strips, CPC Plus and guarded searches
  such as EGA, VGA and MSX2 retain their earlier decisions. Shared
  dispatch and output formats are unchanged.
- In copper.cpp, Sliced trials compare whole rendered frames.
  To apply a similar sign check there, compare the colors after
  field-specific clipping on each side of a vertical step. A
  register number alone does not identify a color on the next
  row. In strips.cpp, diffuse_strips retains both previews and
  index maps during the phase decision. A dot taken at the same
  coordinate from either Lores phase has passed that coordinate's
  boundary mask. Use those alternatives before any DBS post-pass,
  then independently replay the final MOVE sequence. These are
  inspection findings, with no new quality claim for Copper modes.

### Verification

- Independent analysis of all 96 native previews reproduced the
  detail columns and checked the sign constraints. Checked each
  baseline row against color-detail.csv and the group means and
  win counts against the new CSV. All 14 analytical tests passed.
  The expanded indexed-channel-detail regression rejects the
  baseline on four-color Sierra Lite. It also checks eight-color
  stroke direction, Hires checker detail and luma errors.
- On a 96×59 top-left digit crop, the four-plane OCS ILBMs matched
  the release byte for byte with none, Bayer 4×4, opt-checker,
  Gilbert, zero strength, zero clamp, slots 14–15 reserved, a
  supplied palette and Sliced with one change. Lores five planes,
  HAM6, HAM8 and EHB at default diffusion matched too.
- Independently replayed exported bitplanes and CMAP on the
  partial crop with AGA Atkinson at strength 0.67, clamp 0.055,
  register 5 locked to #cc1144 and pinned at (4,17). Hires four
  planes, interlaced Lores three and interlaced Hires four all
  matched API pixels including the partial last row of tiles.
- No Makena mode in the shootout uses 1–4 regular planes.
  Reused all rows with no encodes. Verified the cached Lanczos
  target pixels, 35 rows in descending S2 order, 13 exact
  matches to shootout.csv, 22 unchanged external entries and both
  README comparisons.
- Recomputed the two local snapshot asset hashes and matched
  the committed manifests at d6d75f7b and 2acd76e5. The sandbox
  blocked loopback and the request for outside access failed.
  Live comparison on ports 4173 and 4174 remains unverified.
  The previous SIMD binary used 3,663,608 bytes of 3.60 MiB.
  The wrapper builds both WASM variants and the site, runs smoke
  and manifest checks, pushes and refreshes the sites after
  handoff. Verify the refreshed URLs at that point.

### Export replay and timing

Alternated the release and trial CLI on eight of the 224×144
crops. Measured child CPU including startup and IFF writes while
other jobs ran. Mean time rose 0.813 → 1.015 seconds (+24.8%).
The depth-specific means use two inputs each.

| Planes | Inputs | Before (s) | After (s) |
| --- | --- | ---: | ---: |
| 1 | digits and shooter FS | 0.396 | 0.504 |
| 2 | space3 Sierra Lite and Asterix FS | 0.583 | 0.816 |
| 3 | digits FS and chuck29 Stucki | 0.906 | 1.123 |
| 4 | Hires digits FS and Lores chuck29 Jarvis | 1.369 | 1.616 |

Independently decoded all 16 ILBM exports using the bitplane and
CMAP reader in check_amiga_export_replay.py. Every pixel matched
the corresponding saved native preview. Also compared the eight
trial previews directly to the API at this size. All matched.

### Full-frame S2

[20 full-frame comparisons](stroke-direction.csv) use default
geometry and Floyd–Steinberg on independent test-suite images.
Reuse the matching released scores in color.csv. At CLI precision
13 improved and seven tied for a mean gain of 0.101 S2. All four
Hires 16 cases improved (mean +0.168). Lores eight colors won
seven of eight (mean +0.130), including the three earlier ties
0251 (+0.28), 0376 (+0.12) and 0651 (+0.05). Four colors won
two of four (mean +0.078). All four monochrome cases tied.
These are whole-frame scores only. The crop measurements above
are the evidence for changes in local contrast.

### Release checks

Ninja reported a premature end of file in its dependency data and
rebuilt both Release targets. To run verification during that build,
compiled the final indexed_refine.cpp using the Release compile
command and linked both programs with the corresponding Ninja link
commands in the ignored comparison directory. The trial object and
final object matched byte for byte. All 12 file-backed Mach-O
sections of the measured and verification CLIs matched.

All 37 focused CTests passed with the generated CTest commands
pointed at those two executables. They cover indexed detail and
palette fit parity, score floors, ILBM replay on monochrome, Lores,
Hires, EHB, Sliced OCS, AGA and DPF, plain and Sliced HAM6 and HAM8,
and Strips replay on Lores one through four planes, DPF, EHB and HAM6.

All 135 survey.py cases passed through check_api_equiv on those
Release binaries using the 224×144 Asterix crop. This is native
CLI/API preview smoke coverage of the whole inventory, including
HAM6/8, Sliced and Strips. Both rebuilt indexed_refine objects
matched the measured object byte for byte. All 12 file-backed
sections of each final CMake executable matched its tested
counterpart. Only the Mach-O UUID and code signature differed.

### Next experiments

- Try a new ink for the dark vertical lines missed at four and
  eight colors. Split the existing near-black cluster at the
  median luma of the weak steps it flattens. Rank possible donor
  registers by the cost of a two-ink substitute in their 2×2
  neighborhoods. Compare with a fixed-palette change of diffusion
  phase on the Jarvis digit tie. Track correct strokes and signed
  mean contrast together to catch overshoot such as Hires digits.
- For the one-plane ties test exchanging adjacent black and white
  dots from alternate phases as a pair, keeping 8×8 tone constant.
  Compare run lengths on grungy and the four Atkinson cases.
  For 32-color ramps and the spare AGA register on macaw, try
  fitting the missing side of a step before reassigning its dots.
  Reuse the cached shootout if any of those paths change.
- Test selection from the two rendered phases in Sliced and Strips
  as above. Start with Lores Asterix and EHB space3 and report
  boundary changes separately. For non-Amiga output test the
  direction check on the two programmable CPC Plus inks and
  measure the first TO8 channel interval on low-key strokes.

## 2026-12-14 · One-plane diffusion and dot placement

Start from 8bbe2e37 (encoder ab668d91). The previous release
passed its web manifest check and the wrapper verified origin/main.

### Inspection and plan

The previous one-plane search tied on all four full frames and
four Atkinson crops. Comparing individual dots can reject a change
that helps a neighboring dot. Test exchanges between adjacent black
and white pixels inside an 8×8 tile. Keep tile brightness exact
and check the direction of each incident source step of at least
four byte luma levels. Compare exchanges suggested by an alternate
diffusion pattern with a search over all neighboring pairs. Measure
contrast loss, excess, returns and repeated runs as well as S2.

### Initial experiments

Use the twelve one-plane rows in stroke-direction-detail.csv. Check
the stored crops against the opaque centers of the originals and the
generated digit fixture. Recompute baseline detail metrics from the
released previews. Use the baseline CLI with --score-vs to rescore
native trial PNGs. Each trial retains the current result unless S2
improves by more than 0.001 with no increase in strong-edge, all-step,
dark, 8×8 tone or return error.

- Compare squared residual after separable [1,2,1] filtering. Restrict
  swaps to the two dots flipped by an alternate midpoint pass of the
  requested kernel, trying both starting directions. Ramps gained
  0.26 S2 with 90 changed pixels. The other eleven tied. Letting any
  two adjacent dots exchange under this objective yielded twelve ties.
- Also check the strong and overall absolute step errors around each
  pair, counting the shared step twice. This gained 0.03 S2 on digits
  and changed shooter below two-decimal precision. Digit edge MAE fell
  0.435, loss fell 1.006 and excess rose 0.571. Without filtering,
  simply requiring lower step error gave no wins. Try uniform filters
  over wider areas, counting the shared step once and separating the
  two axes.

### Box filters and stroke selection

- Test 2×2, 3×3, 4×4 and 6×6 sliding means. Compare horizontal,
  vertical or both directions, with or without phase restrictions
  and with local limits on strong, all or neither set of steps. The
  4×4 trial with no phase restriction and both local limits gained
  2.13 S2 on ramps. Skipping the local all-step check gained 2.60
  but dark error rose about 0.21. Reject that frame. On chuck29 FS
  the unrestricted 4×4 trial lost 0.26 S2 despite reducing strong
  edge MAE by 0.59. Taking only horizontal swaps supported by the
  reversed midpoint diffusion instead gained 0.04.
- For 4×4 means, try distances one through seven inside each tile
  and up to four sweeps. Two adjacent sweeps improved ramps by 2.40,
  the third added nothing. At distance three the reversed horizontal
  trial gained 0.07 on chuck29. Some distance-seven wins were
  specific to the tile boundary. Next, test moving the white dot
  toward a site at least four or twenty levels brighter, requiring
  strictly lower strong-step error, or preserving it exactly. A
  four-level minimum at distance one gained 0.09 on chuck29 FS
  without restricting to a second pattern. Keep short moves.

### Retained algorithm

Start each alternative at the finished automatic black and white
diffusion. Keep the user's existing kernel, clamp, strength and scan
settings. Test two adjacent sweeps over both axes using 4×4 means.
Also test 2×2 means with at least four levels of contrast. Separately
for each axis try distances one and three using 4×4 means, requiring
either a brighter destination (by four and twenty levels respectively)
or both dots to be proposed by the alternate midpoint diffusion.
The latter uses the reverse initial direction when serpentine is on.

For each exchange, compare the sum of squared errors of overlapping
box sums. A pixel's residual contributes to each box containing it.
Summing these box residuals at a dot gives a separable triangular
filter. Shared boxes cancel. For side s and distance d ≤ s each
endpoint belongs to s × d unshared boxes. For white minus black W,
the decrease in squared error divided by 2W is the difference in
filtered residuals at the two dots minus W × s × d. Require a
positive decrease. Skip incomplete filter neighborhoods. Disjoint
8×8 tile totals including partial tiles are invariant.

Check all incident axial steps, including those crossing tile
boundaries. Forbid lowering the brighter or raising the darker
endpoint of a source step of at least four luma levels. Require
nonincreasing summed absolute step error over both the local strong
edges and all local steps. Recheck the existing whole-frame limits
against the released frame and compare S2 against the best so far.
The search adds a source luma array and temporary index maps and
leaves palette registers, serialization and mode dispatch alone.

### Measured native detail

[12 native comparisons](dot-exchange-detail.csv) against 8bbe2e37
use 224×144 Lores, one plane and no scaling. FS includes the digit
fixture, Asterix, chuck29, space3, ramps, grungy, fantasy and shooter.
Atkinson uses the first four. Means include ties. The dark column
requires 100 or more pairs with both source lumas below 32. Edge is
absolute error in horizontal and vertical signed differences with a
source step of at least 20. Return measures swing back toward the
other side on an almost flat flank and can also include dither noise.
All changes after S2 are errors in byte luma.

| Kernel | S2 wins / cases | ΔS2 | Edge | Loss | Excess | Dark | Return | 4×4 seams | All steps |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| FS | 6 / 8 | +0.319 | −0.069 | −0.121 | +0.052 | −0.017 | −1.369 | −0.535 | −0.481 |
| Atkinson | 2 / 4 | +0.005 | −0.160 | −0.295 | +0.135 | 0 | −0.243 | −0.200 | −0.227 |
| All | 8 / 12 | +0.214 | −0.100 | −0.179 | +0.080 | −0.011 | −0.994 | −0.424 | −0.396 |

- Ten patterns changed and eight improved S2 to two decimals. No
  losses. The mean gain without ramps is only 0.015. Strong-edge
  MAE, loss and return each fell on nine crops with no increases.
  Contrast excess rose on six. Atkinson space3 tied to two decimals
  but edge error fell 94.02 → 93.73. Seam error rose 0.066 on FS
  fantasy and adjacent error rose 0.005 on Atkinson Asterix.
- Independently checked pixel values, signed steps and every 8×8
  sum on all 24 previews. On 387,395 source steps of at least four
  levels, correct directions rose 107,684 → 108,673 and reversals
  fell 47,041 → 46,079. No correct direction or flat step worsened.
  On 107,745 strong steps, correct directions rose 42,572 → 42,636.
  Of 42,940 eligible near-black steps only 7 → 20 had the right
  direction, all 13 gains on ramps. No dark reversal.
- On ramps, S2 went from −74.73 to −72.33, return 31.88 → 23.46,
  dark error 14.74 → 14.64 and all-step error 52.43 → 49.82.
  The 288 strong steps still had 100.06 error. RGB MAE rose 0.004.
  In the native preview the arrangement within the colored bands
  changes visibly. The sharp band edges remain. Grungy was identical,
  including its 1,594 vertical runs of four or more and 80 of eight
  or more dots of the same color.
- FS digit error fell 114.47 → 114.26 and vertical line error
  123.35 → 122.77. On Atkinson the checker showed 36.80% → 37.69%
  correct steps and 8.93% → 7.98% reversed. Signed checker contrast
  rose 71.09 → 75.77 against 30.24 in the source. Strong-edge excess
  across the fixture rose 0.412. Vertical line error rose 0.005.
  The bottom band remains black in both kernels. The tile constraint
  cannot recover lines where no white dots exist.
- Kept the sources and native previews for local review in the
  ignored build/encoding-quality/8bbe2e37-pairs directory using
  base and candidate suffixes. The one-plane checks in
  check_channels.py cover the Atkinson checker, digits, edge loss
  and return, plus the ramp score, dark detail and block means.
  The old executable fails the new Atkinson check.

### Other paths and CGA feasibility

- Inspected both one-plane callers. Only automatic Amiga Lores and
  Hires, including interlace, with black at index 0 and white at 1,
  reach the new pass. Existing gates still exclude transparency,
  manual palettes, locks, reserves, Copper and zero strength or
  clamp. Regular indexed depths 2–8, EHB and HAM6/8 use separate
  branches. No change to the fixed Atari Hi pair (opposite order)
  or programmable TO8 inks.
- In copper.cpp the Sliced planner's DitherWindow already checks raw
  and multiscale blurred errors, warming up four rows and looking
  ahead eight. A candidate could improve both while flattening a
  thin stroke. Accumulate signed step loss on the first affected row
  and the transition from the warm rows. In strips.cpp diffuse_strips
  keeps two patterns at identical MOVE timings. Only accept a dot
  using the index allowed at its own coordinate. To preserve tone
  with changing registers compare the actual sum of the two rendered
  colors. Matching two register numbers across a MOVE is insufficient.
  These are inspection findings.
- For a separate feasibility test, decode CGA 640 raw files by
  unpacking the two 8,192-byte banks MSB first, 80 bytes per row
  and even rows first. All four outputs matched the native CGA API.
  Compare with the *whole* Amiga one-plane search at Hires, using
  the same stored 640×200 CPC inputs, no scale, Floyd–Steinberg,
  strength 0.80 and clamp 0.08. Rescore each native image against its
  input. This compares two ways to render a black and white screen.
  CGA dispatch and exported bytes have not been changed.

| Input | S2 CGA → Hires | Strong MAE | Loss | Return | 8×8 MAE |
| --- | ---: | ---: | ---: | ---: | ---: |
| Digits | −67.74 → −65.06 | 106.36 → 106.28 | 26.96 → 29.43 | 31.39 → 35.87 | 38.57 → 28.78 |
| Asterix | −64.12 → −63.94 | 88.57 → 88.55 | 29.44 → 29.62 | 12.17 → 12.22 | 37.09 → 33.17 |
| chuck29 | −96.93 → −79.96 | 96.08 → 88.16 | 29.76 → 29.03 | 24.38 → 20.75 | 35.67 → 36.41 |
| space3 | −81.09 → −73.41 | 80.92 → 75.25 | 30.54 → 32.69 | 15.89 → 13.27 | 29.74 → 30.57 |

Every row has a trade-off. Reject simply transplanting the full
winner. Test the individual candidates with detail checks against
the initial CGA screen. Preserve the explicit CLI background option.
For CGA 320, the current automatic selector scores four palettes by
nearest OKLab distance before diffusion. Try comparing the four actual
diffused results, keeping the original control byte on ties.

### Full frames, cost and hardware replay

[24 comparisons](dot-exchange.csv) use default geometry on four
independent test-suite images. Reuse the four released FS Lores
scores from stroke-direction.csv. For the other 20 settings use the
saved release binary. The CLI reports decoded native S2 against its
prepared source. Six wins and 18 ties at two decimals, mean +0.00875.
Hires FS tied throughout. Lores 0422 gained 0.05 FS, 0.08 Atkinson,
0.01 Sierra Lite and 0.05 Stucki. On 0543, Sierra Lite and Jarvis
each gained 0.01. These are small gains. The detailed edge results
above apply to the native crops only.

Alternate release and candidate CLI runs over all twelve crop pairs,
measuring child CPU time including startup and ILBM writing under
load. Mean cost rose 0.605 → 0.684 seconds (+13.1%). FS rose
0.615 → 0.686 and Atkinson 0.586 → 0.681. Independently decoded
the bitplanes and CMAP of all 24 ILBMs with check_amiga_export_replay.
Every pixel matched the corresponding native preview. All twelve
candidate previews also matched the API.

On a 96×59 digit crop, independent replay of one-plane Hires and
interlaced Lores and Hires matched the API at Atkinson strength
0.67 and clamp 0.055 on AGA. Checked byte-identical OCS ILBMs
against the release at one plane with none, Bayer 4×4, opt-checker,
Gilbert, zero clamp, zero strength, slot 1 reserved, index 0 locked,
a supplied palette and Sliced with one change. Lores two through
five planes, HAM6, HAM8 and EHB also matched on this input.

### Verification and release scope

- All 14 analytical tests passed. The new indexed-channel-detail
  regression and 22 other focused CTests passed. They cover one-plane
  score floors including Best, plain and Sliced ILBM replay including
  HAM6/8, and Strips replay on Lores depths 1–4, EHB, DPF and HAM6.
- Reused all Makena results. No one-plane entry is in the shootout.
  Checked the cached source SHA-1 and 320×213 Lanczos pixels, all 35
  rows in descending S2 order, 13 exact CSV matches, 22 unchanged
  external results and both comparisons in the root README.
- The release manifest passed before source edits. Recomputed the
  asset digests of the two local snapshots including both WASM
  variants and matched the manifests in 8bbe2e37 and d6d75f7b.
  The sandbox refused loopback connections and approval to read the
  live manifests was unavailable. The previous SIMD asset was
  3,664,373 bytes against 3.60 MiB. The wrapper rebuilds and verifies
  both variants and the production site after handoff, then pushes
  and refreshes the previews. Check the updated comparison URLs on
  ports 4173 and 4174 then.
- Ninja reported incomplete dependency data. Linked the CLI and API
  from the Release compile and link commands for verification, then
  completed the 156-step CMake rebuild. Both rebuilt indexed_refine
  objects and all 12 file-backed Mach-O sections of each executable
  matched their tested counterparts byte for byte. The final crop and
  full-frame CSVs also matched the retained development trial.
- All 135 survey.py comparisons passed using the 224×144 Asterix
  source. This is native CLI/API preview smoke coverage across the
  inventory including HAM6/8, Sliced, Strips, AGA and the non-Amiga
  families. Quality measurements and independent export checks are
  listed separately above.

### Next experiments

- Prioritize the missing side of dark strokes in regular four- and
  eight-color palettes. Try a new dark ink from the median of flat
  source steps as proposed above. Rank the donor by the error of a
  two-ink substitute over overlapping 4×4 boxes. Require improved
  signed contrast without the checker overshoot seen here. At one
  plane try exchanging pairs of dots *between* adjacent tiles with
  opposite brightness errors, keeping their combined count. Compare
  Hires and the two unchanged Lores full frames, 0069 and 0331.
- For 32-color ramps and AGA 64–256 test targeted changes on one
  side of a step, limiting excess in addition to loss. In Sliced
  Lores Asterix and Strips EHB space3 compare step errors across
  register changes as described above, then replay. For the next
  non-Amiga pass compare CGA 320 diffused palette choices and
  guarded 640 patterns using the four saved screens first. Check
  background overrides, packed bank offsets and API control bytes.

## 2026-12-14 · CGA 320 hardware palettes and diffusion

Start from d2c074be (v1.122.1). The prior heartbeat yielded to
the release. Resume its planned non-Amiga experiment on automatic
four-color indexed output. The previous web build log ends in a
successful manifest check.

### Inspection and initial screen

The CLI and API separately pick the lowest sum of squared nearest
OKLab distances across the four hardware palettes before diffusion.
In addition the API sorts the fixed slots by brightness and remaps
indices after diffusion. This preserves the preview but the viewer
cannot reorder the hardware slots. On a native Asterix center crop
18,110 of 64,000 API indices differed from the CLI bank data.

Try all four explicit palettes against automatic selection on 28
native 320×200 screens. Use twelve Floyd–Steinberg cases and repeat
the first four with Atkinson, Sierra Lite, Stucki and Jarvis. Decode
the banked data at the selected palette and compare against the same
opaque PNG. Taking the highest S2 gained 3.600 on average. All 19
wins increased strong-edge error and return. Across all 28, edge MAE
rose 18.871, contrast excess 17.638 and return 11.841 byte levels.
On FS digits, S2 rose −64.24 → −62.24 but excess rose by 31.04.
Reject unguarded palette selection. Try different amounts of
brightness and color feedback within the requested kernel and check
the rendered strokes before choosing a palette.

### Replay and trial selection

The original previews also snapped these measured CGA colors to
the OCS RGB444 grid. For example Asterix palette 0-high displayed
green (85,221,68) in place of (76,221,76). Its old preview reported
−39.99 S2. The same indices on the correct palette scored −40.48.
The screen above uses rescored bank output throughout. Checked all
28 automatic bank files against their matching explicit variant and
rescored the 112 unique input/kernel/variant combinations using
the released --score-vs. Replaying the old WASM raw exports with
the viewer's control register disagreed with 43,572 of 64,000
preview pixels on ramps in both SIMD and scalar builds.

- Keep the existing nearest-OKLab choice as the baseline and keep
  its hardware slot order through API output. Use the fitted CGA
  palette directly in both previews. The bank and viewer formats
  stay unchanged. Slot 0 always uses the requested background.
- In a development harness, compare ordinary diffusion and twelve
  alternatives on each of the four legal palettes. Carry a quarter
  or all of the chroma residual and 1 or 1.3 times the luma. Use
  triple lightness weight in OKLab or approximate opsin brightness
  with 1.4 chroma feedback and 0.5 or 1 lightness feedback. Retain
  the specified kernel, strength, receiving clamp and scan setting.
- Require lower S2 error (a score increase over 0.001), no increase
  in strong-edge, all-step, dark-pair, 8×8 tone, return or absolute
  RGB error, and at most 0.1 extra byte each of loss and excess.
  Compare against the initial frame throughout. Whole frames alone
  won only on ramps at two decimals. Switching from 1-low to 0-high
  reduced edge MAE from 96.43 to 27.64.
- With the current winning palette only, also compare individual
  dots, 2×2 and 4×4 patches from each alternative, then check the
  resulting 8×8 tiles. Reuse the small indexed search that protects
  stroke direction on source steps of at least four levels. Never
  combine indices from different palettes. This extended the gains
  to Asterix, space3, fantasy and other images.

### Measured native quality and cost

[28 paired results](cga-detail.csv) compare decoded CLI banks against
the identical unscaled 320×200 opaque input. For each natural image
use the centered crop with offsets rounded down, saved once as PNG.
For digits repeat detail_fixture.fixture() twice along both axes
and take the upper left 320×200. FS uses digits, asterix, chuck29,
space3, ramps, grungy, fantasy, shooter, macaw, photo, fantasy1 and
lovers. Other kernels use the first four. Use default tuning in each
case. All scores below use the released --score-vs on native RGB
replays. Trial CLI scores agreed within 0.01. The harness difference
on Stucki chuck29 did not reproduce with the final CLI, which gave
identical banks and −65.74 S2.

Mean changes include ties. Edge MAE, contrast loss and excess use
axial source steps of at least 20 luma levels. Return measures
swing back on a nearly flat flank, including dither noise. Dark
means both endpoints below 32, omitting grungy with no such pairs.
All errors are in byte levels.

| Kernel | Wins / cases | ΔS2 | Edge | Loss | Excess | Return | All steps | 8×8 tone |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| FS | 9 / 12 | +0.477 | −6.108 | −3.688 | −2.420 | −0.191 | −0.730 | −0.796 |
| Atkinson | 3 / 4 | +0.100 | −0.371 | −0.429 | +0.058 | −0.171 | −0.328 | −0.231 |
| Sierra Lite | 2 / 4 | +0.078 | −0.406 | −0.470 | +0.064 | −0.265 | −0.383 | −0.232 |
| Stucki | 1 / 4 | +0.043 | −0.128 | −0.150 | +0.022 | −0.024 | −0.113 | −0.075 |
| Jarvis | 2 / 4 | +0.058 | −0.225 | −0.231 | +0.006 | −0.230 | −0.261 | −0.158 |
| All | 17 / 28 | +0.244 | −2.779 | −1.764 | −1.016 | −0.181 | −0.468 | −0.441 |
| Without ramps | 16 / 27 | +0.251 | −0.334 | −0.377 | +0.043 | −0.187 | −0.437 | −0.219 |

- 19 changed screens and no S2 losses at CLI precision. All 19
  reduced strong-edge MAE, loss, dark, RGB, block and all-step
  errors. Return fell on 18 and tied on ten. Mean dark error fell
  0.266 across 27 screens. Contrast excess rose on 16 by up to
  0.100. FS fantasy gained 3.28 S2 with 668 changed dots. Without
  fantasy the mean gain is 0.131. Grungy and shooter still tie.
- On the first 224×144 of FS digits, vertical hairline error fell
  39.33 → 39.06, dark digit error 21.70 → 21.54 and checker error
  44.20 → 44.13. Correct checker steps rose 37.90% → 38.05%.
  Signed checker contrast rose 24.61 → 24.95 against 30.24 in the
  source. Dark verticals still overshoot (30.98 → 31.13 on strokes
  of at most eight levels). The dark checker is still 87.62% flat.
- At four levels or more, correct step directions rose 658,009 →
  666,899 out of 1,778,903. Reversals fell 198,853 → 190,492.
  For 244,938 dark steps, correct rose 43,749 → 44,929, with
  reversals down 6,564 → 6,028. Of 529,819 strong steps, correct
  rose 287,678 → 289,458 and no correct or flat step worsened.
- Only ramps switched palettes. The green and red bands are more
  recognizable in the native image. The blue band is largely black
  and the gray ramp now has a yellow cast. RGB MAE on the final
  80 columns rose 49.72 → 58.23 despite falling 7.20 overall.
  Ramps accounts for all 1,217 lost correct directions, including
  207 dark ones, and 124 new reversals from flat. Among its 6,600
  eligible steps the correct count fell 2,387 → 2,287, reversals
  fell 605 → 248 and all 400 strong steps stayed correct. Keep the
  large edge and tone gains, but track weak steps separately when
  comparing entire palettes.
- Mean child CPU time for a native CLI encode and raw write rose
  0.088 → 1.172 seconds (13.4×), median 0.087 → 1.168. These runs
  were under build load. The alternative palettes and local checks
  are expensive. The search is confined to CGA 320 auto diffusion.
  Kept native targets and previews under the ignored
  build/encoding-quality/d2c074be-cga directory with base and
  candidate suffixes.

### Held-out screens and compatibility

Four additional test-suite-lores inputs use Pillow ImageOps.fit to
center-crop and resize with Lanczos to 320×200 before saving the
shared PNG. FS with default tuning, no further scaling. Each pair
kept the same palette. Mean gain +0.195 S2. All four reduced loss,
dark error, return, block and RGB error. Excess rose on three.

| Input | S2 before → after | ΔEdge | ΔLoss | ΔExcess | ΔDark | ΔReturn |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 0069 | −63.58 → −63.53 | −0.723 | −0.817 | +0.094 | −0.124 | −0.225 |
| 0331 | −64.29 → −64.26 | −0.639 | −0.729 | +0.090 | −0.443 | −0.478 |
| 0422 | −68.76 → −68.31 | −1.320 | −1.419 | +0.100 | −0.823 | −0.495 |
| 0543 | −59.41 → −59.16 | −0.918 | −0.866 | −0.052 | −0.833 | −0.750 |

- Export replay on the original 28 screens compared the API viewer's
  0x3D9 register write and 16,384 bytes with the CLI-selected palette
  and raw banks. Every byte matched. Independently decoded the two
  8,192-byte banks, even rows first, 80 bytes per line, high pair
  first. All 1,792,000 pixels matched the native API previews.
- CLI banks on ramps stayed byte-identical to the release for none,
  Bayer 4×4, opt-checker, Gilbert, Floyd–Steinberg OKLab, zero
  strength, zero clamp, match-range and explicit 1-high with
  background 6. Custom FS and Sierra Lite on space3 at 0.67
  strength and 0.055 clamp matched API previews at background 0.
  Replayed the CLI viewer with background 9 for both and matched
  the CLI previews. Match-range, tile, transparency, user palettes,
  reserves, locks and pins bypass the new diffusion search.
- Reused all Makena scores. The shootout has no CGA rows. Checked
  the 35 rows in descending S2 order, 13 exact CSV matches, 22
  unchanged external results and both comparisons in the root README.

### Verification and handoff

- All 14 analytical tests passed. The new cga-320-replay CTest
  checks all four explicit hardware variants at background 1, uses
  unequal even and odd rows, and checks the CLI and API viewer
  payloads against raw output on digits, ramps and fantasy. It also
  limits detail loss and return. The local FS search is needed to
  clear the fantasy score floor. Rechecked the CSV from all 56 bank
  files and compared the prepared sources with the original crops.
- Recomputed both local preview asset digests, including both WASM
  variants. They matched the committed manifests at d2c074be and
  8f032067. The sandbox blocked loopback and the approval request
  failed, so live HTTP checks on ports 4173 and 4174 remain pending.
  The new check-wasm.mjs comparison passed on native ramp output
  supplied to the same decoder. The wrapper runs it on the rebuilt
  SIMD and scalar modules after handoff. No production assets were
  edited in this pass.
- All 25 selected CTests passed on the final Release sources. The
  export checks cover CGA 320, EGA 320, Lores and Hires, AGA at
  64, 128 and 256 colors, plain and Sliced HAM6/8, and Strips in
  Lores depths 1–4, EHB and HAM6. These are replay checks. No new
  quality claim for Amiga modes or for the other CGA families.
- All 135 survey.py cases passed on the 224×144 Asterix input.
  Used the inventory and check_api_equiv.main in one Python
  process. This checks byte-identical CLI/API previews across
  the web mode inventory, including Sliced and Strips, AGA,
  HAM6/8 and non-Amiga paths.
- Ninja reported incomplete dependency data. The first build
  overlapped source edits and linked a stale object without the
  new CGA functions. Built both executables from the final Release
  compile and link commands for the measurements, inventory and
  CTests, then completed the CMake rebuild. Compared all twelve
  file-backed Mach-O sections of each pair. Only the last digit of
  the embedded build number changed (1373 → 1374). The machine
  code and all other data were identical.

### Next experiments

- Return to regular Amiga four and eight inks. Compare adding a
  dark ink from the missing side of a flattened stroke against
  the best local mixture from existing inks. For each donor
  measure 4×4 tone drift and lost weak directions separately.
  Check the near-black verticals and checker, with Hires 16 and
  AGA 64–256 as controls. Test the spare slot on macaw and
  32-color ramp boundaries without repeating unaffected Makena
  rows.
- For CGA palette changes, rank by the number of correct minus
  reversed steps per tone band. Include the chroma error of
  nearly neutral 8×8 blocks. Compare the gray ramp and the
  grungy tie. For CGA 640, test the guarded midpoint candidates
  individually on the four saved screens. Compare the fixed
  background before switching to the one-plane Amiga dot search.
- In Sliced Lores Asterix and Strips EHB space3 measure changes
  immediately across register writes separately from interior
  steps. Test swaps using the two displayed colors at each
  position, then replay. Include HAM6 and HAM8 boundary controls
  where supported. Check both live comparison URLs after release.

## 2026-12-14 · Four and eight colors on weak strokes

Start at d48132c5. The preceding wrapper verified origin/main and
the web manifest. The previous small-palette pass left a shared
problem on the unscaled digits. Both depths have black and RGB
(17,17,17) but the next brighter ink is already above 50 in byte
luma. Inspect flattened steps with both source endpoints below 32.
Compare spending another register with moving existing dots while
keeping the same local counts of each ink. Use the released
stroke-direction-detail.csv rows and matching native PNGs as the
reference for these unchanged paths.

### Development screens

- Find axial pairs mapped to the same index despite a luma step
  of at least four levels in the dark band. Snap the mean RGB of
  the lower and upper endpoints separately to RGB444. Also try
  neutral #222. Skip colors already present. Rediffuse with the
  OKLab and opsin pickers for every unlocked donor. In 24 cases
  there were 388 trials across 20 crops with a new candidate.
  None matched the old S2. The strongest eight-color FS digits
  trial reduced dark error from 6.020 to 5.974 but raised strong
  edge error 17.04 → 20.42 and dropped S2 44.69 → 42.34. Reject.
- Extend the monochrome pair exchange to unequal luma gaps. Keep
  the count of each ink in each 8×8 tile and check the direction
  of every affected step of at least four levels. Test horizontal,
  vertical and both axes with 2×2 and 4×4 overlapping means and
  distances of one or three. Add Hires FS and Lores Jarvis at
  16 colors. On 36 crops this improved 21 rounded scores by a mean
  of +0.011 across all 36. Strong-edge MAE fell 0.015, return
  0.012 and dark error 0.086 (at least 100 pairs). Correct steps
  rose by 1,233 and reversals fell by 690. RGB MAE rose on six,
  by at most 0.011. Dark verticals on four-color digits remained
  99.87% without a correct direction.
- Carry successful pairs into the next pass, include distance
  two and compare absolute RGB error against the original. This
  won 18 cases, averaging +0.016. No RGB increases. Try single
  dots from other diffusion phases too. Checking their surrounding
  boxes, axial steps and whole-frame metrics alone tied all 36
  rounded scores. Only Jarvis Asterix changed. Also require each
  dot to preserve or improve its own RGB error and the tone of its
  8×8 tile. This single-dot search won 17 cases, averaging +0.037.
  It can remove a bright speck even when a matching exchange would
  put the same speck on a neighboring stroke.

- Combining single dots and pairs without a shadow contrast guard
  won 28 of 36 with mean +0.056 S2. Despite lower dark MAE,
  Hires FS dark digit contrast went from 7.006 to 7.136 for a
  source value of 6.636. This failed the existing 0.4 tolerance.
  Stucki dark horizontals at eight colors improved from 46.54% to
  48.77% correct, but overshot 7.997 → 8.291. On four-color
  shooter the mean signed excess over all dark steps of at least
  four levels rose 16.49 → 18.62. Reject this variant.

### Retained search and scope

In plain Amiga indexed output at 4, 8 or 16 colors, use the
finished palette after nested selection. First compare individual
dots from eight alternate scans with the requested kernel. Vary
the initial direction in serpentine mode, OKLab or opsin lightness
and the luma gain (1 or 1.3). Check the same source against the
current frame after each accepted change. Then try pairs as above.
A pair stays in its original 8×8 tile. Both kinds of move must lower
the sum of squared luma residuals of overlapping 2×2 or 4×4 boxes.
Use a separable tent to sum all the affected residuals. Shared
boxes cancel in a swap. Only use complete neighborhoods.

Check every incident axial step against the current neighbors,
including both proposed endpoints on a shared step. Require
nonincreasing total absolute step error locally, both overall and
on strong steps. Protect correct directions and forbid new reversals
at source contrasts of at least four. On these steps with both
endpoints below 32 and more than two inks, also forbid increasing
contrast beyond the larger of the source and the existing contrast
in the source direction. Keep the entire frame only
for an S2 increase over 0.001 with no rise from the starting frame
in RGB, strong-edge, all-step, dark, 8×8 tone or one-pixel return
error. Keep the existing 0.1 byte allowance on mean contrast loss.
Share this code with the black and white search, retaining its
independent starting patterns and earlier acceptance rules.

Inspected finish_plain in both callers and the existing eligibility
checks. The search preserves palette values, the requested kernel,
strength multiplier, receiving clamp and serpentine setting. Only
Floyd–Steinberg, Atkinson, Sierra Lite, Stucki and Jarvis with positive
strength and clamp qualify. The post-dither pin remap still follows
selection. User palettes, reserves, transparency, patterns, other
platforms, EHB, HAM, Sliced and Strips retain their previous paths.
At 32 colors and above the new search does not run.

### Measured detail

[36 crop pairs](ink-placement-detail.csv) use the same opaque
224×144 source and no scaling. FS uses the generated digits and
the centered Asterix, chuck29, space3, ramps, grungy, fantasy and
shooter crops. Other kernels use the first four. Rescore native
trial PNGs with the starting Release CLI. Edge MAE, loss and
excess measure axial source steps of at least 20 luma levels.
Return is swing back on a nearly flat flank and includes dither
noise. Dark averages require at least 100 pairs with both source
endpoints below 32. Means include ties. After S2, changes are
errors in byte luma.

| Mode and kernel | Wins / cases | ΔS2 | Edge | Loss | Excess | Dark | Return | All steps |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lores 4 FS | 8 / 8 | +0.036 | −0.014 | −0.020 | +0.006 | −0.308 | −0.028 | −0.123 |
| Lores 4 Sierra Lite | 4 / 4 | +0.045 | −0.033 | −0.044 | +0.011 | −0.180 | −0.084 | −0.143 |
| Lores 8 FS | 7 / 8 | +0.140 | −0.037 | −0.027 | −0.010 | −0.016 | −0.026 | −0.055 |
| Lores 8 Stucki | 3 / 4 | +0.025 | −0.083 | −0.072 | −0.011 | −0.063 | −0.055 | −0.063 |
| Hires 16 FS | 3 / 8 | +0.022 | −0.013 | −0.006 | −0.006 | −0.005 | −0.004 | −0.014 |
| Lores 16 Jarvis | 3 / 4 | +0.018 | −0.146 | −0.096 | −0.050 | −0.084 | −0.042 | −0.072 |
| All | 28 / 36 | +0.054 | −0.043 | −0.036 | −0.008 | −0.110 | −0.033 | −0.074 |

- 29 changed images, 28 wins to two decimals and no S2 losses.
  Without the three ramps the mean gain is +0.031. Eight-color
  ramps went from −0.09 to 0.68. The 288 strong steps still had
  18.74 mean loss with no return. Jarvis Asterix gained 0.03 S2
  and reduced strong-edge MAE 12.88 → 12.58. Eight-color space3
  stayed identical on both kernels.
- Of 1,162,185 steps of at least four levels, correct directions
  rose 601,390 → 603,439 and reversals fell 15,762 → 14,722.
  No correct direction became flat or reversed and no flat step
  reversed. Of 128,820 such dark steps, correct rose 60,446 →
  60,500 and reversals fell 839 → 800. Of 323,235 strong steps,
  correct rose 249,889 → 250,172 and reversals fell 1,174 → 1,091.
  The guard gives up 351 of the additional correct dark directions
  from the first combined trial.
- On four-color FS digits, checker error fell 39.14 → 38.73,
  dark checker error 7.36 → 7.31 and horizontal error 33.40 →
  33.09. On eight-color Stucki, horizontal error fell 13.12 →
  12.26 and dark horizontal steps kept 7.91 mean contrast. On
  Hires digits strong-edge error fell 7.94 → 7.85 with the
  original 7.006 dark digit contrast and 61.10 rounded score.
  Dark digit error rose 5.047 → 5.050. On Jarvis digits the
  previous tie improved 59.56 → 59.57 and checker error fell
  6.48 → 6.26.
- Checked every 8×8 tile against the source. None increased its
  absolute mean luma error. Across disjoint 4×4 boxes mean error
  fell 0.0007 but rose on 13 crops by up to 0.024. For disjoint
  2×2 boxes it rose 0.0205 on average, with increases on 21 crops.
  Excess rose on six by up to 0.0354 and error across 4×4 boundaries
  rose on six by up to 0.0521. Adjacent MAE rose 0.0067 on Hires
  chuck29. These are small local trade-offs.
- Kept sources and native previews for local review under the
  ignored build/encoding-quality/d48132c5-inks directory with
  base and guard suffixes. The added indexed-channel-detail checks
  cover four-color checker error, Stucki horizontal contrast and
  return, and eight-color ramp boundaries and tone.

### What is still missing

- Checked signed overshoot on each of the 128,820 dark steps.
  None increased. Mean positive excess fell 4.5471 → 4.5457.
  The signed mean can still rise when an inverted step goes flat.
  On the 302 dark four-color shooter steps the mean signed error
  went 16.49 → 17.02, below the first trial's 18.62.
- Native inspection still shows the near-black verticals fading
  into one tone. In the four-color FS fixture 2,239 of 2,240
  pixels in this region use gray 17. Only 0.13% of the steps of
  at least four levels have the right direction (3.97% at eight
  colors). Of 1,533 flat steps, 1,506 have both endpoints inside
  uniform 8×8 tiles. Only five admit any pair of existing inks
  with less absolute contrast error than flat. At eight colors
  this is five of 1,474. At Hires 16 it is all 854. None of the
  flat steps at four or eight colors can be corrected by changing
  one endpoint without increasing its absolute luma error.
- At width 320 with Atkinson and default swaps, reuse the full
  HAM6 Strips measurements from 360bb4af to abe87528. Fantasy.jpg
  rose 79.25 → 79.67 and photo.jpg 66.99 → 67.22 S2. No new
  quality claim on HAM, Sliced, Strips or other platforms.

### Compatibility and release checks

- All 14 analytical unit tests passed. Recomputed the detail columns,
  step directions and per-tile checks on the saved PNGs. Verified
  each source against the fixture or opaque example center crop.
  Confirmed all twelve existing one-plane previews were identical
  after undoing the CLI display scaling. An initial comparison
  incorrectly compared a 448×288 preview against its native 224×144
  reference.
- Replayed AGA Hires 16, interlaced Lores 8 and interlaced Hires 16
  on a partial 96×59 crop against native API output. Used Atkinson
  with strength 0.67 and clamp 0.055, locked register 5 at #cc1144
  and pinned slot 5 at (4,17). All agreed. For unaffected paths
  compared IFF bytes before the dark guard. Matched Lores 16 with
  none, Bayer 4×4, opt-checker, Gilbert, zero clamp, zero strength,
  reserves, supplied palette and Sliced, plus Lores depths 1, 5,
  AGA 6–8, HAM6, HAM8 and EHB.
- Reused the complete Makena shootout. The plain Amiga rows are
  32 or 256 colors, EHB or HAM6. Checked all 35 rows in descending
  score order, all 13 CSV matches, the 22 unchanged external rows
  and both comparisons in the root README.
- The preceding release's local comparison trees matched both
  committed manifests at d48132c5 and d2c074be. Recomputed the
  digests including both WASM files. Loopback HTTP connections
  on ports 4173 and 4174 failed in the sandbox and the request
  for external access failed. Live URL checks remain pending.
  Compiled the changed translation unit with both Emscripten
  Release commands in the ignored test directory. The wrapper
  handles the actual bundled WASM tests, site rebuild, manifest,
  commits, push and local preview update after this handoff.
- [16 held-out full frames](ink-placement.csv) used the default
  geometry and Floyd–Steinberg flags from stroke-direction.csv.
  Reused those scores and compared the native CLI's new S2 values.
  Mean gain +0.005. At two decimals Lores four won two of four
  (+0.010 mean), Lores eight won one of eight (+0.005), and all
  four Hires 16 cases tied. The five changed previews included two
  rounded ties, 0508 and 0251. The Hires previews were identical.
  No losses. These are full-frame scores only.
- The first 28 focused CTests exposed the Hires failure above.
  After the guard all five affected checks passed, including the
  original Hires tolerance and new regression cases. The other
  23 passed on untouched paths. Export replay included OCS Sliced,
  regular Lores and Hires, AGA 64–256, plain and Sliced HAM6/8 and
  Strips at Lores depths 1–4, EHB and HAM6. Tests used CMake's
  generated commands with the corresponding Release executables
  in the ignored comparison directory.
- Exported all 36 guarded cases to ILBM from the final native
  implementation. Independently replayed bitplanes and CMAP
  with check_amiga_export_replay.py. Every pixel matched the
  native crop used for scoring. Also checked baseline exports
  and final API pixels on digits and Asterix in all six groups.
  Mean child CPU time across these 12 CLI encodes with IFF output
  rose 1.257 → 1.485 seconds (+18%), median 1.154 → 1.395.
  Runs overlapped other builds. The new search adds eight diffusion
  scans, up to 34 pattern comparisons and one signed residual per
  8×8 tile during single-dot selection.
- Additional quality screen for Atkinson at eight colors, with the
  same native digits, Asterix, chuck29 and space3. Used --no-scale
  with Lores and explicit OCS or AGA in each CLI. All eight final
  API images matched at 224×144. On OCS the gains were +0.09, 0,
  0 and +0.01 S2. Digits strong-edge error fell 16.68 → 16.42 and
  return 4.51 → 4.48. On AGA the gains were 0, +0.03, +0.03 and
  0. Asterix edge error fell 19.77 → 19.70 and return 2.92 → 2.83.
  Neither chipset changed its dark verticals. AGA reproduces 65.86%
  of directions at 10.11 signed contrast against a 5.56 target.
  OCS reproduces 2.87% at only 1.01. Check both when fitting inks.
- Native smoke coverage used survey.cases() and check_api_equiv
  in one Python process with the saved Asterix crop. All 135 CLI
  and API preview comparisons passed, including non-Amiga modes,
  AGA, HAM6/8, Sliced and Strips. The survey started before the
  shadow guard. Rechecked plain Lores and Hires with and without
  interlace on the final binaries. Mode dispatch did not change.
- Ninja reported incomplete dependency data and performed full
  Release rebuilds. The guard changed during the first build.
  The final rebuild matched both tested indexed_refine objects
  byte for byte. All 12 file-backed Mach-O sections of each CLI
  and API executable matched the corresponding tested binary.

### Next experiments

- For a new palette fit, try a joint change to the two darkest
  nonfixed registers. At four and eight colors try OCS candidates
  offset by one red or blue nibble around the current gray. Measure
  the resulting color cast on neutral 4×4 boxes. On AGA fit the
  interval between two entries to the median signed stroke size.
  Compare Atkinson verticals on both chipsets. Check 32-color
  ramps and the spare AGA slot on macaw at 64–256 colors before
  widening the search. Try disjoint 2×2 tone limits and measure
  again on the 13 full-frame ties.
- Inspection only for MSX2. Screens 5, 6 and 7 finish their
  programmable RGB333 palettes with RegularSearch::guarded.
  Start with Screen 6 four-color output. Compare two-dot swaps
  using the actual eight-level channel grid and test the smaller
  of the 2×2 and 4×4 errors against each box separately. Reconstruct
  VRAM with the two palette bytes per register and high pair first.
  Screen 8 uses fixed GGGRRRBB and needs a separate picker.
- For Sliced Lores Asterix use the two packed, capped previews
  already produced in refine_sliced_pixels. In Strips EHB space3
  use the two rendered phases in diffuse_strips and the same
  coordinate in each. A single-dot move can copy an already
  legal index at a MOVE boundary. A pair swap would need to check
  both boundary masks, the EHB partner and the two active register
  values. Compare the first pixel after a write and the previous
  pixel separately from the interior. Replay both paths. Include
  plain and Sliced HAM6/8 controls, with HAM6 Strips replay to
  the next SET. Verify both live comparison URLs after publication.

## 2026-12-14 · MSX2 programmable palettes

Start at 9010b0ff. The preceding wrapper finished with a verified
push and web manifest. Inspected msx::encode. Screens 5 and 7
use 16 RGB333 entries and Screen 6 has four. They run a guarded
palette and diffusion search but skip the final indexed dot moves.
Compare the moves against the finished fit and check local tone
separately at two scales. Use native 212-line inputs, decode the
BLOAD files and check the palette and packed indices. Screen 2
has attribute cells and Screen 8 a fixed palette. Keep both as
controls.

### Development trials

Use the full-height native center crops of Asterix, chuck29 and
fantasy, and tile digits from detail_fixture.py, ramps and space3
from the upper left, cropping the last repetitions. Run all six
on each screen with Floyd–Steinberg. Score decoded RGB bytes with
the starting Release CLI and --score-vs. Reuse the same sources,
settings and baseline exports for all three trials.

- Try single dots from other phases, then pairs in the same
  8×8 tile. The 18-image mean rose 0.479 S2, with 17 wins and a
  tie. Strong-edge MAE fell 0.562 and one-pixel return fell 0.147.
  Absolute error of the mean luma of aligned 2×2 boxes rose on
  11 cases, by 0.074 on average across all 18. Screen 6 ramps
  rose by 0.342 despite better 4×4 and 8×8 means.
- First select patches of side 1, 2 or 4 and recheck their
  combined effect at side 8. Then try the dot moves. Mean gain
  +1.369 S2, 18 wins. The 2×2 error fell 0.058 overall but rose
  on five. Of 223,023 axial steps with both endpoints below 32
  and contrast at least four, 10,162 increased their positive
  overshoot. On Screen 5 dark verticals the mean signed contrast
  went from 10.34 to 16.84 against a 5.56 target. Reject.
- Check dark overshoot in both patch passes, using the same
  signed limit as for individual dots. For each proposed dot
  change also require nonincreasing summed absolute error in the
  affected aligned 2×2 means. A pair in one box cancels. This
  retained +1.329 S2 and all 18 wins. Mean 2×2 error fell 0.169
  and improved on every case. No dark step increased its positive
  overshoot. Screen 5 dark vertical contrast finished at 10.70.
  Compared with the preceding trial this gives up some recovery
  of missing dark strokes. Correct directions rose by 756 instead
  of 9,336. Reversals fell by 2,384 instead of 4,991.

### Implementation

Use a separate MSX2 search option so the guarded EGA, Atari,
VGA and GBA paths keep their existing decisions. Start after
the channel fit and freeze the RGB333 registers. Reuse the
indexed nested selection and dot search with the two checks
above. Compare against the original guarded fit as well as
the beginning of each local search. A new candidate must gain
more than 0.001 S2. Keep the existing limits on edge, shadow,
block, all-step and return errors and the 0.1 byte allowance
on loss. The dot pass also limits RGB error. The earlier patch
pass includes color in its objective without that hard limit.

The alternate patterns retain the requested kernel, serpentine
setting, strength multiplier and receiving clamp. This applies
to positive strength and clamp with Floyd–Steinberg, Atkinson,
Sierra Lite, Stucki or Jarvis. Inspection of api::encode_state
and the CLI bridge found a single shared MSX encoder. Its palette
restrictions, packing and screen dimensions are unchanged.

### Measured quality and hardware replay

[36 native comparisons](msx2-detail.csv) use 256×212 on Screen 5
and 512×212 on Screens 6 and 7 with --no-scale. Add shooter and
macaw center crops to the six development inputs. For each mode
also test digits with Atkinson, Asterix with Sierra Lite, chuck29
with Stucki and space3 with Jarvis. The 18 extra cases gained
0.813 S2 on average. The 18 final development exports matched
the retained trial byte for byte.

Replayed all 72 CLI BLOAD exports. Checked the header, palette
bits and high bit pair or nibble first. The two-byte registers
matched the starting files for all 36 pairs. Verified the native
PNGs and recalculated the detail columns with the saved source.
The CLI scores the hardware levels as fractions of seven. The
decoded scores below use nearest RGB bytes on both sides via
--score-vs. Both score columns are in the CSV. Means include
ties. Errors use byte luma. Strong steps have magnitude at least
20, dark steps have both ends below 32 and all 36 crops contain
at least 1,056 such pairs. Return measures the swing back on a
nearly flat flank, which also includes dither noise.

| Screen | Wins / cases | ΔS2 | Edge MAE | Loss | Excess | Dark | Return | 2×2 tone | 4×4 tone |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 5 | 12 / 12 | +1.078 | −0.491 | −0.349 | −0.142 | −0.444 | −0.388 | −0.149 | −0.102 |
| 6 | 11 / 12 | +0.543 | −0.125 | −0.320 | +0.195 | −0.472 | −0.287 | −0.141 | −0.136 |
| 7 | 12 / 12 | +1.593 | −1.049 | −0.927 | −0.123 | −1.045 | −0.312 | −0.212 | −0.188 |
| All | 35 / 36 | +1.071 | −0.555 | −0.532 | −0.023 | −0.654 | −0.329 | −0.167 | −0.142 |

- No loss at either score precision. Screen 6 macaw was byte
  identical. Excluding all three ramps the mean gain was +0.899.
  Screen 7 ramps gained 5.35 and strong step loss fell from 36.17
  to 28.88. On Screen 6 ramps strong steps stayed at 20.22 MAE.
  Complete 8×8 tone error fell by 0.227 overall and all-step
  error by 0.764. None of the three disjoint box means worsened
  at frame level. Individual boxes can still worsen.
- Of 3,228,523 steps of at least four levels, correct directions
  rose from 1,640,418 to 1,712,000 and reversals fell from 133,917
  to 98,698. No correct direction was lost. Of 431,266 dark steps
  at this threshold, correct rose from 200,118 to 201,726 and
  reversals fell from 21,205 to 17,543 with no increased positive
  overshoot. Correct strong steps rose from 737,899 to 749,551.
- Excess rose on 12 images, most on Screen 6 Atkinson digits
  (13.74 → 14.21), where loss fell from 16.55 to 15.78. RGB
  MAE rose on 13 by up to 0.221 on Screen 7 Sierra Lite Asterix,
  falling by 0.009 overall. Screen 6 FS digits improved in the
  original 224×144 region (22.30 → 21.53 digit error, horizontal
  24.07 → 22.78). Checker error rose from 22.68 to 22.79 and
  dark horizontals still had zero correct directions.
- [12 full frames](msx2.csv) use default geometry and diffusion.
  Reused the matching MSX2 candidate scores in channels.csv.
  All 12 CLI scores rose, by 1.011 on average. Screen 7 space3
  rose from 9.63 to 11.98. No crop metrics inferred for these.
  Saved sources, .scN files and native previews locally under
  `build/encoding-quality/9010b0ff-msx` with base and final labels.

### Rejected palette trial

Inspected the native digits and Asterix images. The dark band
of the Screen 6 FS fixture still looks purple. Its two inks are
(36,0,36) and (109,73,109). The mean channel range of neutral 4×4
boxes remains 36. On Screens 5 and 7 the same measure fell from
23.92 to 23.86 and 25.41 to 25.33 respectively.

With the dot patterns frozen, find the most common ink on source
pixels below 32 in all channels with channel range at most four.
Require at least 100 pixels and a non-neutral winning ink. Compare
its nearest neutral to the mean source luma on that subset, the
next brighter neutral and single-channel steps toward the first
neutral. Skip occupied colors. Tested 19 distinct changes on
eight native frames. Only two raised decoded S2. Both were on
Screen 6 digits. Changing (36,0,36) to neutral 36 improved S2
from −30.36 to −26.74 but raised 8×8 tone error 3.25 → 10.13.
Changing it to (36,0,0) scored −24.03 but worsened edge, dark,
tone and return error. Do not keep either. On Screen 5 digits
neutral 36 lost 17.46 S2.

### Cost, compatibility and release checks

- Alternated baseline and trial order on FS digits and Asterix
  in each screen. Verified the twelve .scN exports against the
  scored files. Mean child CPU time for one native encode rose
  2.103 → 3.482 seconds (+66%), median 1.734 → 2.818. These
  runs overlapped compilation. The search adds eight diffusion
  patterns for nested comparison and eight more for the dots.
  Aligned box checks read at most eight residuals per proposal.
- Replayed Asterix separately on all three screens with Atkinson,
  strength 0.67 and clamp 0.055. All three matched native API
  pixels. Screen 2 and Screen 8 exports were unchanged, as were
  Screens 5–7 with none, Bayer 4×4, opt-checker, Gilbert, zero
  strength or zero clamp. All 14 analytical tests passed.
- Reused all Makena shootout results. No MSX rows. Checked 35
  rows in descending S2 order, all 13 CSV matches, the 22
  unchanged external rows and both comparisons in the root
  README. The existing HAM6 Strips results with Atkinson at
  width 320 and default swaps remain 79.25 → 79.67 on fantasy.jpg
  and 66.99 → 67.22 on photo.jpg from 360bb4af to abe87528.
- Verified both local comparison asset digests including both
  WASM modules and checked their manifests against 9010b0ff
  and d48132c5. The sandbox blocked HTTP on loopback ports
  4173 and 4174 and the approval request failed. Live URL
  checks remain pending. The wrapper rebuilds and tests both
  WASM variants and the production bundle, checks the manifest,
  pushes the two commits and updates the local previews after
  this handoff.
- Smoke coverage used all 135 survey.py cases and the opaque
  224×144 Asterix crop with check_api_equiv in one Python process.
  All CLI/API comparisons passed, including non-Amiga, AGA, HAM6/8,
  Sliced and Strips. Ninja recovered incomplete dependency data and
  rebuilt Release. For the survey and quality work, compiled and
  linked the final changes with the Release compile and link commands.
  Compared all twelve file-backed Mach-O sections in each executable
  with the completed CMake build. Only one build-number digit in the
  version string differed, 1374 → 1378. GCC 16 compiled the indexed
  search and both Emscripten Release configurations compiled the
  two affected translation units in the test directory. The combined
  object files grew by 2,104 bytes per flavor before linking.
- The new msx2-indexed-detail CTest compares BLOAD pixels with
  the API and checks dark verticals, lettering, horizontal strokes,
  edge return, ramp loss and aligned 2×2 tone. Confirmed the starting
  CLI/API pair fails the Screen 5 detail check. Mixing the old CLI
  with the new API also fails the pixel equality check. Separately
  checked that the decoder rejects missing or incorrect headers
  and high palette bits.
- All 27 selected CTests passed on the rebuilt Release binaries.
  Export replay included MSX, CGA 320, Lores and Hires, OCS
  Sliced, AGA at 64, 128 and 256 colors, plain and Sliced
  HAM6/8, Lores Strips depths 1–4, EHB Strips and HAM6 Strips.
  The regular indexed channel detail test also passed. No new
  measured quality claim outside MSX2 Screens 5–7.

### Next experiments

- Return to regular Amiga. On four and eight colors compare the
  two darkest unlocked registers jointly. Use the per-channel
  residual of neutral 4×4 source blocks to choose opposing red
  and blue steps and reject pairs that cannot hold the mean
  luma at the current dot counts. Test the retained 2×2 box
  rule as an independent candidate on the 13 earlier full-frame
  ties and on Hires 16. Keep the current winner eligible. For
  32-color ramps measure the actual step on each side of the
  boundary. On AGA macaw at 64–256 try spending a spare slot
  on a shadow pair with opposite chroma errors.
- For MSX2 and STF Medium try fitting complementary inks in
  RGB333 before diffusion. On the Screen 6 fixture two inks with
  equal purple bias cannot represent any gray between them.
  Try trading a low-use middle ink for black alongside a neutral
  36. Measure both tone and cast. For the excess on Screen 6
  Atkinson digits first cap growth in positive overshoot on
  strong steps when the source flank is nearly flat. Check
  that the improvement in lost contrast survives.
- Inspected refine_sliced_pixels and diffuse_strips. Both compare
  whole phases. For Sliced Lores Asterix and Strips EHB space3,
  try a mask of 2×2 blocks selecting between those two rendered
  phases at the same coordinates. Compute signed residuals from
  the actual displayed colors, since the same index can change
  color within the block. Check the edges crossing the mask,
  repack and replay. Keep the HAM tests as controls. Recheck
  live comparison URLs after the wrapper refresh.

## 2026-12-14 · Local tone in regular Amiga diffusion

Start at e1436ee0. The preceding wrapper verified the web build and
origin/main. Inspect the four-, eight- and sixteen-color dot search.
It checks overlapping means and 8×8 tiles but can increase 2×2
tone error. Test a second search with the MSX2 aligned box check
after the current winner. Also test moving the two darkest inks
together with the existing dots held fixed. Reuse the unchanged
ink-placement baseline PNGs and scores, including the 13 earlier
full-frame ties.

### Development trials

- In an offline diagnostic on 24 Lores four- and eight-ink
  crops, move the two darkest used colors in opposite directions by
  one red or blue nibble, or both. Keep the order by luma and avoid
  duplicates and out-of-range values. Measure mean absolute luma
  error on disjoint 4×4 blocks. On blocks whose source pixels all
  have channel range at most four, also measure the channel range of
  the mean RGB residual. This first screen allowed black to move,
  ignoring the default lock. Of 66 in-range changes, five preserved or
  improved tone and three also passed the cast check where applicable.
  None of these raised S2. Four raised S2 without the checks, all at
  four colors. On FS Asterix moving blue gained 0.01 but raised the
  neutral-block cast by 10.97 levels and edge error by 0.30. On
  Sierra Lite chuck29 moving red gained 0.68 but raised edge error
  by 0.60 and RGB error by 1.07.
- Keep black fixed and repeat using the two darkest visible nonblack
  inks. Of 174 changes, 19 passed the tone check and six also passed
  the cast check. None of those six improved S2. Four-color Asterix
  was the only image to gain S2 without these checks. The opposite
  blue steps gained 0.13 with FS and 0.14 with Sierra Lite. Both
  increased neutral cast by about 0.15, dark error by 0.28 and
  RGB error by 1.01. Reject this fit.
- With the palette unchanged, try the aligned 2×2 guard after
  the released dot search. Across 36 unscaled crops, 26 rounded
  wins, +0.031 S2 mean, no losses. All 1,162,185 axial steps of
  at least four luma levels kept their direction if already
  correct. Reversals fell by 653. Restored only 21 correct dark
  directions. In 16 full frames the guard improved four scores,
  including three of the 13 earlier ties. All four Hires images
  remained byte-identical in decoded pixels.
- On the same 36 crops also try cutting the lightness feedback
  to 0.75 on the new scans and attenuating each tap by dividing
  by 1 + 64 times the squared source luma difference in [0,1].
  Mean S2 gain fell to 0.024 with 23 wins. Return improved by
  0.011 on average compared with 0.015 in the preceding trial.
  Leave the feedback alone.
- The aligned box trial worsened absolute contrast error on
  2,188 individual steps of at least four, including 613 strong
  and 16 dark. Try keeping every such step at least as accurate
  and requiring the sum of absolute RGB errors of the two swapped
  dots to stay level or fall. Traced Hires 0422. All 16 single-dot
  patterns lowered RGB, loss and return errors but lost 0.18–0.35
  S2. The first horizontal swap pass alone gained 0.067. Some
  subsequent vertical swaps gained S2 but increased return error
  and failed the guard. The image finished at 48.49 from 48.40.

### Retained search

Keep the released result eligible. Starting with its palette and
pattern, run the guarded search above. As in the first search,
compare single dots from eight scans of the requested kernel and
then horizontal, vertical and mixed swaps within aligned 8×8
tiles. Keep the overlapping window test and the shadow contrast
limit. For each change check the sum of absolute tone errors of
the affected aligned 2×2 boxes as well. A swap within one box
cannot change its mean. Compare each affected step to the current
neighbors, including the other proposed endpoint on a shared step.

Check the whole frame against the start of this second search for
strong-edge, dark, all-step, 8×8 tone, RGB and one-pixel return
errors. Keep the existing allowance of 0.1 byte on mean loss.
Require more than 0.001 S2 improvement over the current winner.
The additional search uses eight diffusion scans and up to 34
pattern comparisons. Recompute scans to avoid holding eight index
maps in memory.

Inspected finish_plain in the CLI and API, plus both callers'
eligibility checks. Only plain automatic Amiga palettes at depths
2–4, including interlace and AGA, get the extra search. Keep
positive strength and clamp, the selected kernel and serpentine
setting. Supplied palettes, reserves, transparency, zero strength
or clamp, ordered patterns, one plane, 32–256 colors, EHB, HAM,
Sliced and Strips skip it. MSX2 still uses its existing aligned
box rule. No mode dispatch, palette values or packing changed.

### Measured detail

[36 native pairs](stroke-tone-detail.csv) use the 224×144 opaque
sources and flags of ink-placement-detail.csv. Rescore native PNGs
with the starting Release CLI against the same unscaled source.
FS denotes Floyd–Steinberg. Count axial steps of at least 20 byte
luma levels as strong. Dark means require 100 pairs with both ends
below 32. Return measures swing back on a nearly flat flank and
can include dither noise. The last two columns use absolute error
of mean luma on complete aligned boxes. Means include ties.

| Mode and kernel | Wins / cases | ΔS2 | Edge MAE | Loss | Excess | Dark | Return | 2×2 | 4×4 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lores 4 FS | 3 / 8 | +0.0075 | −0.0009 | −0.0011 | +0.0002 | −0.0185 | +0.0000 | −0.0019 | −0.0017 |
| Lores 4 Sierra Lite | 2 / 4 | +0.0250 | −0.0020 | −0.0028 | +0.0008 | −0.0413 | −0.0001 | −0.0035 | −0.0018 |
| Lores 8 FS | 8 / 8 | +0.0550 | −0.0430 | −0.0278 | −0.0152 | −0.0720 | −0.0143 | −0.0103 | −0.0079 |
| Lores 8 Stucki | 4 / 4 | +0.0225 | −0.0184 | −0.0139 | −0.0045 | −0.0599 | −0.0098 | −0.0092 | −0.0040 |
| Hires 16 FS | 6 / 8 | +0.0450 | −0.0125 | −0.0086 | −0.0040 | −0.0649 | −0.0048 | −0.0057 | −0.0035 |
| Lores 16 Jarvis | 2 / 4 | +0.0200 | −0.0044 | −0.0017 | −0.0027 | −0.0182 | −0.0057 | −0.0031 | −0.0002 |
| All | 25 / 36 | +0.0314 | −0.0153 | −0.0104 | −0.0049 | −0.0478 | −0.0060 | −0.0058 | −0.0036 |

- 31 changed, 25 rounded wins, no S2 losses. Without ramps
  mean gain +0.0312. Strong-edge error fell on 16. No increase
  in strong-edge, dark, return, all-step, 8×8, RGB or 2×2 mean
  errors. Five 4×4 means rose, by up to 0.00314 on Hires space3.
  Error on adjacent nearly flat steps rose on three by up to
  0.080 on four-color Sierra Lite Asterix. Excess rose on four,
  at most 0.00568 on eight-color FS shooter. Loss rose once,
  by 0.00148 on Jarvis space3.
- Explicitly checked all 1,162,185 axial steps of at least four.
  Absolute step error fell on 1,273 and increased on none.
  This includes 402 better strong and 142 better dark steps.
  Correct directions rose from 603,439 to 603,769. Reversals fell
  from 14,722 to 14,413. No correct step was lost and no new
  reversal appeared. Of 128,820 eligible dark steps, correct
  rose from 60,500 to 60,535 and reversed fell from 800 to 786.
  The aligned box trial alone recovered 1,407 directions overall
  and reduced average edge MAE by 0.0302. Prefer the smaller
  gain that protects each stroke and recovers more dark steps.
- Reviewed the saved native pairs under the ignored
  `build/encoding-quality/e1436ee0-tone` directory, with base
  and strict suffixes. Differences are subtle. Eight-color FS
  space3 gained 0.20 S2 and edge error fell 20.77 → 20.57.
  Hires Asterix dark error fell 2.76 → 2.64. On eight-color FS
  digits horizontal error fell 12.75 → 12.55 and checker error
  15.73 → 15.67. Dark digit error edged up 5.328 → 5.329.
  Most dark vertical lines still disappear. Four-color digits
  and Hires digits remained identical with FS.

### Other palette diagnostics

These are offline experiments on previously scored native PNGs.
Use --score-vs against the saved 224×144 source. No change to
either encoder or new export claim here.

- Rechecked the 32-color ramps from color-detail.csv. All 144
  green-to-black transitions reproduce 182.376 levels exactly.
  The other 144 use (238,17,0) against black, producing 62.7572
  instead of 54.213. All 32 colors are in use. Of 1,799 pixels
  using that ink, 720 represent pure red. Move those 720 to a
  new pure red. Free one of the other 30 nonblack colors by
  reassigning each of its pixels to another existing ink with
  minimum squared RGB plus squared luma error. Only dropping
  (17,0,0) improved rounded S2, from 67.07 to 67.40. It reproduced
  both boundaries exactly but replaced 720 dark reds with black.
  Dark error rose 0.506 → 0.533 and all-step error 0.908 → 0.924.
  Mapping the same pixels to (34,0,0) scored 65.60. Reject.
- On the 256-color AGA macaw tie from nested-detail.csv, 255
  colors are visible. Of the near-black steps of at least four
  levels, 14 are flat and 90 reversed. Group pixels by their
  displayed ink and the sign of their luma residual. Separately
  below and above the 32-level cutoff try the four groups with
  highest summed squared RGB error. Put their rounded source mean
  into the spare slot one at a time. Move only pixels in that
  group that improve both squared RGB and absolute luma error.
  Three shadow candidates tied at 92.65 and five trials lost
  0.01–0.03 S2. Changing 79 pixels from (103,2,0) to (101,8,7)
  reduced dark error 2.373 → 2.256 but raised 8×8 tone error
  0.461 → 0.464. No rounded win.

### Full frames

[16 default-geometry comparisons](stroke-tone.csv) reuse the same
local inputs, settings and starting CLI scores as ink-placement.csv.
Eleven wins and five ties, +0.0381 S2 mean. Nine of the 13 previous
ties improved. Hires 16 gained on two of four (+0.0275 mean),
Lores four on three of four (+0.0125), Lores eight on six of eight
(+0.0563). Eight-color 0376 improved most at 5.21 → 5.37. The
decoded Hires 0069 and 0543 and eight-color 0543 previews stayed
identical. Four-color 0419 and eight-color 0457 changed at the
same printed score. These are full-frame CLI scores only.

### Verification and release

- All 15 analytical tests passed. Extended details.py to measure
  complete aligned 2×2 and 4×4 means. Verified both columns
  independently from integer sums and recomputed the existing
  detail columns, including 8×8. Checked the native sources against
  detail_fixture.py and opaque example center crops. Added checks
  for tone, dark error and contrast on eight-color space3 and
  sixteen-color Hires Asterix to indexed-channel-detail.
- Reused the Makena results since no row uses this search. Checked
  all 35 README rows for descending S2, all 13 png2amiga rows
  against shootout.csv, the 22 unchanged external results and both
  comparisons in the text. Rechecked the earlier HAM6 Strips
  measurements at width 320 with Atkinson and default swaps.
  From 360bb4af to abe87528 fantasy.jpg rose 79.25 → 79.67 and
  photo.jpg 66.99 → 67.22 S2.
- Verified the local comparison trees against the last two
  committed web manifests at e1436ee0 and 9010b0ff, including both
  WASM modules in each digest. The browser host was unavailable.
  The sandbox blocked loopback HTTP on ports 4173 and 4174 and
  the approval request failed. Live URL checks remain pending.
  The wrapper rebuilds the two WASM variants and production site,
  checks the smoke tests and manifest, commits the generated assets,
  pushes both commits and updates the local previews after handoff.
- Replayed all 36 final ILBM exports against the native PNGs used
  for scoring. Replayed the 36 corresponding starting exports too,
  reusing existing files for 24 of them. All pairs had identical
  RGB444 palettes of the expected depth. On digits and Asterix in
  all six groups the 12 starting exports reproduced the earlier
  files byte for byte and all 12 final API previews matched.
  Alternating the order of the two CLI builds, mean child CPU
  for those 12 cases including startup and IFF output rose from
  1.470 to 1.672 seconds (+14%), median 1.381 → 1.565. Other
  compilation and encoding ran concurrently.
- The 17 bypass controls matched starting IFF bytes. These were
  Lores 16 with none, Bayer 4×4, opt-checker, Gilbert, zero clamp,
  zero strength, reserves, supplied palette or Sliced, plus Lores
  depths 1 and 5, AGA 6–8, HAM6, HAM8 and EHB. Replayed AGA
  Hires 16, interlaced Lores 8 and interlaced Hires 16 on 96×59
  with Atkinson, strength 0.67, clamp 0.055, locked register 5
  at #cc1144 and a pin to slot 5 at (4,17). All matched the API.
- Additional Atkinson quality and replay on the same native
  digits, Asterix, chuck29 and space3 used for the previous
  eight-color Atkinson checks. Reused the starting results.
  All eight final ILBM files matched API pixels. Lores OCS
  gains in order were +0.01, 0, +0.12 and +0.06. On AGA they
  were +0.03, +0.01, +0.05 and +0.02. AGA space3 return fell
  6.20 → 6.15 and dark error 7.45 → 7.42. Both digit crops
  kept the previous dark vertical contrast, 1.01 on OCS and
  10.11 on AGA against 5.56. The dot changes still leave the
  same missing or exaggerated detail there.
- GCC 16 and both Emscripten Release configurations compiled
  indexed_refine.cpp. The unlinked SIMD and scalar object files
  were 308 and 296 bytes smaller respectively. Linked size and
  browser behavior of the new code remain for the wrapper.
- Ninja recovered incomplete dependency data and rebuilt Release.
  It compiled the CLI object before the final edit and the API
  object after it. Another dry run asked to rebuild all 156
  targets. Used Ninja's generated compile and link commands to
  refresh the CLI. Both indexed_refine objects matched the one
  tested. Compared both rebuilt executables to the test binaries
  linked with the same Release commands. All 12 file-backed Mach-O
  sections matched per executable. The files also matched outside
  those sections after excluding the link UUID, filename-dependent
  ad hoc signatures and the corresponding size fields.
- Ran 28 selected CTests with the generated commands pointing to
  the test binaries. All passed. Export replay included MSX2,
  CGA 320, GBA, plain Lores and Hires, EHB, AGA 64–256, OCS and
  AGA Sliced, dual playfield, plain and Sliced HAM6/8 and Strips
  with dual playfield, Lores depths 1–4, EHB and HAM6. These
  checks establish replay and regression coverage. New measured
  encoder gains are confined to regular depths 2–4.
- Smoke coverage used all 135 survey.py cases and the native
  Asterix crop with check_api_equiv in a single Python process.
  The final CLI and API previews matched on every case, including
  non-Amiga modes, HAM6/8, Sliced, Strips and AGA. This checks
  parity separately from quality and hardware replay.

### Next experiments

- Rotate to Thomson TO8 bitmaps. Inspection of encode_bitmap and
  thomson_palette_refine.hpp found the same palette-keyed cache
  for 320×4 and 160×16. Test the two aligned box variants on the
  winning palette after the cache. The TO8 channel table jumps
  from 0 to 96. For a dark step try a blue-only increment first
  (6.93 luma levels), checking blue cast on neutral 4×4 boxes.
  For 320×4 verify page B as high plane, page A as low plane.
  At 160×16 replay the two page B nibbles before the two from A.
  Include 640×2 and the 8×1 attribute modes as separate controls.
- For Hires 0069 and 0543 try selecting the best one of the
  four possible 2×2 alignments for a frame. Compare dot swaps
  at distance one across an 8×8 boundary only when both tiles
  retain their tone. Try rejecting extra swing on each nearly
  flat flank locally before the whole-frame return check. On
  dark Atkinson strokes measure resolved directions and excess
  separately. The two chipsets err in opposite directions.
- In 32-color ramps try sharing the darkest red and blue register
  by choosing a common low-luma ink and alternating it with black
  on both ramps. Require no new color cast in neutral blocks or
  loss of dark direction. On AGA macaw group the reversed steps
  by the two participating register numbers and fit the slot
  for the endpoint with the larger signed residual. Compare to
  splitting an entire cluster at depths 6–8.
- Inspected refine_sliced_pixels and diffuse_strips. Both already
  have two rendered patterns. For Sliced Lores Asterix and Strips
  EHB space3, test single changes restricted to the same position
  in the other pattern. Check every incident step of at least
  four using the displayed colors. The Strips picker excludes
  both EHB partners at a masked write. Keep these legal choices
  and recheck after packing at the first pixel of each interval.
  Replay HAM6/8 separately and follow HAM changes through the next
  SET. Verify the live URLs after the wrapper refresh.

## 2026-12-15 · Thomson TO8 indexed bitmaps

Start from 1eef1c18 (encoder 5cf71a83). The prior wrapper verified
the release assets and origin/main. Inspect the native TO8 bitmap
path shared by the CLI and API. Palette fitting caches complete
encodes keyed by the hardware palette. A better placement of dots
with identical inks would retrieve the old pattern. Test a final
search after palette fitting and pack its actual indices. Compare
the MSX2 shadow and box checks to the stricter Amiga stroke rule.
Keep 640×2 and both attribute modes as controls.

### Development trials

Use native 320×200 and 160×200 center crops of Asterix, chuck29,
fantasy, ramps and space3, plus detail_fixture.py tiled from the
upper left. Use Floyd–Steinberg and the default tuning. Replay
both exported pages with the .pal sidecar and score the resulting
RGB bytes with the baseline CLI's --score-vs. Measure contrast
loss, excess and the return toward a strong edge on its next
nearly flat step using details.py. For every aligned 4×4 block
whose source pixels each span at most four levels across RGB,
measure the channel range of the mean RGB residual. Average this
cast over eligible blocks in each frame. Ten frames had such blocks.

- Try the guarded MSX2 palette and diffusion search including
  shadow checks, nested patches and dot moves with the aligned
  2×2 guard. Twelve gains, +3.403 S2 mean. All twelve palettes
  stayed fixed. Four-color space3 gained 2.76 yet its neutral
  cast rose from 28.41 to 67.63 on 52 blocks. On sixteen-color
  chuck29, one-pixel return rose by 0.256 and overall step error
  by 1.52. Four-color digits gained 5.45 but excess contrast
  rose 2.83. Reject this selection rule.
- Also require nonincreasing RGB, all-step and return errors,
  limiting increases in both loss and excess to 0.1 byte.
  Eleven gains and one tie, +1.243 S2. Four-color ramps tied.
  A separate run restricting changes to nested patches and dots
  with a second, stricter stroke pass gained 1.052. Sixteen-color
  chuck29 lost most of the improvement in dark error. Keep
  whole-frame diffusion candidates eligible.
- Add the stricter stroke pass to the full search and, before
  the local passes, try moving each used register by one hardware
  level in blue, red and green order with the dot pattern held
  fixed. Eleven gains, +2.102 mean. Four-color Asterix gained
  6.18. Four-color digits lost the cast on its neutral blocks
  but on space3 it rose 1.96. Add the neutral check above,
  requiring no increase over the initial fit. Mean +2.101,
  with cast lower on three frames and unchanged on seven.
- Trying a second register pass after the local search gave six
  more increases (+0.244 across twelve), each with worse RGB and
  2×2, 4×4 and 8×8 tone errors than the first pass. On sixteen-color
  space3, strong-edge MAE rose 0.603 and return rose 0.168. Stop
  before the second register pass.
- For the remaining four-color ramps tie, check offline all 63
  in-range single-register neighbors at distance one in any
  combination of channels, holding indices fixed. None of 44
  simultaneous changes passed the detail, color and cast checks.
  Only one of 19 single-channel moves passed. Reducing blue in slot
  two tied at −64.23 S2. This image has a blue first ink and no
  black. Reassigning dots as well as colors is worth testing.

### Retained search and code inspection

- The shared Thomson branch in api.cpp enables the extra search
  for opaque 320×4 and 160×16 TO8 bitmaps with positive strength
  and clamp and a supported diffusion kernel. Preserve the existing
  palette fit. Skip storing its intermediate packed frames on these
  two paths. Use the fitted palette and indices to compare full
  diffusion patterns, adjust register codes, then choose patches
  and individual dots. Repack both pages and render the preview
  from the selected indices with the same hardware table.
- Require each accepted frame to beat the current winner by more
  than 0.001 S2. Keep the initial fit as the common reference for
  edge, all-step, shadow, 8×8 tone, one-pixel return, RGB and
  neutral cast checks. Share the 0.1-byte contrast limits with
  CGA and CPC Plus. In the local passes use the MSX2 shadow rule
  and aligned 2×2 checks, then recheck individual strokes with
  the Amiga dot search. The full-frame candidates and palette
  changes can still alter the direction of an individual stroke.
- The CLI and API use the same encoder. No changes to mode
  selection, bit order, dimensions, strength multiplier, receiving
  clamp or the set of eligible kernels. No shootout path uses the
  new search. Reused the cached Makena results and checked the 35
  README rows in descending S2 order, all 13 png2amiga matches
  to shootout.csv, the 22 external rows and both text comparisons.

### Measured quality and exported hardware replay

See thomson-detail.csv. Reuse the 12 development inputs and add
16 held-out combinations. At both depths add native center crops
of shooter, macaw, photo and grungy with Floyd–Steinberg, plus
digits with Atkinson, Asterix with Sierra Lite, chuck29 with Stucki
and space3 with Jarvis. Save all sources losslessly before encoding
at native size without scaling. Keep sources, exports and decoded
PNGs locally in the ignored 1eef1c18-to8 experiment directory.
Score the replays against the identical input with the starting
CLI. Three of 56 scores differ from the in-process CLI score
by 0.01 at printed precision. Both sets are in the CSV. The means
below use decoded scores and equal weight per frame.

| TO8 bitmap | Gains / ties | S2 before → after | Strong-edge MAE | Dark MAE | One-pixel return |
|---|---:|---:|---:|---:|---:|
| 320×4 | 13 / 1 | −28.761 → −26.937 | 36.551 → 35.916 | 22.442 → 20.794 | 9.494 → 8.998 |
| 160×16 | 14 / 0 | 7.682 → 9.244 | 20.287 → 19.545 | 21.124 → 19.240 | 7.231 → 6.723 |

- Mean +1.693 S2 overall and +1.388 on the 16 held-out cases,
  all gains. Dark averages exclude grungy at both widths because
  there were no adjacent pixels both below 32. Strong-edge loss
  fell 15.354 → 14.783 and excess fell 13.066 → 12.948. Eleven
  individual frames had more excess, at most +0.0994. No increase
  in strong-edge MAE, loss, return, dark error or RGB error. The
  19 neutral samples averaged 7.582 → 7.130 cast. Sixteen-color
  ramps gained 3.12 S2 but 2×2 tone error rose 0.012. At the same
  depth photo gained 0.01 with 4×4 error up 0.006.
- In the first 224×144 of four-color Floyd–Steinberg digits,
  mean absolute step errors fell 25.20 → 24.37 on lettering,
  27.37 → 26.89 on horizontal hairlines, 22.53 → 22.17 on verticals
  and 29.16 → 28.44 on checkers. Dark vertical contrast remains
  excessive at 22.70 versus 5.56, previously 22.80. The darker
  rows still look stippled. Neutral cast on this frame fell
  3.62 → 0. Four-color space3 still has blue shadows despite the
  improvement over both the rejected trial and original fit.
- Across 142,857 dark axial steps of at least four levels, correct
  directions rose 45,299 → 45,833 and reversals fell 8,650 → 7,349.
  All 22 previously correct dark directions lost and all 26 new
  increases in dark overshoot came from sixteen-color FS chuck29.
  That frame gained 7.00 S2 and its dark MAE fell by 13.50, but
  there were only 110 such dark steps. Across all 353,874 strong
  edges, correct directions rose 230,501 → 235,918 with 150 losses
  of direction, also confined to that frame.
- Decode the two 8,000-byte pages and GB,R palette registers
  independently. For four colors read B as high plane and A as
  low plane, MSB first. For sixteen read high then low nibbles
  of B, followed by high then low nibbles of A. All 28 final
  exports matched native API RGB pixels. Eight changed palettes,
  19 changed only the index map and four-color ramps was byte
  identical. The 12 development exports reproduced the retained
  trial exactly after cleanup.
- Traced those 22 dark steps to the lower left of chuck29. Replaying
  the new palette with the old dots lost no directions. Keeping the
  old palette with the new dots lost all 22. Both versions use
  slots 14, 0 and 1 there (black, blue and gray). In an offline
  repair, restore the original indices on both endpoints of the
  affected steps. This changes 26 pixels and leaves three directions
  lost at neighboring steps. Reversals drop from 20 to 12 but dark
  MAE rises 26.54 → 29.49, S2 falls 19.56 → 19.52 and RGB error
  exceeds the starting fit. Restoring all pixels below 32 recovers
  every direction but returns dark MAE to 40.04. Restoring the
  affected 8×8 tiles instead raises it to 40.38. Reject all three.

### Verification

- The API matched both custom Atkinson exports at strength 0.67
  and clamp 0.055 on native Asterix. Timed a separate repeat of
  digits, Asterix, space3 and chuck29 at both widths with
  Floyd–Steinberg, alternating build order. All 16 pairs of files
  (.bin and .pal) reproduced their earlier bytes. Child CPU time
  including startup and output averaged 0.636 → 2.172 seconds per
  frame (3.42×), medians 0.646 → 2.231. Other builds and encodes
  ran concurrently. This is a substantial cost for the added search.
- All 15 analytical detail tests passed. Compiled indexed_refine,
  thomson and api with both Emscripten Release configurations.
  Combined unlinked object sizes increased by 5,676 bytes SIMD
  and 14,684 bytes scalar. The wrapper measures linked sizes.
- Rechecked the earlier 320-wide Atkinson HAM6 Strips results with
  default swaps in full-strips-abe87528.json. From 360bb4af to
  abe87528 fantasy.jpg rose 79.25 → 79.67 and photo.jpg rose
  66.99 → 67.22 S2. No new HAM quality claims in this pass.
- All 17 bypass controls matched baseline bytes. These covered
  TO7 and TO8 forme-couleur, TO8 640×2 and both affected modes
  with none, Bayer 4×4, opt-checker, Gilbert, zero strength, zero
  clamp or one transparent pixel.
- All 33 focused CTests passed. Added thomson-indexed-detail for
  hardware replay, API parity, neutral cast, digits, hairlines,
  checkers, dark gradients, tone and edge behavior. Included
  CGA 320 and CPC Plus two-ink regressions for the shared contrast
  comparison, MSX2 and regular Amiga detail, GBA, plain and Sliced
  Amiga export replay including HAM6/8, AGA 64–256, dual playfield
  and Strips replay for dual playfield, Lores depths 1–4, EHB
  and HAM6.
- Used the generated Release commands to compile and link the
  final CLI and API for tests and the inventory. Ran the generated
  CTest commands with these executable paths. Ninja recovered
  incomplete dependency data and did a full rebuild. Both rebuilt
  executables matched all 12 file-backed Mach-O sections of their
  tested counterpart except for the generated version string
  (1378 → 1382). All three recompiled encoder objects matched
  byte for byte for both targets.
- Checked the current and previous comparison trees for 1eef1c18
  and e1436ee0 against their committed manifests including both
  WASM modules. The browser access host was unavailable. The
  sandbox blocked HTTP on loopback ports 4173 and 4174 and the
  approval request failed. Live URL verification remains pending.
  The wrapper handles the production build, WASM smoke and
  manifest checks, commits, push and local snapshot refresh.
- Smoke coverage used all 135 survey.py cases through the CLI
  and API with the previous 224×144 Asterix crop. Every preview
  matched, including the five Thomson modes, all other non-Amiga
  families, HAM6/8, Sliced and Strips. These are parity checks.
  The new measured quality comparisons cover only the two TO8
  bitmap modes above.

### Next experiments

- Return to regular AGA 64–256. Inspection of refill_palettes
  shows it only considers unused slots and ranks squared color
  and step residuals. On macaw and thin lettering count assignments
  to each pair of registers on reversed steps. Try changing only
  one channel of the less frequent endpoint with the dots fixed,
  even when no slots are free. Compare the lightness and spatial
  fits against the current winner. Reuse the Makena reference
  and rescore only affected png2amiga rows if retained.
- For Sliced Lores Asterix and Strips EHB space3, inspection of
  refine_sliced_pixels and diffuse_strips confirms that both
  discard one entire rendered pattern. Test selecting 2×2 patches
  from the other pattern only where row or interval palettes
  match at each position. Use displayed RGB for incident steps
  and the return check. Replay the packed planes across capped
  row changes and masked writes before accepting. Keep HAM
  separate because a changed operation affects later pixels.
- On TO8 chuck29 try restoring only the weaker endpoint of a
  lost step using the nearest of black, blue and gray. Check all
  neighboring steps before and after, then score against the
  current result. Try a fourth ink reserved for neutral ramps
  with a fresh diffusion pass and the new cast check. For 640×2
  compare a threshold projected onto the segment between its
  two programmable colors with the CPC Plus approach, using
  actual TO8 levels. Replay eight bits from page B then eight
  from A. Recheck the local comparison URLs after refresh.

## 2026-12-15 · Stroke recovery in regular AGA diffusion

Start at b2f8f860 (encoder 8bb31875). The last wrapper completed
its web build and verified origin/main. Reuse the 320-wide Atkinson
HAM6 Strips measurements with default swaps from
full-strips-abe87528.json. From 360bb4af to abe87528 fantasy.jpg
improved 79.25 → 79.67 S2 and photo.jpg improved 66.99 → 67.22.

### Inspection and experiment

Regular Amiga 64–256 color auto palettes already have a channel fit,
unused-register refill and selection between diffusion patterns
down to nested patches. The later individual dot search runs only
on smaller palettes. Test that search on the finished AGA patterns.
Separately count which missed strokes can be recovered by moving
one register while keeping its assignments fixed. Use the 224×144
native targets and decoded results from nested-detail.csv. Checked
the cached detail columns against the original sources. Recheck
current Release exports before drawing conclusions.

### Development trials

Use Floyd–Steinberg at default strength and clamp on Asterix,
chuck29, digits-aa, grungy, ramps and space3 at 64 colors,
digits-aa at 128 and 256 and macaw at 256. Work in byte luma
with the same coefficients and axial steps as details.py.
Compare S2 on native decoded PNGs at two decimals.

- On macaw, 2,358 of 21,546 steps of at least four levels
  reversed. Group by the unordered pair of displayed colors.
  The 360 pairs include one responsible for 198 reversals. For
  the less frequent endpoint, change a single channel by the
  smallest integer that flips the ordering. Never move black.
  Of 812 distinct in-range proposals, 254 kept all previously
  correct directions. Only three also kept edge, all-step, dark,
  8×8 tone, RGB and one-pixel return errors from increasing.
  They scored 92.64, 92.65 and 92.65 against 92.65. On Asterix
  and space3 none of 104 and 200 moves respectively passed.
  Both 64- and 256-color digits had zero reversals, but 667 and
  one flat step respectively. A shared slot cannot separate two
  dots assigned to that same slot. Reject the register change.
- Use the existing individual dot search with the aligned 2×2
  test. Nine S2 ties. Also require that no incident step of at
  least four levels gets worse. Three wins, +0.008 mean.
- Instead try a second nested selection with the shadow contrast
  guard applied to the entire palette. Guard the direction of
  steps in all tones and check overlapping 2×2 RGB sums when
  replacing a single dot. Require nonincreasing full-frame RGB
  error against each previous winner. Try both initial scan
  directions, OKLab or opsin lightness and decision feedback
  of 0.25 or 0.75 on lightness with 1.4 on color. Six wins,
  +0.030 mean. Interleaving another phase with directional
  attenuation 512 and lightness feedback 0.5 gave seven wins
  but space3 still gained just 0.04.
- With attenuation 512 throughout and lightness feedback 0.1
  and 0.5, space3 improved 77.11 → 77.23. Seven wins, +0.039
  mean. Insert a higher lightness weight (8 instead of 3) at
  attenuation 128 with 0.25 lightness and 0.8 color feedback.
  Seven wins, +0.042 mean. Compared with the previous trial,
  chuck29 gained another 0.04 and edge MAE fell another 0.023.
  Grungy gave back 0.01 and its one-pixel return tied baseline.
  Macaw and the exact ramps crop remained tied. Keep this last
  combination and check other images and kernels.

### Retained search

The final pass follows the original nested selection only for
regular Amiga indexed palettes above 32 colors. Keep the palette
fixed and use the requested diffusion kernel. Scale each transfer
by 1 / (1 + attenuation × squared source luma difference) in
normalized sRGB. This lets residuals travel along a contour more
easily than across it. Keep the explicit strength, clamp and
serpentine option. Compare the 12 patterns one at a time. Test
1×1, 2×2 and 4×4 changes, then their combined effect inside 8×8
tiles. Check the incident steps at both sizes, including across
borders. Protect correct directions on source steps of at least
four levels, never reverse a flat rendering of such a step and
never increase its overshoot when both endpoints are below 32.

Each accepted frame must beat its predecessor by over 0.001 S2.
Keep the existing strong-edge, dark, all-step, one-pixel return,
8×8 tone and contrast loss checks against the prior nested result.
The full-frame loss allowance remains 0.1 byte. The extra pass
uses the same temporary storage and scoring code. No changes to
the shared dispatch, packed format or register constraints.

A separate offline macaw trial used the spare 256th color. For
each of the 16 most frequent reversed pairs, collect the unique
positions on one side and replace just those dots with their
rounded mean source RGB. Repeat for the opposite side. Of 32
trials, 29 recovered at least one direction. Twelve also kept
every correct step and never reversed a flat one. Four passed
the frame checks used for the single-channel trial and scored
92.64 twice and 92.65 twice. Reject. For the most frequent pair,
changing (195,17,15) to (195,13,13) locally recovered 200 steps
without losing a correct one. The other endpoint recovered 204
but lost 55. Investigate which 2×2 windows have room for a change
before assigning the new color.

### Rotation through the inventory

Inspected the Tandy path in main.cpp, api.cpp and tandy.hpp. The
CLI delegates to the API. Exact RGBI art bypasses diffusion. At
640 pixels the encoder exhaustively picks four of 16 swatches on
64 histogram means before diffusion. At 160 and 320 all 16 inks
are available. No encoder changes here.

Replayed the native raw exports for all three widths with default
Floyd–Steinberg on the digit fixture tiled from the upper left
and clipped to 200 rows. Use two 8 KiB banks at 160, four banks
otherwise. Decode high then low nibbles or, at 640, adjacent low
and high bitplanes MSB first. Read the 16 trailing register IDs
and use the RGBI table including brown. All three matched API
pixels exactly. These are single baseline measurements to guide
the next pass. The three targets have different crops.

| Tandy width | S2 | Strong-edge MAE | Dark MAE | One-pixel return |
|---|---:|---:|---:|---:|
| 160 | −27.32 | 39.80 | 31.28 | 12.89 |
| 320 | −30.22 | 39.94 | 32.85 | 13.06 |
| 640 | −37.09 | 39.92 | 35.62 | 10.67 |

On the first 224×144 at 640 the selected registers were 0, 7, 8
and 15. Dark digits had mean directed contrast 21.49 versus 6.64
in the source with 60.91% flat and 6.90% reversed. At 320 the
same region measured 20.35 with 60.08% flat and 7.62% reversed.

### Measured AGA quality

[30 before and after pairs](aga-strokes-detail.csv) at 224×144
Lores without scaling. Use centered opaque RGB crops saved as PNG
and the antialiased digit fixture. Invert nearest-neighbor display
scaling before measuring. Rescore the native pixels with the starting
Release CLI's --score-vs against those exact files. Verified all
30 cached starting S2 scores against nested-detail.csv and every
source against the examples or generated fixture. The cleaned build
reproduced the nine development results pixel for pixel. Kept the
sources and both native renders under the ignored local directory
build/encoding-quality/b2f8f860-aga with base and candidate suffixes.

| Colors | Wins / ties | S2 | Strong-edge MAE | Dark MAE | One-pixel return |
|---|---:|---:|---:|---:|---:|
| 64 | 9 / 1 | 86.424 → 86.490 | 3.523 → 3.501 | 2.289 → 2.266 | 0.920 → 0.909 |
| 128 | 9 / 1 | 90.772 → 90.820 | 2.535 → 2.506 | 1.267 → 1.248 | 0.780 → 0.762 |
| 256 | 8 / 2 | 92.882 → 92.912 | 2.391 → 2.374 | 0.968 → 0.959 | 0.722 → 0.715 |

- Mean S2 rose 90.026 → 90.074. Of the 21 combinations held out
  during this pass, 19 improved (+0.050 mean across 21). Atkinson
  digits, Jarvis chuck29, Sierra Lite space3 and Stucki Asterix
  gained 0.04, 0.07, 0.07 and 0.05. The ties were macaw and
  three perfect ramps. Dark means include only images with 100 or
  more pairs below 32 (7, 6 and 7 respectively). All means weight
  each eligible frame equally.
- Over 911,262 axial steps spanning at least four byte levels,
  correct directions rose 854,590 → 855,864. Reversals fell
  7,299 → 6,934. Of 88,540 such dark steps, correct directions
  rose 85,199 → 85,247 and reversals fell 268 → 258. Independently
  checked every pair. No correct direction was lost, no flat step
  reversed and no dark overshoot increased on these steps.
- Strong-edge (at least 20) loss fell 1.541 → 1.525, excess
  1.275 → 1.269. Loss rose by 0.00014 on 128-color digits.
  Excess rose by 0.005 on 128-color space3 and 0.00043 on Stucki
  Asterix. No increases in frame edge MAE, dark, one-pixel return,
  all-step, seam, RGB or 8×8 tone errors. Six 2×2 tone errors rose
  (largest +0.009 on maui) and three 4×4 errors rose (largest
  +0.0022 on 3macao).
- At 64 colors with Floyd–Steinberg, digit, horizontal, vertical
  and checker step MAEs fell 2.142 → 2.114, 1.313 → 1.307,
  1.925 → 1.909 and 2.434 → 2.415. One-pixel return fell
  0.431 → 0.408. Dark vertical contrast slipped 5.067 → 5.044
  against 5.561 in the source. Mean dark digit contrast fell
  6.220 → 6.214 and at 128 colors 6.354 → 6.345 against 6.636.
  At 256 colors horizontal line error rose 0.54567 → 0.54627.
  The changes look subtle on the native digit, Asterix and space3
  crops. The darkest rows of digits are still difficult to read.

### AGA hardware replay, compatibility and cost

- Alternating Release CLI order, exported the digit fixture and
  Asterix at 64 colors with Floyd–Steinberg, space3 at 128 with
  Sierra Lite and Asterix at 256 with Stucki. Independently read
  CMAP and the ILBM bitplanes using check_amiga_export_replay.py.
  All eight matched the measured crops, including the four
  cached starting renders when checked against fresh baseline
  exports. All four palette pairs matched byte for byte. The new
  API previews also matched the four new CLI exports exactly.
- Mean child CPU including startup and ILBM output increased
  6.315 → 6.796 seconds (+7.6%). Individual times in that order
  were 3.32 → 3.73, 3.37 → 3.77, 6.49 → 6.96 and 12.08 → 12.73.
  Other tests ran concurrently. The new pass uses more CPU for
  a modest increase in quality.
- For the partial 96×59 fixture replayed Hires 64, interlaced
  Lores 128 and interlaced Hires 256 with Atkinson, 0.67 strength,
  0.055 clamp, register 9 locked to #cc1144 and pinned at (4,17).
  The exported pixels matched the API. All 17 byte comparisons
  with baseline passed. These covered AGA 64 with none, Bayer
  4×4, opt-checker, Gilbert, zero clamp, zero strength, two
  reserves, a supplied palette or Sliced with one change, plus
  default OCS Lores depths 1–5, EHB, HAM6 and HAM8.
- Built native CLI and API with the generated Release commands
  using the new indexed_refine object. Compiled that source with
  GCC 16 and with both Emscripten Release configurations. Unlinked
  object sizes increased by 1,144 bytes SIMD and 1,440 scalar.
  The wrapper checks linked sizes. All 15 analytical tests passed.
- All 40 focused CTests passed with the two final executable paths
  substituted in the generated CTest commands. Tightened
  indexed-refill-detail on the 64-color fixture. It now rejects
  the earlier return and digit errors and checks the checker,
  edge loss and dark vertical contrast. Included AGA score floors
  and Best versus plain, indexed detail across smaller palettes,
  CPC Plus, Thomson, MSX2, CGA and GBA. Export replay covered
  AGA 64–256, plain and Sliced HAM6/8, HAM6 Best, Sliced indexed
  and dual playfield, and Strips Lores 1–4, dual playfield, EHB
  and HAM6. No new Sliced, Strips or HAM quality claims.
- Verified the previous wrapper's current and previous local
  snapshots for b2f8f860 and 1eef1c18 against the committed
  manifests and recomputed the asset hashes. HTTP requests to
  127.0.0.1 ports 4173 and 4174 could not connect. The request
  for approval outside the sandbox failed and the browser host
  was unavailable. Live URL verification remains pending. The
  wrapper handles both WASM builds, production assets, smoke and
  manifest checks, commits, push and preview refresh after handoff.
- Smoke coverage used all 135 survey.py cases with
  check_api_equiv on the final CLI and API and the same native
  224×144 Asterix crop. All previews matched, including all
  non-Amiga families, AGA Lores and Hires, Sliced and Strips.
  These comparisons establish parity separately from the
  decoded quality and hardware replay above.

### Makena shootout

Reused the cached 320×213 target after checking pixel equality
with the Lanczos resize of examples/makena.jpg. Timed just the
two affected PNG commands from tools/shootout/run.sh after tests
finished. No duplicate IFF timing. Use the harness's psnr.py and
external SSIMULACRA2 for the table. Compared native decoded PNGs
to the previous cached AGA shootout renders on the same target.

| AGA 256 | S2 | PSNR (dB) | Edge MAE | Dark MAE | One-pixel return | New time (s) |
|---|---:|---:|---:|---:|---:|---:|
| Regular | 87.50 → 87.61 | 29.40 → 29.44 | 3.270 → 3.224 | 2.104 → 2.081 | 1.233 → 1.223 | 21.10 |
| Best | 87.72 → 87.86 | 29.28 → 29.32 | 3.319 → 3.255 | 2.245 → 2.232 | 1.292 → 1.268 | 46.63 |

Both lost less contrast and had less excess on strong edges.
Best still has higher edge and dark error than regular despite
the higher S2. The lower wall times than the last session are
not evidence of a speedup. Use the paired CPU times above.
Checked the two updated [shootout rows](shootout.csv) and root
README. All 35 rows are in descending S2 order, all 13 png2amiga
rows match the CSV, all 22 external results stayed unchanged and
both narrative comparisons match their rows.

### Next experiments

- Rotate to Tandy. Test the directional kernels on the 160 and
  320 fixed RGBI palettes, preserving the exact-art bypass. At
  640 retain several four-ink choices from four_colors, ranking
  the nearest two-ink mixtures on each histogram mean as well
  as single swatches. Compare the monochrome 0, 7, 8, 15 choice
  with a blue shadow ink and require neutral areas to stay gray.
  Use the above raw replay and digit baseline. Include a native
  four-ink drawing whose colors are far apart in register order.
- In AGA, try limiting undercontrast on each dark step that was
  already weak. Test a signed contrast sum within each 8×8 tile
  so one weaker stroke can be balanced by another recovered one.
  Check 64-color dark verticals, 128-color digits and maui 2×2
  tone. For macaw, choose the spare color only after excluding
  dots whose incident 2×2 windows already have a good RGB fit.
  Compare to keeping the new directional winner unchanged.
- Inspection of refine_sliced_pixels and diffuse_strips confirms
  each already has two rendered phases. Compare incident steps
  and overlapping RGB sums using those two actual displayed
  colors per pixel. At a fixed position either phase already
  respects the same row or interval, including masked Strips
  writes. Repack and replay the chosen indices with clipped
  Copper changes. Start with Sliced Lores Asterix and Strips
  EHB space3. For HAM, trace each channel to the next overwrite
  before comparing a changed pixel. Recheck both live URLs
  after the wrapper refreshes the comparison sites.

## 2026-12-15 · Tandy RGBI pixels and four-color selection

Start at 986a0616 (encoder 019252f6). The wrapper verified the
previous push and web manifest. Carry forward the two full-frame
HAM6 Strips results from full-strips-abe87528.json. At 320 pixels
with Atkinson and default swaps, fantasy.jpg rose 79.25 → 79.67
and photo.jpg 66.99 → 67.22 S2 from 360bb4af to abe87528.

### Inspection and plan

The native Tandy modes share the direct RGBI branch with CGA
half-blocks. Keep that path unchanged for CGA, exact art and
explicit alternatives to diffusion. First compare directional
diffusion and local stroke selection on the original hardware
palette. At 640 pixels also test shortlisting palettes based on
two-ink mixtures. Check actual banked bytes, with independent
register lookup, against unscaled RGB sources and API previews.

### Development screens

Use digits, Asterix, space3, macaw and maui at all three widths.
Score the full 200-line grid with the starting CLI's --score-vs.
The standard Floyd–Steinberg baseline repeated the prior digit
replay scores of −27.32, −30.22 and −37.09. The native four-ink
test drawing with registers 1, 6, 11 and 15 also replayed exactly.

- Compare 12 alternate scans on the original palette. Vary the
  starting direction, OKLab or opsin brightness and directional
  attenuation of 0, 128 or 512. Set lightness weight to 3, with
  decision gains of 1.4 for color and 0.5 for brightness. Compare
  each full scan and its 1×1, 2×2 and 4×4 changes grouped in 8×8
  tiles. Use the existing shadow overshoot check and frame limits
  on direction-independent errors, neutral cast and RGB. Eleven
  wins and four ties, +0.761 mean S2. Strong-edge MAE fell from
  40.705 to 40.203, but six excess errors rose by up to 0.100.
  At 320, dark digit contrast rose 20.354 → 20.430 against 6.636.
- At 640, rank all 1,820 palettes on the original 64 histogram
  bins. For each bin add its nearest OKLab squared distance to
  three times the best distance when allowing any pair mixed at
  25%, 50% or 75% in sRGB. For the top eight try normal diffusion
  and four variants with either brightness model and attenuation
  0 or 128 before local refinement. All five outputs kept the
  original registers and scores. Drop the extra palette search.
- Reducing chroma transport to 0.25 while raising luma transport
  to 1.25, with unit color decision gain and no tolerance on
  edge loss or excess, won five cases (+0.357 mean). Asterix
  at 640 alone gained 4.81. Despite lower error on all the
  frame measures, that scan lost 23,021 correct directions on
  steps of at least four levels. Of 2,653 such correct dark
  steps 2,565 disappeared or reversed. Reject full-pattern
  replacements. A lower reversal count can hide lost lettering.
- Returning to the first scan parameters, protect against
  overshoot on every source step of four levels or more and
  reject changes increasing a dot's absolute RGB error. Keep
  the stricter frame contrast limits. Thirteen wins and two
  ties, +0.491 mean. At 640 the digit fixture improved by 0.78
  and dark vertical error fell 40.07 → 38.76. Try both local
  checks with the stricter frame limits.

### Retained algorithm

Use the original 16 or four RGBI registers without changing their
order. Generate the 12 scans above with the selected diffusion
kernel, strength and receiving clamp. Only the five regular
diffusion methods qualify. Skip exact art, transparency, zero
strength or clamp, and all CGA modes. Reuse the CGA comparison
of small changes within 8×8 tiles. Start each comparison from
the latest accepted pattern. Check incident steps including
those crossing tile boundaries at both scales. On source steps
of four or more levels keep every correct direction and never
reverse a flat one. Limit increased overshoot below luma 32.
For each phase also try the stricter check in all tones with
individual RGB protection.

Require more than 0.001 S2 gain over the current winner. Check
against the original encode for increases in strong-edge loss,
excess and MAE, all-step error, dark error, one-pixel return,
8×8 tone, RGB and neutral cast. Measure cast by channel spread
of the mean RGB residual in 4×4 blocks whose source pixels each
have channel spread at most four. The new checks precede packing.

### SNES Mode 7 rotation

Inspected snes_io.cpp. Both modes already diffuse in mirrored
tiles, merge to at most 256 entries, rebuild the representatives
and reassign cells. For ordinary diffusion the final neighbor
search updates tile choices and then bytes across all uses of
each tile. An entry can lose its last reference at this stage.

Measured the starting encoder with Floyd–Steinberg on 256×224
Asterix (center) and digits (repeat from the upper left and
clip). Replayed the visible 32×28 cells from the saved tilemaps,
tile bytes and, for indexed, BGR555 palette using
tools/check_snes_decode.py. All four matched native API pixels
exactly. The scores use those replays and the same native inputs.

| Source | Mode | Referenced tiles | S2 | Strong-edge MAE | Dark MAE |
|---|---|---:|---:|---:|---:|
| Asterix | 256 | 256 | 9.64 | 20.93 | 5.65 |
| Asterix | Direct | 256 | 6.69 | 24.62 | 6.96 |
| Digits | 256 | 256 | 70.73 | 3.20 | 3.64 |
| Digits | Direct | 156 | 17.82 | 16.96 | 11.31 |

On indexed digits, 5,867 of the 11,022 dark axial steps spanning
four levels or more rendered flat. Of those, 5,078 lay inside
shared tiles. Dark digit contrast in the original fixture area
measured 2.06 versus 6.64 in the source. Direct got 6.39, but
22.8% reversed.

On Direct digits the packed file contained 100 unused tiles.
Offline, fill these with cells quantized to nearest displayed
channel values, ranked by reduction in summed absolute byte-luma
error. Rewrite one cell per slot and rescore the replay. At
8, 32 and 100 replacements, S2 rose to 18.91, 20.76 and 21.24.
At 32, strong-edge error fell to 15.85, one-pixel return to
6.60 and 8×8 tone error to 2.161 from 2.182. Dark error stayed
flat. All 100 reduced edge error to 14.03 but raised tone error
to 2.212. This diagnostic bypasses the requested dither in the
replaced cells and only one source had spare slots. Keep this
out of production and test restoring the original dithered cells.

### Measured Tandy quality

[51 decoded comparisons](tandy-detail.csv) on native 200-line
screens. Use 13 inputs per width at default Floyd–Steinberg.
Add Atkinson digits, Jarvis space3, Stucki Asterix and Sierra Lite
maui. Save centered RGB crops of the examples. For 640-wide
space3 and ramps double columns with nearest neighbor first.
Repeat detail_fixture.py from the top left and clip. Use the
same lossless PNG for both encodes with --no-scale and for
scoring the raw replays with the baseline CLI's --score-vs.
Kept source and native renders locally in the ignored directory
build/encoding-quality/986a0616-tandy with base and finalbuild
suffixes. Rechecked source pixels, decoded bytes and metrics.

| Width | Wins / ties | S2 | Strong-edge MAE | Dark MAE | One-pixel return |
|---|---:|---:|---:|---:|---:|
| 160 | 17 / 0 | −11.645 → −10.717 | 40.349 → 39.985 | 30.954 → 28.844 | 14.318 → 14.074 |
| 320 | 17 / 0 | −16.369 → −15.495 | 38.951 → 38.542 | 31.059 → 28.850 | 13.847 → 13.620 |
| 640 | 10 / 7 | −49.260 → −48.994 | 42.726 → 42.687 | 21.794 → 20.927 | 11.100 → 11.005 |

- Equal weight per eligible image. Dark means use at least 100
  pairs below 32 (13, 14 and 14 images). Leave cast blank for
  images with no qualifying blocks. The absolute S2 scores remain
  low with these colors. At two decimals 44 improved and seven
  tied, +0.690 mean. Of 36 held out, 31 improved (+0.609 mean).
  At 640, Stucki Asterix changed pixels but tied at −52.30.
  The six other ties kept the same pixels. Macaw at 320 gained
  3.12 and dark MAE fell by 7.47. At 640 macaw tied. On ramps
  at 160 and 320 the gains of 2.39 and 1.39 left the original
  strong-edge overshoot unchanged.
- For source steps of at least 20 levels, mean loss fell
  17.820 → 17.585 and excess 22.856 → 22.820. No increase
  in either, one-pixel return, dark, all-step, seam, 8×8 tone,
  RGB or cast error on any eligible frame. Two 2×2 and three
  4×4 tone errors rose, at most 0.0019 and 0.0101 on chuck29
  at 160. On 3,530,514 steps of at least four levels, correct
  directions rose 1,392,144 → 1,404,386 and reversals fell
  393,901 → 381,895. Independently checked every step. No
  correct direction was lost and no flat step reversed.
  Overshoot increased on 12,497 individual steps, none in
  shadows. On 351,557 dark steps, correct directions rose
  only 98,072 → 98,112 and reversals fell 28,161 → 26,181.
- On the first 224×144 of the 320-wide Floyd–Steinberg fixture,
  digit, horizontal, vertical and checker MAEs fell from 33.65,
  33.47, 37.99 and 41.36 to 33.20, 33.04, 37.60 and 41.28.
  Dark vertical error fell 40.30 → 39.29 and at 640 fell
  40.07 → 38.76. Dark digit reversals fell 7.62% → 7.42% and
  6.90% → 6.52% respectively. Those steps became flat. Correct
  fractions stayed at 32.30% and 32.19%. Mean directed contrast
  rose 20.35 → 20.53 and 21.49 → 21.82 against 6.64. Fewer
  wrong-way strokes can raise this mean even as individual errors
  fall. On native inspection the darkest lettering is still
  obscured by stipple. Changes on space3 and macaw are subtle.

### Export replay and cost

- Independently read the 16 RGBI register bytes and two or four
  8 KiB banks on both sides of all 51 comparisons. Check the
  high nibble first at 160 and 320, alternating low and high
  bitplane bytes MSB first at 640. All register sets matched.
  Compared against native API renders at all widths on Asterix
  with default Floyd–Steinberg and Atkinson at 0.67 strength,
  0.055 clamp. All six matched. The new tandy-indexed-detail
  CTest checks the same raw/API contract on the digit fixtures
  and a native four-ink drawing with nonconsecutive registers.
- All 23 bypass controls matched baseline bytes. At each width
  tested none, Bayer 4×4, opt-checker, Gilbert, zero strength,
  zero clamp and transparent input. Also checked CGA 160×100
  and 160×200. One baseline process was killed as the fresh
  Release build replaced the cached executable. Repeated the
  640-wide controls after the build finished.
- Paired child CPU seconds including CLI startup and raw export.
  Alternate order on the five development sources and chuck29
  for each width. Rechecked all 36 timed exports byte for byte.
  Means rose 0.044 → 0.544, 0.076 → 1.059 and 0.123 → 1.770
  at 160, 320 and 640. Overall 0.081 → 1.124 seconds (13.9×).
  Other builds and tests ran concurrently. The extra diffusion
  and full-frame comparisons are expensive.

### Verification and release scope

- Used the cached 019252f6 Release executable for baseline
  measurements while rebuilding the baseline in a separate
  directory. Built both final native programs with the generated
  Release commands and the new api and indexed_refine objects.
  Checked the experimental API source and its local includes
  byte for byte against the final files. Reconfigured CMake for
  the new test. Ran the generated CTest commands with the two
  final executable paths substituted.
- All 48 selected CTests and all 15 analytical tests passed.
  Export checks covered Tandy and CGA, Thomson TO8, MSX2, GBA,
  regular Amiga including AGA 64–256, Sliced indexed and dual
  playfield, plain and Sliced HAM6/8, HAM6 Best and Strips
  Lores 1–4, dual playfield, EHB and HAM6. These are regression
  checks. No new Amiga quality measurements were needed.
- Smoke coverage on the final CLI and API used the 224×144
  native Asterix crop. The first survey stopped after 11 cases
  when the control script exited. Resumed with the remaining
  survey.py cases through check_api_equiv.py. Verified all 135
  flag lists against the inventory. Every preview matched,
  including Sliced, Strips and the non-Amiga modes.
- GCC 16 compiled indexed_refine.cpp. Compiled both changed
  translation units under the SIMD and scalar Emscripten
  Release configurations. Their combined
  unlinked objects grew by 7,852 and 7,044 bytes respectively.
  The previous SIMD bundle has about 90 KiB free. Keep the size
  allowance and let the release build check the linked binaries.
- No Makena shootout path changed. Verified all 35 README rows
  remain in descending S2 order and all 13 png2amiga rows still
  match shootout.csv. Checked both narrative comparisons against
  the table. Reused all external results and skipped retiming.
- Verified both comparison snapshots from the previous wrapper
  refresh (986a0616 and b2f8f860) against their committed
  manifests, including recalculated asset hashes. The sandbox
  could not connect to 127.0.0.1 on ports 4173 and 4174 and the
  outside-sandbox approval request failed. Live checks remain
  pending. The wrapper runs after handoff and owns the commits,
  both WASM builds, production bundle, smoke tests, manifest
  check, push and refresh of the two comparison sites.

### Next experiments

- For SNES Mode 7 count references across the entire exported
  map after the last reassignment. For unreferenced slots test
  copies of the original per-cell diffusion result, first ranking
  by local step error and 8×8 tone including the neighboring
  seam. Include Direct digits and repeated low-color graphics
  as well as busy images with no spare tiles. For indexed mode
  with no free slots, group the errors at each tile byte across
  every reference. Test changing a shared byte only when the
  affected steps agree on direction. Start with the 5,078 flat
  dark steps inside repeated tiles above.
- In regular Amiga two-color, four-color and Hires 16 compare
  the stricter local RGB and overshoot check with the current
  dot search. For black and white, also try comparing the number
  of correct steps rather than the signed sum alone. Count how
  many reverse-to-flat changes actually recover lettering in a
  nearby row. At 64–256 AGA colors allow the existing choice
  when the stricter selection cannot help. Recheck dark
  verticals, ramps and 2×2 tone before considering acceptance.
- Tandy still leaves most of the dark digits flat. Test moving
  existing dots in a 2×2 group so one reversed pair and one
  flat pair become a correctly directed pair and a flat pair
  without changing the group's ink counts. At 640 shortlist
  four-color sets by the displayed half-tone error of those
  groups. Investigate which frame checks rule out blue in dark
  areas and avoid introducing a cast on the gray fixture.
  For speed, reuse the error sums of unchanged 8×8 tiles and
  update only changed borders, preserving the same winners.
- On indexed Sliced and Strips try comparing the two existing
  patterns with the actual palette active at each position.
  Test Sliced Lores Asterix and EHB Strips space3 first. Replay
  interval boundaries and clipped writes. For HAM6/8 include
  held-channel dependencies through the next overwrite. Recheck
  both local comparison URLs after the wrapper refreshes them.

## 2026-12-15 · Shared strokes in SNES Mode 7

Start at f612a4c4 (encoder afa3460d). The heartbeat recorded a
clean tree and verified the previous push and web assets. Reused
the saved full-strips-abe87528.json results for HAM6 Strips at
320 pixels with Atkinson and default swaps. From 360bb4af to
abe87528, fantasy.jpg rose 79.25 → 79.67 S2 and photo.jpg
66.99 → 67.22. No new HAM measurements in these figures.

### Inspection and plan

The final Mode 7 descent minimizes mostly blurred OKLab error.
A moved byte affects the same position in every cell showing
its tile. Test the unblurred steps in all those cells, including
neighbors across seams. Compare with restoring the original
per-cell diffusion bytes wherever the final map leaves unused
slots. Keep the hardware palette, requested diffusion and tile
count. Measure from saved exports on the native 256×224 grid.

### Development screens

Reused the cached Release CLI for the first exports. Mode 7
has the same encoder and call site as at f612a4c4. The four
Floyd–Steinberg digit and Asterix replays reproduced the last
entry's scores and referenced counts. Tested changes to these
actual bytes without rerunning the expensive merge each time.

- First, sum absolute step error changes across every use of
  the byte, including all incident edges. Add the change in
  absolute RGB error and twice the change in absolute 8×8
  summed luma residual. Protect each correct polarity on steps
  of at least four, forbid a flat step becoming reversed and
  cap added overshoot in shadows. Two sweeps took indexed
  Asterix from 9.64 to 10.37 S2 and strong-edge MAE from
  20.93 to 18.30. Indexed digits dropped 70.73 → 69.55
  and Direct digits 17.82 → 10.64 despite lower edge errors.
  Indexed ramps gained 2.30 but 8×8 tone error rose by 0.647.
  Reject these regressions. Direct ramps lost over 37 S2.
- On digits, tried shadow-only edits, an individual RGB limit,
  per-cell tone limits, and a penalty or a hard limit on aligned
  2×2 luma error. With tile weight three, individual RGB and
  2×2 limits together raised Direct to 18.97 but lowered indexed
  to 70.65. Neither limit alone gave a win on either mode.
  Testing tile weights 0, 1, 2, 5 and 8 with both limits, zero
  gave Direct 19.12. At eight with overshoot capped in all tones,
  indexed rose to 70.78. That variant recovered 80 correctly
  directed steps on indexed digits, 24 in shadows. Most dark
  digits still have too little contrast.

### Specializing unused tiles

Retested the spare-slot idea with the same packed inputs. Instead
of overwriting a whole pattern with a different dither, copy the
current tile unchanged, then let the normal stroke checks specialize
the copy. Count references over all 16,384 map bytes, including
the off-screen backdrop. Rank visible cells by absolute luma error
plus absolute step errors on all four sides of each pixel. Break
ties in raster order. Use unreferenced slots in increasing order
and keep at least one reference to each existing tile. Replaying
these copies before specialization gave identical pixels.

Direct Color development S2 with 2×2 and RGB limits, zero tile
weight, best of two sweeps. These are trial scores before the
frame checks. Asterix had no spare tiles.

| Input | Free slots | Starting S2 | Shared only | With copies |
|---|---:|---:|---:|---:|
| digits | 100 | 17.82 | 19.12 | 23.07 |
| macaw | 11 | 7.52 | 7.22 | 8.68 |
| maui | 10 | 1.77 | 1.79 | 2.23 |
| space3 | 52 | −26.96 | −27.22 | −22.94 |

### Retained search

Only run for positive strength and clamp with Floyd–Steinberg,
Atkinson, Jarvis, Stucki or Sierra Lite after the existing tile
descent. Use the same alternatives as that search, the same
packed length and the same BGR555 or Direct Color table. Skip
partial tiles. Try the three variants above from the original
pixels, using up to two sweeps of each. Require a gain above
0.001 S2 over the current winner and no increase versus the
starting frame in strong-edge error, loss, excess, all-step
error, dark error, one-pixel return, 8×8 tone or RGB error.
Commit tile bytes and map together only for a winning frame.

### A separate palette trial

Code inspection showed that the eight nearest palette indices
can include repeated BGR555 values after palette retraining.
Counted unique used colors in six Floyd–Steinberg exports.
Digits used 151, Asterix 193, space3 197, macaw 204, maui 206
and ramps 50. Offline, fill registers absent from all stored
tile bytes with the most frequent missing BGR555 source colors,
in descending frequency then increasing code order. Ramps had
no missing source codes. Verified that the initial replay was
identical before rebuilding the neighbor lists.

Replayed the three local searches on these saved indexed frames
with and without the replacement table. Using the printed trial
metrics to screen the sweeps, Asterix rose 10.37 → 10.52, digits
70.78 → 70.81 and space3 6.22 → 6.37. Macaw fell 29.22 → 29.19
and maui 14.57 → 14.55. On Asterix the gain also cost 0.061
in strong-edge loss and increased dark error. Reject unconditional
replacement. These are research estimates from reconstructed
palette values and a separate build of the search. Use the
actual final binary exports below for release comparisons.

### Detail fixture

Native inspection shows fewer gaps in the middle and lower
bands of Direct digits, with conspicuous colored dots still
present in the shadows. The dark checker got slightly worse,
11.404 → 11.446 MAE. Dark digit contrast rose 6.392 → 6.543
against 6.636 in the source. Reversed dark digit steps fell
from 22.84% to 21.42%. In indexed mode dark digit contrast
remained at 2.055 and 55.54% of dark digit steps still rendered
flat. Bright vertical hairline error fell 2.379 → 2.219 and
checker error 2.919 → 2.805. Across the entire indexed fixture,
5,843 of the 11,022 dark steps of at least four levels remain
flat, down from 5,867.

### Regression checks and release scope

- Built f612a4c4 Release objects and linked the CLI and API with
  the two changed translation units using the generated Release
  commands and cached third-party libraries. Compared the trial
  sources with the final files (one blank line removed). Only
  the Mode 7 encoder calls the new function. Shared dispatch,
  Amiga encoders and web option handling are unchanged.
- New snes-mode7-detail CTest verifies exported frame bounds,
  references, off-screen cells and palette, checks exact equality
  with native API pixels and measures S2 and fixture regions.
  An initial trial assertion used 5.9 for Direct one-pixel return,
  estimated from an unnormalized sum. The measured per-pair value
  was 5.998 versus 7.058 before. Set the regression limit to 6.4,
  require S2 above the shared-only trial and check reference use.
  The final standalone rerun passed. All 15 analytical tests passed.
- On a 24×16 patch of the digit target repeated to native size,
  11 bypass controls matched baseline export bytes. Checked
  none, Bayer 4×4, Gilbert, zero strength and zero clamp for
  both modes plus indexed opt-checker. Direct rejects opt-checker
  in both builds as it has no programmable palette.
- SIMD and scalar Emscripten Release compilation of both changed
  units passed. Combined unlinked object growth was 30,120 and
  30,048 bytes respectively. The previous SIMD release has about
  85 KiB spare. Keep the existing allowance pending the wrapper's
  final link and size checks.
- No changed Makena paths. Checked all 35 README rows in descending
  S2 order, all 13 png2amiga rows against shootout.csv and both
  pngquant comparisons in the text. Kept all external results and
  skipped duplicate timing.
- Verified current and previous local snapshots f612a4c4 and
  986a0616 against their committed manifests, recalculating asset
  hashes. Both loopback HTTP requests on ports 4173 and 4174
  failed in the sandbox. The outside-sandbox approval request
  failed, so live checks remain pending. The wrapper owns both
  commits, both WASM builds, the production bundle, smoke and
  manifest checks, push and comparison refresh after handoff.
- All 28 selected CTests passed including the corrected rerun.
  Smoke coverage used the two affected survey modes through
  check_api_equiv on the final native CLI and API. No new full
  inventory run because shared mode dispatch did not change.
  Hardware replay covered both SNES variants, regular Amiga
  including 64–256 AGA, dual playfield, Sliced and plain HAM6/8,
  HAM6 Best and Strips Lores 1–4, EHB, HAM6 and dual playfield.
  Also checked exact-depth Sliced zones. These checks establish
  correctness separately from the new SNES quality measurements.

### Decoded comparisons

[Mode 7 results](mode7-detail.csv) use center crops of the
examples at 256×224 with no scaling. For space3 and ramps take
the centered 256 columns and repeat the top 24 rows at the
bottom. Tile detail_fixture.fixture() from the upper left and
clip to 256×224 for digits. Use the CLI defaults for each named
kernel without other tuning. Replay every .bin and, for indexed,
its .pal with tools/check_snes_decode.py. Score these pixels
against the same prepared RGB PNGs with --score-vs and details.py.
Kept source and both decoded PNGs locally for native review.

Reused the unchanged SNES path in the cached build for ten
Floyd–Steinberg baselines. Both digit exports matched the fresh
f612a4c4 build byte for byte. Use the fresh baseline for those
two pairs and all eight additional kernel comparisons. Each
seconds value measures child CPU time for a single CLI export,
including startup. Other tests and compilation ran concurrently.

| Mode | Wins / ties | Mean S2 | Strong-edge MAE | Dark MAE | One-pixel return |
|---|---:|---:|---:|---:|---:|
| Indexed | 9 / 1 | 30.226 → 30.681 | 10.948 → 9.961 | 4.797 → 4.555 | 2.304 → 1.928 |
| Direct | 8 / 2 | 6.296 → 7.709 | 19.372 → 17.950 | 8.503 → 8.229 | 5.458 → 5.037 |

- Mean gain across 20 pairs was 0.934 S2. Ten of 12
  Floyd–Steinberg pairs improved. Seven of eight improved with
  other kernels (brick Atkinson, photo Sierra Lite, chuck29
  Jarvis and digits Stucki). No S2 losses. Both ramps outputs
  and Direct photo were byte-identical. Strong-edge loss fell
  11.596 → 10.775 and excess 3.564 → 3.180. Every win reduced
  both, one-pixel return, aligned 2×2, 4×4 and 8×8 tone errors
  and error at four-pixel boundaries. Exclude brick from dark
  means because it has no dark pairs. Maui has just one.
- Rechecked every decoded PNG, score and metric against the
  corresponding source and export. No palette or length changes.
  Each changed map byte references a previously unused slot.
  No prior tile lost all references. Direct digits now use all
  256 slots with Floyd–Steinberg (156 before) and Stucki (158
  before), gaining 5.27 and 2.27 S2 respectively. Direct space3
  still scores −22.91 despite gaining 4.05.
- Of axial steps of four or more source levels, 17,506 recovered
  the right polarity, including 1,002 in shadows. None lost a
  correct polarity or changed from flat to reversed. Flat shadow
  counts still rose by one and two on indexed and Direct chuck29
  and by eight on Direct macaw. Reversed steps can become flat.
  Stucki Direct dark digit contrast already exceeded the source
  and rose 8.417 → 8.466 as fewer strokes reversed.
- Mean CPU time for the ten fresh pairs rose 8.987 → 9.218 s
  (+2.6%). Across all pairs it fell 8.788 → 8.583 s, including
  the cached baselines taken during heavy compilation. Use the
  fresh pairs for cost estimates. No speedup claim.

### Next experiments

- Return to regular Amiga two and four colors and Hires 16.
  Try the aligned 2×2 tone veto on swaps across a box boundary.
  For swaps inside the same box test all overlapping 2×2 sums
  touching just one changed pixel. Preserve each correct step
  and count reversals becoming flat separately. Compare the
  dark checker and Stucki digits with the current search.
- In indexed Mode 7, compare eight distinct displayed colors
  with the existing eight nearest registers. Then add the
  histogram refill as an independent candidate. Check dark
  polarity against the existing winner, especially on Asterix.
  Try splitting by recoverable error after direction checks
  instead of total error on Direct photo.
- Inspection of refine_sliced_pixels confirms that the second
  preview for non-EHB uses render_copper_capped. Try selecting
  between the two actual displayed colors using 2×2 sums across
  rows. Repack and replay both fields. In diffuse_strips compare
  the two existing masked choices at each position, including
  both members of any excluded EHB pair. Start with Sliced
  Lores Asterix and Strips EHB space3. For HAM6/8 account for
  changes through each channel's next overwrite. Recheck both
  live comparison URLs after the wrapper refresh.

## 2026-12-15 · Overlapping tone windows in regular Amiga diffusion

Start at 138118da (encoder 1d0e1a7c). Prior web build and push
finished. Reuse the saved HAM6 Strips measurements from
full-strips-abe87528.json. At width 320 with Atkinson and default
swaps, fantasy.jpg rose 79.25 → 79.67 S2 and photo.jpg rose
66.99 → 67.22 from 360bb4af to abe87528.

### Inspection and plan

The regular monochrome search ends after exchanges scored on
squared box residuals. Four through sixteen colors also have
a final pass checking individual strokes and aligned 2×2 tone.
When dots move inside one aligned box, that box cannot distinguish
their placements. Compare the sum of absolute tone errors over
all overlapping 2×2 windows touching either dot. Keep shared
windows unchanged and test aligned boxes separately. Start from
the shipped pattern and retain the same inks in each 8×8 tile.

### Development trials

Use the digit fixture and 224×144 center crops of Asterix,
space3 and ramps with Floyd–Steinberg (FS). Repeat all but
ramps with Atkinson at one plane, Sierra Lite at two, Stucki
at three and Jarvis at four. Use Hires for four-plane FS
and Lores elsewhere. Reuse the decoded winners and CLI scores
in dot-exchange-detail.csv and stroke-tone-detail.csv, checking
the saved ILBM replay, source and metrics. Later changes to
regular AGA above 32 colors, Tandy, Thomson and Mode 7 left
these encodes alone. Test Release CLI variants on those sources.

- Require a strict drop in summed incident step error, no
  increase in any step error at source contrast ≥4 and no
  increase in absolute tone error summed over all overlapping
  2×2 windows. Keep the aligned test as well. Horizontal,
  vertical and combined nearest-neighbor sweeps changed just
  eight dots on Jarvis space3, 42.08 → 42.09 S2. All other
  27 decoded patterns were identical.
- Try both diagonals, horizontal and vertical, each at offsets
  1, 2 and 3 within 8×8 tiles. Nine patterns changed and four
  improved at two decimals, +0.0021 mean. Hires space3 rose
  46.75 → 46.78 while strong-edge error fell 12.350 → 12.338.
  Of 26 recovered axial directions at source steps of at least
  four, 24 were flat and two reversed. Another 21 reversals
  went flat. No correct step lost its direction. Only one dark
  direction recovered. All nine changed frames improved aligned
  2×2 tone, but four regressed on 4×4, by up to 0.0219. Test
  all pairs inside 4×4 tiles to keep those means exact.
- All eligible pairs inside aligned 4×4 tiles, then horizontal
  and vertical pairs separately, up to two sweeps per group.
  Twelve changed patterns, six rounded wins, +0.0046 mean on
  28. All 4×4 means unchanged. Of 57 newly correct directions
  nine were dark. Another 34 reversed steps became flat. No
  individual step of at least four lost accuracy. Atkinson
  one-plane vertical error fell 110.912 → 110.702 and checker
  error fell 116.305 → 116.190. The weak dark lines on black
  still have no white dots to move.
- For depths 2–4 also try the 12 AGA directional scans. In
  isolation, taking one dot at a time with the overlapping
  guard gave three wins in 21 and +0.0233 mean. Eight-color
  ramps alone supplied 0.47 of the 0.49 total gain. No
  increase on any measured stroke of four or more, but all
  59 removed reversals became flat. No new correct directions.
- Take groups of dots from those scans using the AGA nested
  patch search instead. Also +0.0233 mean but 15 wins,
  536 newly correct directions, 139 reversals made flat and
  541 steps with greater absolute error. Strong-edge MAE fell
  0.100 on average. On Sierra Lite four-color digits, loss
  fell 21.898 → 21.755 but excess rose 23.276 → 23.416. Test
  the stricter local RGB and overshoot rule used on Tandy.
- Using only the stricter patch rule at depths 2–4 yielded
  12/21 wins and +0.0095 S2 mean. No frame increased excess,
  but only one four-color score improved. Standalone Hires
  Asterix now gained 0.01, a tie with the other patch rule.
- Taking directional single dots and then running the same
  scans again for patches, plus varying monochrome feedback,
  gave 16/28 wins and +0.0379 mean. Sierra Lite still gained
  too much excess. Try 4×4 exchanges first, then take singles
  and strict patches from each scan together. 18/28 wins,
  +0.0339 mean, but only 62 newly correct directions versus
  525 in the preceding trial. Retain both patch rules as
  candidates with a whole-frame contrast check.

### Retained search

- Only regular Amiga indexed diffusion with two through sixteen
  colors gets the additional search. Both CLI and API use
  refine_regular. Preserve the previous winner and its palette.
  Try all pairs within each 4×4 tile as above. Skip the outer
  pixel margin. Score up to two passes per group. Each accepted
  swap preserves ink counts and 4×4 tone, including partial
  tiles. Each overlapping 2×2 sum is evaluated against the
  current dots. Windows containing both dots cancel exactly.
  The guard is on total absolute error, so some windows can
  still get worse. Keep all previous stroke and RGB checks.
- Next diffuse using the requested kernel, clamp, strength
  multiplier and serpentine setting. Try both starting phases.
  Black and white try luma gains of 0.85 and 1, a midpoint
  picker with decision feedback of 0.25, 0.75 or 1.4, edge
  attenuation 512 and the existing 1.5 detail and 0.15 phase
  offsets. The offset affects only the decision. At four to
  sixteen colors reuse the AGA directional scans with separate
  lightness feedback. Evaluate single replacements on 2×2 and
  4×4 squared residuals with the new 2×2 guard. Singles must
  also preserve or improve the affected 8×8 mean error.
- Reuse each scan for 1×1, 2×2 and 4×4 patches checked together
  inside 8×8 tiles. At four through sixteen colors try strict
  RGB and overshoot protection first. Then on all four depths
  protect shadow overshoot and step direction. Neither patch
  rule can flatten or reverse a correct axial step of at least
  four levels or reverse a flat one. Patch changes can alter
  tile means. Use compare_patches for both stages of patch
  selection, including the existing nested searches.
- Require more than 0.001 S2 improvement per accepted frame.
  Recheck strong-edge, dark, all-step, one-pixel return and
  8×8 tone errors against the start of each search. On the
  directional scans limit mean loss and excess increases to
  0.1 byte each relative to the exchange winner. Reject a
  frame if RGB error increases against the current pattern.
  No new palette or exported format, no new web settings.

### Checks and scope

- The 15 analytical metrics tests passed. The 16 byte controls
  on a 96×59 partial fixture matched the baseline IFF exactly.
  Checked four planes with none, Bayer 4×4, opt-checker, Gilbert,
  zero clamp, zero strength, reserved slots, supplied palette and
  Sliced. Also checked 32-color Lores, AGA 64/128/256, HAM6,
  HAM8 and EHB. For AGA Hires, Lores interlace and Hires
  interlace, replayed ILBM against the native API with explicit
  lock, pin, Atkinson, strength 0.67 and clamp 0.055.
- Both SIMD and scalar Emscripten Release compiles passed for
  indexed_refine.cpp. Unlinked objects grew 9,396 and 10,684
  bytes. The previous SIMD binary has 74,204 bytes of room at
  3.6 MiB. Leave the allowance alone pending the release link.
- No affected Makena paths. The table starts at five planes
  for ordinary indexed and has no small-palette row. Checked
  all 35 rows for S2 order, all 13 png2amiga entries against
  shootout.csv, all 22 external rows and both pngquant text
  comparisons. No new shootout or duplicate export timings.
- Recomputed the hashes for both comparison snapshots at
  138118da and f612a4c4. Both match the committed manifests.
  HTTP to ports 4173 and 4174 was blocked in the sandbox and
  the approval request failed. The wrapper builds, checks and
  publishes the production bundles and refreshes the local
  comparisons after this handoff. Live URL checks after the
  refresh are pending.

### Measured quality and exported hardware replay

[48 native pairs](window-detail.csv) include the 28 development
cases. Add chuck29, grungy, fantasy and shooter with FS at each
depth and chuck29 with the other four kernels. For each source
check RGB against the generated fixture or opaque center crop
and use the identical 224×144 PNG without scaling. Decode the
new CLI ILBM with check_amiga_export_replay.py, comparing every
pixel to api_pipeline_smoke with matching dimensions and tuning.
Also replay the saved baselines and check CMAP equality across
builds. All 48 pairs matched. Score the replay-verified native
pixels with --score-vs and details.py. Kept the sources, both
native PNGs and exports locally under the ignored
build/encoding-quality/138118da-boxes directory.

Means below are changes, including ties. S2 is higher-is-better.
The other columns are byte luma errors. Edge measures axial
steps of at least 20 levels. Return measures movement back toward
the opposite side on a nearly flat flank and can include dither
noise. Dark means include only the 36 crops with at least 100
pairs under 32. Tone errors use complete aligned boxes.

| Planes | S2 wins / cases | ΔS2 | Edge | Loss | Excess | Dark | Return | Tone 2×2 | Tone 4×4 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 4 / 12 | +0.0158 | −0.0067 | −0.0091 | +0.0024 | −0.0341 | −0.0163 | −0.0638 | −0.0007 |
| 2 | 9 / 12 | +0.0358 | −0.0092 | −0.0261 | +0.0169 | −0.0790 | −0.0365 | −0.0085 | −0.0002 |
| 3 | 12 / 12 | +0.1075 | −0.1735 | −0.1725 | −0.0009 | −0.0408 | −0.0297 | −0.0075 | −0.0069 |
| 4 | 11 / 12 | +0.0642 | −0.0303 | −0.0123 | −0.0180 | −0.0267 | −0.0363 | −0.0038 | −0.0028 |
| All | 36 / 48 | +0.0558 | −0.0549 | −0.0550 | +0.0001 | −0.0452 | −0.0297 | −0.0209 | −0.0027 |

- No rounded S2 loss. 40 patterns changed. The 20 additional
  pairs gave 16 wins, +0.0765 mean. Across all 44 non-ramps
  crops the gain was 0.0436. Strong-edge error fell on 34 and
  return fell on 31, neither increased. No increase in dark
  error, all-step error, RGB MAE or aligned 8×8 MAE. Loss rose
  on three crops, at most 0.011 on Hires grungy. Excess rose
  on 15, at most 0.065 on FS four-color space3. 2×2 and 4×4
  errors rose on seven and ten images respectively, by less
  than 0.009 each.
- Among steps of at least four, 2,334 gained correct polarity.
  Of these, 2,060 were flat and 274 reversed. Another 640
  reversals became flat. No correct step lost its direction and
  no flat step reversed. Absolute error improved on 4,547 and
  worsened on 2,466. In shadows 26 flat steps became correct
  and 18 reversed steps went flat. Two previously correct
  dark steps lost some contrast, both horizontal on Stucki
  eight-color Asterix. Starting at (177,19) and (56,33) the
  source steps were 26.236 and 23.856. Both went from 20.614
  to 17.000. These are the only two dark steps of at least
  four with greater absolute error.
- FS eight-color ramps improved 0.74 → 1.32 S2 with contrast
  loss 18.736 → 16.906, excess and return still zero and dark
  MAE 3.602 → 3.368. FS eight-color digits improved 13.345 →
  13.303 and horizontal lines 12.549 → 12.414, but checker
  error rose 15.672 → 15.696. On Stucki the checker improved
  16.196 → 16.149 while dark digit error rose 6.160 → 6.161.
  The two native Stucki images look very similar. Dark rows
  are still hard to read. Sierra Lite four-color digits kept
  the old pixels. Hires digits improved 6.034 → 6.011 and
  dark checker error fell 6.463 → 6.417.
- The largest adverse change was monochrome grungy. All-step
  error improved 177.86 → 176.76 but error across 4×4 boundaries
  rose 130.08 → 132.12. Horizontal steps crossing those boundaries
  got 3.79 levels worse while all three other horizontal phases
  improved. Vertical runs of at least eight identical pixels
  increased from 80 to 90. There were no dark pairs. Retain
  the measured improvements but follow up on this periodicity.

### Full frames, runtime and builds

[20 full frames](window.csv) use CLI defaults at the indicated
mode and depth. Reuse the final scores for the same targets in
stroke-tone.csv and the first four in dot-exchange.csv. All
four Hires 16-color scores rose, +0.110 mean. Prior ties 0069
and 0543 improved 23.28 → 23.37 and 26.87 → 27.00. Eight of
eight Lores eight-color scores rose, +0.0838 mean. Three of four
four-color frames improved, +0.0175 mean. All four monochrome
scores tied to two decimals. Only 0069 changed pixels among
those four. Overall 15 wins, five ties and +0.059 mean. These
are CLI S2 scores, separate from the native hardware replay.

Timed the eight fixture configurations with alternating baseline
and candidate order, one CLI preview each. Rechecked the native
pixels against the earlier results for both builds. Mean child
CPU time including startup rose 1.257 → 1.729 seconds (+37.6%).
At 1–4 planes the increases were 42%, 41%, 35% and 36%. Other
compilation and tests ran concurrently. No WASM timing claim.
Quality is the priority. The new pass adds at most six swap
sweeps and twelve diffusion scans. Reusing the same phase for
individual dots and both patch rules avoids recomputing it.

The crop and full-frame trial CLI used cached Release objects
with current snes_io.cpp and indexed_refine.cpp. Compared with
the fresh build. The other CLI objects were identical except
for the embedded build number in main and cheader. Linked a
current-version CLI and API with the new object. Both executable
text sections matched the final CMake Release rebuild. Extended
check_channels.py on existing inputs to catch the old one-plane
ramp and Atkinson pattern, check the Sierra Lite excess limit,
eight-color strokes and ramps, and Hires dark checker and lines.

### Inventory and next experiments

- All 39 selected CTests passed, including the expanded
  indexed-channel-detail test. CLI/API smoke included palette
  fitting, interlace, reserves, Sliced Lores Atkinson and Hires.
  Hardware replay included ordinary OCS and AGA 64–256, dual
  playfield, Sliced indexed and dual playfield, plain and Sliced
  HAM6/8, HAM6 Best, Strips Lores 1–4, EHB, HAM6 and dual
  playfield. Also checked exact-depth Sliced zones, Tandy,
  MSX2, Thomson, CGA 320 and GBA. No new quality claims for
  those controls. Reviewed the 135 survey cases. Shared mode
  dispatch did not change, so kept the previous full smoke
  inventory and tested the affected paths directly.
- Next rotate to Genesis H32/H40 and both shadow modes.
  Inspection of genesis.cpp and the API shows clustering on
  BGR333-snapped pixels followed by diffuse_cells_mirrored on
  the actual source, excluding index zero. Keep all four lines
  fixed. Run that same kernel with each candidate line and
  shadow state. Score decoded 8×8 blocks with their neighboring
  steps before flip deduplication. Test grouping identical input
  tiles so extra patterns stay within VRAM. Replay 4bpp tiles,
  palette lines, flips and priority from the big-endian map.
  Compare with changing the least-used nonzero color on the
  worst line and redithering just its tiles.
- On regular monochrome grungy try four offsets of the 4×4
  grid and bound the worst of four boundary phases, checking
  runs of eight. For low-depth color try rejecting further
  attenuation of already weak dark steps before 8×8 acceptance.
  Start with the two Stucki Asterix coordinates above. Use a
  second candidate protecting all 2×2 means in the nested
  phase. Compare with the new Hires and 8-color winners.
- Inspected refine_sliced_pixels and diffuse_strips again.
  Both still choose one whole pattern. Mix displayed colors
  at the same positions using the new overlapping test on
  Sliced Lores Asterix and EHB Strips space3. Take colors from
  the capped preview for non-EHB Sliced, preserve the masked
  writes in Strips and replay before comparing. For HAM6/8
  include the span to the next overwrite of each held channel.
  Recheck both local comparison URLs after the wrapper refresh.

## 2026-12-15 · Dithered palette lines on Genesis

Start from 22c96f68 (encoder 90ff1f9f). The previous wrapper
finished its web manifest check and verified the push. Carry
forward the saved full-strips-abe87528.json comparison. HAM6
Strips at width 320, Atkinson and default swaps improved
fantasy.jpg 79.25 → 79.67 S2 and photo.jpg 66.99 → 67.22
from 360bb4af to abe87528.

### Inspection and plan

The four Genesis entries in the 135-case survey share a picker.
It clusters BGR333-snapped tiles, tests shadow on just the
assigned line against the snapped target, then runs mirrored
diffusion on the original. An earlier nearest-color reassignment
and palette rebuild lost up to 2.3 dB on lovers and fantasy
according to genesis.cpp. Freeze the four lines instead. Test
all four or eight actual displayed patterns per source tile,
including the default opt-checker. Compare internal stroke
and tone errors with and without steps crossing tile borders.
Check repeated tiles, priority, flips and decoded color against
the exported data before drawing conclusions from the preview.

### Baseline replay

- Use the previous pass's final Release binary. Only generated
  assets changed after its encoder commit. Crop examples to
  the center 256×224 (H32) or 320×224 (H40) in RGB, save as
  PNG, request no scaling. Repeat detail_fixture.py twice in
  each direction and take the top left at the same dimensions.
  Keep the original 224×144 region for individual strokes.
- Parse the big-endian map and 64 CRAM words after the 32-byte
  patterns, reversing flips before looking up the line. Check
  nonzero nibbles, address range, CRAM padding and priority.
  An early decoder rounding half of 255 to BGR333 level 4
  disagreed with the native preview on saturated shadow pixels
  (146 vs 109). Use the three-bit right shift for every level.
- The first API comparison on explicit Floyd–Steinberg (FS)
  exercised opt-checker instead. Found an issue in the native
  smoke driver. It inferred omission by comparing the method
  string with the FS default. Track presence of --dither as
  the CLI does. Only the Genesis test override consults this
  flag. No change to CLI defaults, web settings or dispatch.
- The last wrapper's comparison sites point to 22c96f68 and
  138118da. Verified both extracted asset trees against their
  committed manifests (94d8c8b36ac6 and 2d613c1dbb7c asset
  hash prefixes). HTTP to 127.0.0.1 ports 4173 and 4174 was
  unavailable and the sandbox denied the retry. The current
  pass's release and preview update occur after handoff.

### Development trials

Start each map at the clustered choice. Cycle through the
remaining palette lines and, if available, their shadow views.
Exclude index zero. Compare the actual resulting 8×8 patterns
with the unsnapped source. For each rule keep the original
frame unless S2 rises by more than 0.001. The figures below
include ties at CLI precision.

- Sum squared RGB and luma residuals plus squared differences
  of luma residuals along both axes, all in sRGB. Add four
  times the squared luma error of every overlapping 2×2 mean
  within the tile. Six wins in 54 cases, +0.365 mean, five on
  Asterix alone. H40 FS improved 38.78 → 44.15. The no-dither
  shadow digits gained 4.19 but dark step error rose 4.23 →
  4.82. Check the dark stroke groups before accepting that case.
- Include the neighboring pixel of the original rendering for
  every step crossing a tile edge. On 18 H32 and H40 Shadow
  cases (digits, Asterix, lovers, fantasy and photo with
  opt-checker, the first two and photo with FS, plus H32
  Atkinson digits and H40 Shadow Sierra Lite digits) both
  rules won three times. Mean gain fell from 0.401 to 0.396.
  Average improvement in 8×8 boundary step error increased from
  0.249 to 0.267. Leave the neighbor term out. It can assign
  identical source tiles differently.
- Instead of the 2×2 luma term, average linear RGB over each
  2×2, convert back to sRGB and give squared differences in
  those colors weight 12. On the same set plus grungy for the
  four mode and method combinations, six of 22 improved, mean
  +0.728. Fantasy H32 gained 6.03. A third rule requires
  strict improvement in both detail (the sum before the 2×2
  term) and linear-average color relative to the running
  winner. It improved 14 of 22, averaging +0.912. On H32 FS
  photo gained 1.74 and strong-edge error fell 17.60 → 16.88.
  Retain all three tile-local rules as they use the same
  dithered tiles. Compare their frames on a shared S2 reference.

### Combined native quality and hardware replay

[54 paired native screens](genesis-detail.csv) at 224 lines
use the exact inputs above. The baseline and candidate rows
include the tile count after flip dedup and the mean absolute
luma step error across eight-pixel boundaries (seam8). Other
metrics follow details.py. Replayed all 108 exports, recomputed
the detail metrics and checked all 128 CRAM bytes against the
baseline in each pair. S2 is the whole-screen CLI score. Kept
the sources, exports and native RGB replays locally under the
ignored build/encoding-quality/22c96f68-genesis directory.

| Mode | opt-checker wins / 8 | Mean ΔS2 | FS wins / 3 | Mean ΔS2 |
| --- | ---: | ---: | ---: | ---: |
| H32 | 5 | 1.618 | 2 | 0.703 |
| H40 | 4 | 0.848 | 2 | 1.897 |
| H32 Shadow | 4 | 1.799 | 2 | 0.627 |
| H40 Shadow | 3 | 1.010 | 3 | 1.993 |

- With Atkinson, Sierra Lite, Stucki, Jarvis and none included,
  32 wins, 22 ties and no losses at two decimals. Mean S2
  35.880 → 37.067 (+1.188). Each screen has equal weight.
  Strong-edge step error fell on 24 and rose on eight, averaging
  15.632 → 15.423. Loss 8.817 → 8.680, excess 6.815 → 6.744
  and flat-side return 6.192 → 5.948. Mean seam8 fell from
  13.600 to 13.361. Aligned 2×2 tone improved on 32, tied on
  22. Dark step error over 45 screens with eligible pairs fell
  16.044 → 15.685, with six regressions.
- At native size H40 Shadow FS Asterix shows less speckling
  in the dark collar. S2 improved 38.99 → 44.36, edge error
  16.665 → 15.357, return 4.576 → 3.844 and dark error
  8.163 → 6.235. H32 Shadow opt-checker fantasy gained the
  most S2 (35.18 → 44.31). Fewer abrupt color changes show
  around the beard and robe, but the checker pattern is still
  evident and dark error rose 17.423 → 17.982. On grungy the
  four extra kernels all gained S2 but strong-edge error rose
  by 0.008 to 0.194, worst on Sierra Lite. H32 opt-checker
  chuck29 gained 4.46 with 0.445 more excess contrast.
- H32 opt-checker digits improved 28.49 → 28.59. Digit,
  horizontal and checker errors fell from 15.398, 14.426 and
  8.719 to 15.371, 14.411 and 8.560. Vertical error rose
  11.773 → 11.779 and strong-edge error rose by 0.029. Dark
  rows look virtually unchanged. The dark checker still
  reverses all measured steps of four or more in this phase.
  H40 Shadow FS moved 44.64 → 44.68. Digits improved 12.339
  → 12.311 and both hairline directions improved, but checker
  error rose 9.267 → 9.294.
- Kept the no-dither gain on H32 Shadow digits. Previously
  almost blank strokes are more visible, with a red cast.
  Correctly directed dark digit steps rose from 8.74% to
  42.23% and verticals from zero to 62.93%. Dark digit
  reversals rose from zero to 0.67%. Contrast is too high
  on several restored strokes. This is also the one screen
  with more tiles, 343 → 395 (+1,664 bytes). Twelve screens
  used fewer tiles. Mean count 840.09 → 837.28. Selection
  bypasses maps over 2,048 cells so large freeform exports
  relying on pattern reuse to fit 11 bits stay on their old
  path. No change to the packer or map layout.

### Full frames and runtime

Use CLI defaults on the original examples, including fitting
to the target screen and the automatic Genesis checker. These
are full-image preview S2 scores, separate from exported
native replay. In 24 comparisons, 21 wins and three ties,
mean +2.519. Photo remains low even after a large gain.

| Source | H32 | H40 | H32 Shadow | H40 Shadow |
| --- | ---: | ---: | ---: | ---: |
| fantasy.png | 41.07 → 43.37 | 40.75 → 44.17 | 38.87 → 44.79 | 39.61 → 44.30 |
| lovers.jpg | 38.70 → 39.69 | 32.13 → 34.27 | 37.44 → 39.76 | 31.70 → 32.60 |
| photo.jpg | 6.87 → 7.34 | 1.20 → 8.87 | 6.85 → 7.33 | 1.17 → 8.75 |
| chuck29.png | 35.30 → 35.88 | 29.82 → 29.82 | 34.90 → 34.90 | 31.16 → 31.16 |
| asterix.png | 45.13 → 48.71 | 47.54 → 50.73 | 44.75 → 48.78 | 47.68 → 50.84 |
| macaw.jpg | 35.89 → 37.02 | 28.59 → 31.54 | 34.23 → 35.43 | 28.26 → 30.02 |

Timed one additional binary export per build and mode on
the repeated chart with alternating order. Checked the bytes
against the previous run. Mean child CPU seconds including
startup rose 0.547 → 0.790 (1.44×) for opt-checker and
0.576 → 1.995 (3.46×) for FS. H40 Shadow FS took 2.661
seconds. Other builds and tests ran concurrently. No web
timing claim. Checker and none can skip the reflected copies
during the search because they have no feedback and the
even tile origin preserves phase. Diffusion uses the mirrored
driver on every line. All winners go through that driver for
final indices and quantization error.

### Verification and next experiments

- Native Release CLI and API benchmarks linked the changed
  objects against cached Release objects. The executable text
  of both matched the final fresh CMake builds. Both sets of
  54 CLI binary replays matched the native API pixel for pixel
  with the corrected smoke driver. Re-scoring those PNGs
  against the same source agreed within 0.01 S2. This checks
  the exported display model, not an analog display or emulator.
  The new genesis-palette-detail CTest exercises repeated
  lettering and FS Asterix in shadow mode. It passed, as did
  all 15 independent detail metric tests.
- Seven controls preserved baseline bytes. Bayer 4×4,
  opt-line, FS with zero clamp, Atkinson and opt-checker with
  zero strength, an alpha input with Atkinson and a solid
  2,112-cell no-dither map. A 209×135 CLI input was centered
  in 256×224 before encoding so it changed legitimately.
  It did not exercise the partial-tile bypass.
- Another 35 CTests passed. Smoke included Genesis raw,
  header, no-output and default CLI/API, plus Sliced Lores
  Atkinson. Export checks included plain OCS, AGA 64–256,
  Sliced OCS, AGA and dual playfield, plain and Sliced HAM6
  and HAM8, Strips Lores 1–4, dual playfield, HAM6 and EHB,
  exact depth zones, Mode 7, Master System and Game Gear.
  No new quality measurements for these controls. Both
  shadow defaults from survey.py also matched CLI/API at
  native size. No shared dispatch change, so kept the last
  full 135-case survey. No Makena paths changed. Matched
  all 13 local rows against shootout.csv and checked the
  35-row descending order and 32/256-color narrative without
  rerunning any encodes. WASM and production checks follow
  in the release wrapper.
- Next return to regular Amiga diffusion. In compare_patches
  the final acceptance still uses aligned 8×8 regions. Try
  the conservative joint detail and linear-average test above
  on two offset grids. On monochrome grungy check all four
  4×4 boundary phases and runs of eight. On regular AGA test
  replacing the weakest stroke patches with the runner-up
  only where source polarity and local mean both improve.
- For Genesis try a local phase choice on inverted dark
  opt-checker tiles, keeping identical tiles together. On
  no-dither output test spare BGR333 inks minimizing dark
  overshoot under both priority states. Cache mirrored
  patterns for repeated source tiles and their actual
  palette views. Retain the same error total and replay.
- For the next console rotation, sms.cpp uses two palettes
  with index zero available. Its Lloyd update dithers the
  mean against the majority palette of each shared pattern.
  Compare a second pattern from the minority line and score
  both across every use, including flips. Also allow both
  lines at assignment before the final tile count check.
- Sliced and Strips still compare whole opposite scans.
  Try the two-term acceptance on actual displayed pixels
  after Copper limits, starting with Sliced Lores Asterix and
  EHB Strips space3. Keep register writes fixed. For HAM6/8
  include every dependent pixel to the next channel reset.
  Recheck the live comparison sites after the wrapper update.

## 2026-12-15 · Combining diffusion scans under Copper palette changes

Baseline 968531b3 (encoder a16b3730). The preceding web build,
manifest check and push finished. Rechecked the saved results
in full-strips-abe87528.json. HAM6 Strips at 320 pixels with
Atkinson and default swaps improved fantasy.jpg 79.25 → 79.67
and photo.jpg 66.99 → 67.22 S2 from 360bb4af to abe87528.

### Inspection and plan

Regular 1–4 plane diffusion already compares local patches.
The Sliced and Strips indexed searches still compare the two
serpentine phases as whole images. Test an extra pattern using
the actual colors at each position after clipping or masking.
Keep both scan results available. Guard the source steps on
all four sides of each changed pixel and compare the tone in
overlapping windows. Target the earlier Sliced Lores Asterix
and EHB space3 regressions. HAM pixels have dependent neighbors
so stay outside this experiment.

### Development trials

- Reproduced the shipped 224×144 Sliced Floyd–Steinberg
  (FS) edge errors on Lores Asterix (9.73996) and EHB space3
  (7.37573). The portable byte thresholds include exact 20s.
  Sliced EHB replay initially differed from the native API on
  1,490 of 32,256 fixture pixels. The independent ILBM test
  derived the half-brite bank just once. Regenerating it
  from the 32 current registers after each row's PCHG fixed
  every mismatch. Add this case to the replay suite.
- Try switching one interior dot to the other scan where
  total absolute step error on its four neighbors does not
  rise and total squared RGB error of the four overlapping
  linear-light 2×2 sums falls. Forbid increased error on any
  strong step or any pair with both lumas below 32. Preserve
  correct direction and prevent new reversals on steps of
  four levels or more. On nine Sliced FS crops (Asterix,
  space3 and the digits in Lores, Hires 4 and EHB), two wins.
  EHB Asterix rose 71.43 → 72.51 and Hires space3 rose
  42.62 → 42.92. Both target cases tied.
- Reused the earlier Sliced guard experiment's eight different
  pairs of native PNGs out of twenty. The previous phase is
  available there when the reverse scan won. Screen 16 choices
  on these eight pairs offline. Requiring lower error on at
  least one strong step gave three wins and +0.0128 mean S2
  with the 0.001 acceptance threshold, up from one and +0.0020.
  The two targets gained 0.030 and 0.065. Switching the sums
  to sRGB cut the mean gain to 0.0076. Also requiring each
  dot to improve or match squared sRGB error gave four wins
  with linear sums but +0.0114 mean. Protecting the sum on
  strong steps while dropping individual strong and dark
  protections gave four wins and +0.0225. Keep the individual
  protections for this pass. Screen the strong-edge change
  first, then try the broader search from the winner.

### Search and coverage

- Share the selection in copper.cpp, after the two existing
  scans. Use indexed Sliced's capped display colors and EHB's
  row expansion. With Strips, retain the previous choice
  between whole scans, then compare local changes after the
  RGB444 snap. Each ink comes from the same position in a
  scan that already honored MOVE exclusions and reserved
  registers. The algorithm does not transplant indices from a
  neighbor or change a register. Repack the selected indices,
  keep the matching preview and recompute unweighted OKLab
  error when mixing scans.
- Only positive strength and clamp with serpentine FS,
  Atkinson, Sierra Lite, Stucki or Jarvis qualify. Sliced
  keeps the existing exclusions for depth zones, reserves
  and transparency. Skip the one-pixel margin. Use both
  axes and the latest neighbors, accepting a complete pass
  only above the current S2 by more than 0.001. For Strips
  Best the local decision sees each trial's jittered image.
  The outer sweep still scores against the original. The
  per-trial guard alone cannot guarantee a Best gain.
- Comparison snapshots from the preceding wrapper at 968531b3
  and 22c96f68 matched both committed manifests and recomputed
  asset hashes (606000090f02 and 94d8c8b36ac6 prefixes).
  The sandbox could not connect to 127.0.0.1 on ports 4173
  or 4174 and the approval retry failed. The new web build,
  WASM checks, push and snapshot refresh follow this handoff.

### Native edge targets

- Sliced Lores Asterix 71.87 → 71.90 S2 on 129 changed
  pixels. Strong-edge mean absolute error (MAE) 9.740 → 9.457,
  loss 5.438 → 5.279, excess 4.302 → 4.177, return on the
  adjacent flat side 2.317 → 2.250 and dark MAE 4.098 →
  4.052. Sliced EHB space3 69.87 → 69.94 on 112 changed pixels.
  Edge MAE 7.376 → 7.238, loss 4.047 → 3.970, excess
  3.328 → 3.268, return 2.340 → 2.242 and dark MAE 5.606 →
  5.588. Both edge errors are now below the respective
  360bb4af readings of 9.676 and 7.372. At native size the
  changes are subtle. The horizontal bands in the bright
  nebula and the dither in the black collar are still visible.
- Comparing both searches on the initial 15 FS crops, broad
  alone won seven times (+0.198 mean). Taking the strong-edge
  changes first can preclude other good choices. On Hires
  space3 the broad-only trial reached 42.92 versus 42.88
  with edges first, both above the released 42.62.
- Lores 4-plane Strips FS on the 320×144 chart improved
  72.75 → 72.88. In the first 224 columns, step errors fell
  on the three-pixel digits (5.279 → 4.923), horizontal lines
  (5.772 → 4.824), verticals (5.253 → 4.780) and checker
  (5.772 → 5.085). Dark digit error fell 4.706 → 4.641
  and dark checker error 4.817 → 4.757. All three Sliced
  FS chart outputs and EHB Strips FS tied at CLI precision.
- With edges first, 11/15 wins and +0.205 mean. Across the
  eight FS sources at all five settings, 23 wins, 17 ties
  and +0.119 mean. Three rounded ties also changed pixels.
  Only Hires grungy increased the flat-side return, 1.882 →
  1.904 on 63 pairs. Its edge MAE fell 5.234 → 5.086, while
  excess rose 2.340 → 2.362. Eleven changed pixels. S2
  rounded to 77.59 in both builds. The four-plane Strips
  chart's better strokes cost 0.120 in aligned 4×4 mean
  luma MAE and 0.089 at 8×8. The overlapping color test
  does not guarantee better aligned luma means.

### Measured quality across indexed modes

[76 paired native crops](copper-detail.csv), CLI previews
against the same lossless RGB inputs. Use 224×144 for Sliced
and 320×144 for Strips, with no scaling. Take center crops of
the named examples (photo.jpg, otherwise PNG) and repeat
detail_fixture.py horizontally to fill the Strips width. Use
the leftmost 224 columns for individual fixture regions.
Dual playfield (DPF) depth is the number of active planes
before expansion. Kept the native sources, output crops and
selected exports locally in the ignored directory
build/encoding-quality/968531b3-copper. The changed column
counts pixels with different displayed RGB bytes.

| Layout | Cases | Changed | Wins | Mean ΔS2 | Δedge MAE | Δflat-side return |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Sliced | 42 | 24 | 21 | +0.106 | −0.099 | −0.035 |
| Strips | 34 | 23 | 22 | +0.171 | −0.146 | −0.097 |
| Combined | 76 | 47 | 43 | +0.135 | −0.120 | −0.063 |

- Score native RGB with --score-vs, counting each crop once.
  S2 68.691 → 68.826, 43 wins, 33 ties and no losses. Best
  gain was Sliced EHB Stucki Asterix, 71.57 → 72.82. The
  extra 36 beyond the FS screen include all four other
  kernels and nine AGA comparisons.
  Sliced 64 colors with Sierra Lite gained 0.023 on average,
  128 with Atkinson 0.030. All three 256-color FS patterns
  were unchanged. On 1-plane Strips Stucki Asterix gained
  0.31 but edge error remains high at 43.66.
- Also saved the encode-time scores as cli_s2. Their mean
  went 68.701 → 68.836 with 42 wins. The 128-color digits
  looked tied (90.07) until scored from RGB (89.96 → 89.98).
  OCS scores differed from the PNG scores by at most 0.01.
  The largest difference was 0.19 on AGA 64 digits. The
  capped AGA renderer passes through floating-point colors
  before byte rounding. Check the byte-rounded candidate in
  a follow-up before changing the existing selection metric.
- Across all 76, edge MAE 8.275 → 8.155, loss 4.835 → 4.751,
  excess 3.441 → 3.405 and flat-side return 1.955 → 1.891.
  All-step MAE 5.445 → 5.340 and dark MAE 4.272 → 4.114
  across the 71 frames with dark pairs. Checked all individual
  output steps using byte luma. 11,033 strong steps had less
  error. None had more, nor did any dark pair. For source
  steps of four or more, 11,006 previously flat or reversed
  steps recovered their direction (2,412 dark), another
  1,728 reversals went flat, and no direction regressed.
- Across 17 chart settings, digit error averaged 4.395 → 4.345,
  horizontal 3.892 → 3.777, vertical 4.245 → 4.186 and checker
  4.632 → 4.526. Each improved four times and tied thirteen.
  Near-black lettering improved just 3.744 → 3.733. Across
  all crops RGB MAE fell 5.720 → 5.687, with one regression
  of 0.0014 on four-plane Strips ramps. Aligned 2×2 luma MAE
  1.833 → 1.832, 4×4 1.018 → 1.034 (44 regressions), 8×8
  0.667 → 0.679 (40 regressions). Largest tone cost on
  Sierra Lite four-plane Strips digits, +0.126 at 4×4.

### Verification

- Exported hardware replay on 12 measured cases. For Sliced,
  checked the packed ILBM planes, CMAP and PCHG against
  native API RGB on FS Asterix Lores and Hires, FS space3 EHB,
  and digits in all three AGA settings above. For Strips
  parsed the C headers with the slot tables and budget checks
  in check_strips_replay.py. Replayed FS Asterix four-plane,
  FS space3 EHB, and digits at one, two, three planes and DPF
  (Stucki, Jarvis, Atkinson and FS respectively). All six
  matched the saved CLI and native API RGB at nominal timing
  and with the guarded writes shifted one pixel early or late.
  This checks the calibrated replay model, not physical display
  timing. The remaining quality rows measure native previews.
- Smoke coverage. Reviewed the 135-case inventory. Reran all
  15 affected indexed Sliced and Strips survey configurations
  on fantasy.png, including lace, DPF, AGA Hires and Lores
  and the one-change Strips variants. CLI and API agreed on
  every pixel. Shared mode dispatch did not change. Retain
  the earlier full survey for unaffected modes.
- Ten baseline ILBMs matched byte for byte on a 95×53
  partial chart. Sliced Lores 4 with none, opt-checker,
  Bayer 4×4, Riemersma, structure FS, zero strength,
  zero clamp and two reserved slots, plus Sliced HAM6/8.
  All 15 independent metric tests passed. New synthetic
  test requires two incomplete scans to recover alternating
  bright and near-black lines and their slot numbers, both
  with and without Strips snapping. Zero clamp must keep
  a whole scan.
- The quality CLI used the changed Release objects with cached
  objects from the last pass. Corrected the final error report
  to use the diffuser's unweighted OKLab sum after the choice,
  replacing the weighted sum in the trial build. No change to
  pixel selection. Verified the final CLI and API executable
  text against fresh CMake Release builds. The first CTest run
  overlapped compilation. Its CLI still had the old Copper
  object and disagreed with the new API on Sliced DPF, AGA
  six-plane, Jarvis and Sierra Lite. All 19 final CTests
  passed after rebuilding, including those four and both
  new tests. Unaffected controls passed including
  Genesis, GBA, plain OCS/AGA and plain and Sliced HAM6/8.
- Timed one more Asterix crop per build with alternating
  order across eight settings. Verified RGB against the
  saved results. Total child CPU time 34.35 → 34.25 seconds.
  FS Strips at four planes took 9.52 → 9.58, EHB Strips
  3.15 → 3.18. The sample also includes FS Sliced Lores,
  Hires and EHB and the three Sliced AGA settings. These
  are noisy timings with competing jobs. No speedup claim.
  The local search adds up to two S2 calls and Strips also
  scores the snapped incumbent.

### Makena shootout

Verified the cached source SHA-1 and the 320×213 Lanczos
target pixel for pixel. Timed the two affected PNG commands
from tools/shootout/run.sh once each with FS and no scaling,
skipping IFF. Used its psnr.py and external SSIMULACRA2.
EHB Strips rose 73.63 → 73.65 and 29.80 → 29.84 dB. Best
rose 73.99 → 74.00 and 30.24 → 30.26 dB. Wall times rose
from 1.04 and 21.80 to 5.23 and 208.74 seconds respectively
across sessions. The new runs overlapped compilation or
tests. The timing change cannot be attributed to this patch
alone. Updated only these two rows in the README and
[shootout.csv](shootout.csv). Checked descending S2 order,
all 13 png2amiga rows, the 22 unchanged external rows and
the 32- and 256-color narrative.

### Next experiments

- Return to regular indexed diffusion. In compare_patches
  add a candidate that repairs strong steps first using
  the same four-neighbor test, including tiny bright strokes
  on black. Test on the earlier 32-color ramps regression
  and Hires grungy. Check return on the flat side before
  allowing a change, especially along rows of repeated dots.
  For monochrome or four-color patterns with few admissible
  swaps, test two simultaneous changes with opposite signed
  errors inside the same 4×4 box.
- The Sliced AGA 256 cases all tied. Try selecting the
  alternate scan against the palette rounded to actual DAC
  bytes. Test replacing an unused line register with the
  centroid of a poorly reproduced stroke, holding the value
  until its next write and replaying high and low nibbles.
  In regular AGA 64–256 test the same residual across several
  rows as an independent palette candidate. Compare against
  the existing refit and preserve locked slots.
- Try the broader pass independently of the strong-edge
  winner on Sliced Hires space3 and Strips digits. Track
  drift in all aligned 4×4 windows in addition to the
  overlapping 2×2 rule. Also score mixed Strips Best trials
  on the unjittered source. For HAM6/8 extend the candidate
  span through every pixel still holding the edited channel.
- Next non-Amiga rotation. Inspection of sms.cpp shows the
  Lloyd assignment rejects slots outside the majority line.
  After the last update compare every existing pattern on
  both lines, with flips, without changing tile count. Score
  the actual decoded map. In ted.cpp the multicolor solver
  minimizes endpoint error over ordered pairs while Hires
  uses segment error on a blurred image. Cache unordered
  pairs, shortlist with both costs and compare realized
  strokes after diffusion against the two global inks.
- Recheck both live comparison URLs after the wrapper
  refreshes the snapshots. Continue to reuse unaffected
  shootout results.

## 2026-12-15 · Preserving strokes across scans

Compared with 06192725 in native Apple Clang Release builds on ARM64.
[Paired scores](stroke-scan.csv) use SSIMULACRA2 against the same prepared
source. A higher score is better. The CLI prints two decimal places, so
a tie can include a small change to the encoded bytes.

- For a fixed indexed palette, test dots from two additional scans with
  the selected diffusion kernel. Compare signed steps against all four
  neighbors and check local brightness. On larger palettes also check
  color in linear light at the pixel, 2×2 and 4×4 scales. Verify the
  complete frame for contrast, halos, neutral casts and score.
- For C64, TED, ZX Spectrum, Atari Spectrum, MSX1 and Thomson, freeze the
  hardware colors before changing any dot. Use the local register values
  when scoring the trial. On TO8, changing intermediate palette trials
  cost 0.18 points on asterix.png. Rescanning only the winning palette
  recovered the original score.
- For SMS and Game Gear, try the other palette line on tiles referenced
  once. Compare the decoded result after writing the actual tile bytes
  and flip bits. Shared tiles and the slot count stay fixed.
- HAM can join two searches that used the same palette schedule. Switch
  at the start of a row, on a palette SET, or following identical held
  colors. Backtrack the lowest OKLab error path through each row. Compare
  the resulting frame against both inputs before replacing the planes.
  This adds a linear pass and a score check without another beam search.

### Reproducing the comparisons

Run both CLIs on the same input and flags listed in the CSV. The first
135 rows cover the modes and variants in `survey.py` on examples/fantasy.png.
The next 14 use the native chart from `detail_fixture.fixture()` and a
Best crop. Then 18 modes run on each of maui.jpg, asterix.png, jungle.webp
and ramps.png. The last three rows use the chart repeated and cropped to
the Tandy screen size, replayed from raw banks with `check_tandy.replay`
and measured with `--score-vs`. Blank scores mark the five CGA and Tandy
preview paths that omit the CLI score.

```sh
python3 -B experiments/encoding-quality/survey.py --image examples/ramps.png
ctest --test-dir build --output-on-failure -R 'cell-stroke-detail|ham6-diffusion-quality|ham6-strips-replay|tandy-indexed-detail|roundtrip-(sms|gg|cpc)'
```

Of 219 scored comparisons, 100 improved and 119 tied at CLI precision.
Mean change was +0.24 S2. On fantasy.png, CPC Mode 2 gained 4.12, TO8
320×16 gained 2.86, MSX1 gained 1.35 and C64 hires gained 1.23. HAM6
rose from 74.59 to 75.13 and the 16-line HAM6 strips sample rose from
83.77 to 84.37. On the chart, native ZX gradient error fell from 40.15
to 38.61 and MSX1 from 46.25 to 43.93. These are sample results.
The converter can still trade improvements in one area for losses
elsewhere in a frame.

The CLI and API matched for all 135 survey cases on ramps.png. The
default, three-change and 213-line HAM6 strips replays passed, as did
the sliced HAM6 and HAM8 checks against decoded planes. Reusing color
conversions kept all 60 tested cell previews byte-identical. On 14 modes,
all 42 checks of no dithering, Bayer 4×4 and zero strength matched the
baseline.

Apple Clang passed the selected native checks after rerunning the EGA
exclusions with their input files and seeding optional TO7 cell refinement
with the improved scan. GCC 16.2 passed the new stroke and HAM tests and
the Best channel score. Both the baseline and this change failed
`indexed-channel-detail` on Atkinson and `indexed-refill-detail` on AGA.
The baseline GCC build only needed an explicit byte conversion in Genesis
for its warning-as-error build. The existing score limits are unchanged.

Both SIMD and scalar WebAssembly builds passed `check-wasm.mjs`. Chromium
passed the two preview smoke tests. The local comparison page uses the
original CLI PNGs, including their nearest-neighbor display scaling.

### Cost on fantasy.png

Median wall time in milliseconds, three CLI runs per build, alternating
which ran first. Includes process startup, scaling and PNG output. Small
differences can reflect timing noise. This compares the quality pass
against 06192725, independently of the HAM strips speed branch.

| Mode | Before (ms) | After (ms) | S2 gain |
| --- | ---: | ---: | ---: |
| HAM6 | 282 | 294 | 0.54 |
| HAM6 sliced, 64 lines | 78 | 78 | 0.07 |
| HAM6 strips, 320×16, one change | 736 | 764 | 0.60 |
| HAM8 | 572 | 507 | 0.00 |
| Lores | 864 | 891 | 0.00 |
| C64 hires | 73 | 91 | 1.23 |
| MSX1 Screen 2 | 69 | 85 | 1.35 |
| ZX Spectrum | 63 | 76 | 0.35 |
| Game Gear Mode 4 | 120 | 154 | 0.00 |
| CPC Mode 2 | 220 | 223 | 4.12 |
| MSX2 Screen 8 | 82 | 119 | 0.44 |

## 2026-12-15 · Adaptive palette selection

The OCS histogram search makes a greedy choice for each new pen. A different
starting palette can still produce a better pattern after error diffusion.
Keep the ordinary result, then try median cut and PNN, skipping the current
algorithm. Refine each seed, dither it, and score the displayed pixels at
hardware precision. Use the initial score of the original seed as the
screening threshold, clamped between two and six S2 points below its
finished score. This lets a promising seed through when the original
also gained several points during spatial fitting. Only the best passing
alternative gets the full joint palette and spatial fit. The finished
candidate must improve S2 over the finished original by more than 0.001.

An early version gained S2 on the channel fixture while losing stroke
contrast. The acceptance test now limits increases in mean strong-edge
error to 0.5 luma levels and lost contrast to 0.25. It also limits increases
in neighboring-pixel error and the false edge on the flat side of a step
to 10%, and shadow step error to 20%. The original palette and indices
remain available together until the final decision.

This applies to automatic Amiga lores and hires palettes with 4–64 colors,
including interlaced modes, on opaque inputs with diffusion and refinement
enabled. Explicit quantizers, reserved pens, dual playfields, tile mode,
range matching and supplied palettes bypass the extra search. The search
respects locked colors and runs before index pinning. Best includes the
ordinary fit without repeating this search for every restart.

### Native comparison

Against c62561a5 on Apple Clang Release, 160×112 pixels, default diffusion.
The following numbers include ties. Time is the median of per-image ratios
from a paired sweep, alternating which executable ran first. The machine
was also building and testing the encoder, so times are approximate.

| Palette | Improved | Tied | Lower | Mean S2 gain | Largest gain | Time ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| OCS 4 | 1 | 15 | 0 | 0.09 | 1.48 | 1.08 |
| OCS 8 | 2 | 14 | 0 | 0.29 | 2.96 | 1.68 |
| OCS 16 | 5 | 11 | 0 | 1.21 | 8.82 | 1.81 |
| OCS 32 | 5 | 11 | 0 | 1.41 | 6.58 | 1.81 |
| AGA 64 | 2 | 14 | 0 | 0.14 | 2.08 | 1.19 |

Across 80 cases the mean gain was 0.63 S2. The median time ratio was
1.25 and the total wall time ratio was 1.38.

Reproduce a row from the repository root with a baseline executable in
`$BASE`. Use depths 2–5 for OCS and add `--chipset aga` for depth 6.

```sh
python3 experiments/encoding-quality/bench.py "$BASE" build/png2amiga \
  --inputs examples/{maui.jpg,asterix.png,fantasy.png,ramps.png,macaw.jpg,brick.png,grungy.png,shooter.png,makena.jpg,jungle.webp,photo.jpg,space3.png,chuck29.png,lovers.jpg,electrichues02.jpg,3macao.jpg} \
  --out build/quantization.json --flags --mode lores --width 160 --height 112 --depth 4
ctest --test-dir build --output-on-failure -R 'adaptive-quantization|indexed-(channel|refill)-detail'
```

A further 24 OCS comparisons at 320×224 gave five gains, 19 ties and no
lower scores, averaging +0.56 S2. The largest gain was +5.23 on
`lovers.jpg` at 32 colors. A fixed two-point cutoff missed all five
wins. The median time ratio was 1.24 and the total wall time ratio was
1.48. These cases informed the final cutoff, so this is a development
benchmark. To repeat it, use the command above with the larger dimensions
and these files from `examples/`.

| Depth | Inputs |
| --- | --- |
| 3 | asterix.png |
| 4 | makena.jpg, grungy.png, electrichues02.jpg, macaw.jpg, 3macao.jpg, photo.jpg |
| 5 | lovers.jpg, brick.png, maui.jpg, jungle.webp, space3.png |
| 4 and 5 | chuck31.png, fromthe.png, fantasy1.png, logo.png, batch/chuck05.png, fantasy2.png |

Separate HAM6 trials adjusted held channel values along their scanline
runs. The gains were too infrequent to justify the added work. This
change leaves HAM and EHB palette selection alone.

## 2026-12-15 · Color gradients with a fixed palette

I compared two ways of improving the result of adaptive quantization at
dfc334c7. The first moved palette entries while keeping pixel indices
fixed. The second changed individual indices while keeping the hardware
palette fixed. Only the second approach is in the encoder.

### Palette experiment

I captured the prepared source, displayed palette, lock mask and index
map from each of the 80 small conversions above. For each capture I solved
for a palette correction with the existing three-channel Cholesky solver.
The objective used sRGB errors and a normalized 3×3 binomial filter on
interior pixels. I increased the normal matrix diagonal by 20%, held locked
and unused slots fixed, then rounded the solution to the hardware grid.
These are raw scores before any acceptance test.

| Corrections enabled | Higher | Tied | Lower | Mean S2 change | Mean strong-edge error change |
| --- | ---: | ---: | ---: | ---: | ---: |
| Binomial only | 3 | 14 | 63 | −3.87 | −0.25 |
| Bilateral | 7 | 14 | 59 | −3.40 | −0.28 |
| Gradients | 5 | 16 | 59 | −2.45 | −0.35 |
| Activity weighting | 6 | 12 | 62 | −4.11 | −0.20 |
| Bilateral and gradients | 3 | 16 | 61 | −2.17 | −0.42 |
| Bilateral and activity weighting | 6 | 15 | 59 | −3.61 | −0.25 |
| Gradients and activity weighting | 5 | 16 | 59 | −2.75 | −0.31 |
| All three | 4 | 17 | 59 | −2.52 | −0.33 |

For the bilateral version, divide each filter tap by `1 + 16d` before
normalizing, where `d` is squared RGB distance from the center in the
source on a 0–1 scale. Activity weighting multiplies the local loss by
`0.2 + 0.8 / (1 + 12Σd)`. The gradient term adds the squared responses
of the two unnormalized Sobel filters on the RGB residual divided by 128.
The edge error column uses the same 20-level threshold as `details.py`.
The trial improved that metric on average while usually losing S2.
These numbers describe one final palette update on a fixed index map.
Alternating palette and index updates could give different results.

### Index experiment

For each interior dot in a complete 4×4 box, try the available inks.
Changing one pixel by RGB vector `d` adds `d` to each of its four signed
step errors. The change in their combined squared error is
`2 dot(sum, d) + 4 dot(d, d)`. Test ordinary RGB error and a second
version with an extra weight of eight on brightness. Check the actual
pixel color too. Compare the aligned 2×2 and 4×4 mixtures in linear
light, giving more weight to tone in shadows. Update the residuals
immediately so adjacent changes see the current image.

Both trials start from the same finished frame. One allows 0.25 extra
levels of mean luma error in each 8×8 tile, scaled by its actual area.
The other allows no extra tile error and rejects a change that worsens
any strong step. Both leave faint shadow strokes alone. A first build
raised the Stucki detail fixture score while failing its thin-line
contrast check. Preserving the prior result on both sides of steps of
at least four levels between pixels below 32 fixed that regression.

Keep a trial only if it improves S2 and passes the whole-frame checks for
contrast, dark steps, local tone, RGB error and false edges. This runs
after automatic 4–64 color Amiga fitting, and on the regular OCS EHB
diffusion path. The indices still refer to the original base and half-brite
pens. Pixels in the outermost row and column on each side, and incomplete
4×4 boxes, keep their original indices.

### Verification

Run `ctest --test-dir build --output-on-failure -R 'adaptive-quantization|indexed-(channel|refill)-detail'`.
The color-step test compares two synthetic patterns at 157×111 with the
single-quantizer OCS result. It checks displayed RGB error, signed RGB
step error and CLI/API agreement, including partial tiles.

### Paired results

The first 104 rows in [color-steps.csv](color-steps.csv) repeat the
adaptive quantization benchmark above. All 104 baseline scores matched
the earlier run. I added 12 images at 192×128 with 8 and 32 OCS colors
and 64 AGA colors, then tried EHB on the original 16 small images. The
CSV gives the exact flags and input path for each pair. For example,
to repeat the 16-color macaw comparison with a build of dfc334c7 in
`$BASE`, run the following from the repository root.

```sh
python3 experiments/encoding-quality/bench.py "$BASE" build/png2amiga \
  --inputs examples/macaw.jpg --out build/color-macaw.json \
  --flags --mode lores --depth 4 --width 320 --height 224
```

S2 gains use scores rounded by the CLI to two decimals. Each pair ran
once, alternating which binary went first. The time ratio is the median
of candidate time divided by baseline time for each pair. Other builds
and tests ran concurrently, so small timing differences are inconclusive.

| Cases | Higher | Tied | Lower | Mean S2 gain | Largest gain | Time ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 160×112 OCS and AGA | 55 | 25 | 0 | 0.145 | 1.14 | 0.999 |
| 320×224 OCS | 10 | 14 | 0 | 0.150 | 1.72 | 1.007 |
| 192×128 OCS and AGA | 21 | 15 | 0 | 0.298 | 2.75 | 1.007 |
| 160×112 EHB | 7 | 9 | 0 | 0.072 | 0.58 | 1.025 |
| All cases | 93 | 63 | 0 | 0.173 | 2.75 | 1.008 |

Of the 63 ties, 62 PNGs were byte-identical. The 4-color version of
`electrichues02.jpg` changed despite the rounded tie. Across all 156
pairs, the mean fraction of changed pixels was 0.56%. The largest gain
was on `block-lowres/golden3.jpeg` at 8 colors, where changing 681 of
24,576 pixels raised S2 from 32.07 to 34.82. Total run time rose 1.6%.

For a separate check, I saved the prepared linear RGB source immediately
before the new pass and converted it to sRGB on a 0–255 scale. I used
`details.native` to undo preview scaling and measured root mean squared
error for both RGB values and signed horizontal and vertical RGB steps.
Both errors fell on all 94 changed images. Averaging per-image relative
changes over 154 captures, including unchanged images, RGB error fell
0.36% and step error fell 0.74%. The two transparent logo conversions
skipped the fit, so their error columns are empty. Both PNGs were
byte-identical to the baseline.

This is a development benchmark. The score is part of the selection
rule, and the two error measures also inform pixel choices. The numbers
do not measure viewer preference.

## 2026-12-15 · Alternating palette and pixel updates at low depths

The starting point was 21a59245. The fixed-palette pass above changed
only 0.56% of displayed pixels on average across its benchmark. This
experiment focused on automatic 4-, 8- and 16-color Amiga output.

### Search

I first tried alternating pixel assignments with a simultaneous
least-squares fit of all unlocked colors on 48 prepared images. The
objective combined pixel error with error after a 3×3 binomial blur.
I tested sRGB, linear RGB and OKLab, with two lightness weights and
four unfiltered pixel weights. All 24 variants lowered the mean S2
score. The strongest of those averages was still 4.79 points below
the baseline. Some individual scores improved at the expense of edge
contrast or shadow texture.

The retained search starts from the previous finished frame. It changes
one hardware channel by one step and checks the actual displayed result.
After each accepted register move, it offers the affected image another
pixel pass. Trying a pixel pass on every proposed move was more expensive
and gave a lower average gain in the initial sweep. For 4 and 8 colors
the encoder can make a second pass over the registers if the first
improved the score. At 16 colors it stops after one pass.

Each pixel belongs to three aligned boxes with sides 2, 4 and 8.
Accumulate linear RGB and sRGB errors in each box. Weight linear error
by the inverse of the sum of source luminances plus 0.04 per pixel.
Darker areas therefore get more weight. A detail pass includes sRGB
mixtures, unfiltered pixel error and differences to the four neighbors.
A second pass gives more weight to luminance and less to individual
pixels. Both update all three mixtures as soon as a pixel changes.

All candidates face the same limits relative to the original frame.
Strong-edge error can rise by at most 0.25 brightness levels and lost
contrast by 0.15. Total step error has a 3% allowance. Dark steps,
8×8 tone and false edges each have 5%. Absolute RGB error has 1%.
The color cast on near-neutral 4×4 patches must stay level or improve.

The first version passed these limits but raised 2×2 brightness error
from 3.03 to 3.09 on an eight-color ramp. The final search can explore
such intermediate frames but only saves a result that also preserves
or improves mean absolute brightness error over complete 2×2 boxes and
gains at least 0.2 S2. The original contrast and shadow tests are unchanged.

A separate check of the exported colors found an issue with optimizing
the score alone. With 16 colors on `maui.jpg`, a gain of 10.69 S2 came
with 11.9% higher mean 4×4 color error. For 8 colors on
`electrichues02.jpg`, the increase in error was 14.6%. The final search
limits the mean OKLab error of 2×2 and 4×4 mixtures separately to 101%
of their starting values. These two comparisons now gain 1.20 and 3.68
points respectively. On the same 48 small inputs, a stricter version
allowing no increase at either scale gained 0.39 points on average,
versus 0.88 with the 1% allowance and 0.99 with 2%.

### Reproducing the comparison

[small-palettes.csv](small-palettes.csv) gives the image and exact flags
for each pair. The 48 development cases use the same 16 images as the
earlier 160×112 sweep, at depths 2, 3 and 4. Additional cases cover
eight OCS inputs at 320×224 and four AGA inputs at 192×128. The
example below compares two of these images at eight colors. Use an
executable built from 21a59245 for `$BASE`.

```sh
python3 experiments/encoding-quality/bench.py "$BASE" build/png2amiga \
  --inputs examples/ramps.png examples/electrichues02.jpg \
  --out build/eight-colors.json --flags --mode lores --depth 3 --width 160 --height 112
ctest --test-dir build --output-on-failure -R 'adaptive-quantization|indexed-(channel|refill)-detail'
```

The CSV compares native pixels after undoing preview scaling. A change
to one register affects all pixels using that index. The pixel column
counts different displayed RGB values. The index column counts changed
palette assignments. Mean absolute byte change averages absolute RGB
differences over all pixels and channels, including unchanged values.
For the OKLab columns I captured the input to the palette fitter,
converted the preview bytes to linear RGB, averaged each image in
aligned boxes of the indicated size, then computed mean Euclidean
distance in OKLab. The 1×1 columns use unfiltered pixels.

### Results

| Palette | Cases | Higher S2 | Unchanged | Mean gain | Largest gain | RGB pixels changed | Indices changed | Time ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 4 colors | 28 | 8 | 20 | 0.80 | 17.00 | 13.8% | 0.4% | 1.088 |
| 8 colors | 28 | 19 | 9 | 0.73 | 4.22 | 19.6% | 2.2% | 1.068 |
| 16 colors | 28 | 14 | 14 | 0.56 | 2.01 | 11.9% | 2.3% | 1.043 |
| All | 84 | 41 | 43 | 0.70 | 17.00 | 15.1% | 1.6% | 1.069 |

No scores fell. The 43 ties had identical indices and palettes. Of
the 41 gains, 34 changed the palette, including 27 that also changed
indices. Mean gains were 0.88 on the small OCS cases, 0.32 on large
OCS and 0.72 on AGA. AGA can shift a channel by just one byte, so
a high count of changed pixels can still look subtle.

The largest gain was on `makena.jpg` at four colors. Three registers
changed, affecting 96.62% of displayed pixels, while 1.72% switched
index. Without that outlier the mean overall gain was 0.50. At eight
colors on `ramps.png`, 21.86% of pixels switched index and the gray
ramp had fewer red and green speckles. This was the biggest improvement
in blended color accuracy as well, with 15.4% lower 4×4 error.

Averaging relative changes per case, mean OKLab error fell by 0.56%
at 2×2, 0.69% at 4×4 and 1.18% at 8×8. At native pixel resolution
it rose by 0.03%. Color error increased in 12 cases at each of the
two guarded scales, by at most 0.62% at 2×2 and 0.98% at 4×4.
These are development results. S2 and the guarded measures are part
of the selection rule, and individual viewers can prefer the old colors.

Each pair ran in alternating order with two pairs in flight. The table
uses median per-pair time ratios. Total time across individual runs rose
5.4%. Builds and tests ran concurrently, so timings are approximate.

For a second timing check, I ran three alternating pairs per depth on
`maui.jpg`, `makena.jpg` and `electrichues02.jpg` at 160×112. Each run
reproduced the matching benchmark PNG byte for byte. The median ratio
of the two median times per case was 1.094 across the nine cases. The
largest was 1.406 for four-color `makena.jpg`. The WebAssembly tests
were running in the background.

All 35 selected Apple Clang tests passed. GCC 16.2 passed the extended
adaptive quantization test. On both 21a59245 and this change, GCC
failed the monochrome Atkinson check in `indexed-channel-detail` and
the AGA 64 check in `indexed-refill-detail`. Excluding timing, both
test logs matched their GCC baseline exactly.

Both WebAssembly builds passed `check-wasm.mjs`, including the SIMD
and scalar paths. Chromium passed the two preview smoke tests. The
comparison viewer loaded the prepared input and both PNGs for all
41 changed outputs.

## 2026-12-15 · IBM CGA text

Compared with f567a03d using Apple Clang Release on ARM64. Both builds
used `--cell-refine`, the default binomial kernel and the standard screen
dimensions. To repeat the comparison, set `BASE` to the old CLI and run

```sh
for grid in 80x200 80x100 80x50 80x25 40x200 40x100
do
  python3 experiments/encoding-quality/bench.py "$BASE" build/png2amiga \
    --inputs examples/maui.jpg examples/asterix.png examples/electrichues02.jpg \
      examples/ramps.png examples/chuck29.png examples/macaw.jpg \
    --out "build/text-$grid.json" --flags --mode "cga-text$grid" --cell-refine
done
```

The hardware displays the first 1, 2, 4 or 8 scanlines of each 8×8 ROM
character. At height one the 256 codes produce just 40 distinct masks.
Refinement keeps the first permitted code for each distinct mask. For
each foreground it first considers the best possible continuous background.
If even that color cannot win, the search skips the 16 hardware backgrounds.

The second fit adds eight times the squared brightness difference to
linear RGB error after the same global 3×3 blur. Brightness uses weights
of 0.25, 0.67 and 0.08 for red, green and blue. Applying a power curve
before the blur or adding unfiltered dot error was less consistent in
the exploratory runs. Each fit starts from the same hardware screen.
The winner must beat the unrefined and previous RGB fits on S2.

| Grid | Mean S2 gain | Dots changed | Before (ms) | After (ms) |
| --- | ---: | ---: | ---: | ---: |
| 80×200 | 3.90 | 31.1% | 1156 | 181 |
| 80×100 | 5.56 | 21.6% | 705 | 224 |
| 80×50 | 4.97 | 21.2% | 335 | 218 |
| 80×25 | 3.00 | 19.4% | 307 | 230 |
| 40×200 | 4.48 | 32.0% | 593 | 108 |
| 40×100 | 6.27 | 22.9% | 354 | 125 |

35 of 36 S2 scores increased. The 80×25 rendering of `chuck29.png` stayed
identical. Mean S2 rose by 4.70 points and mean PSNR fell by 0.50 dB.
S2 is part of the selection rule. It rewards the added brightness detail
even when individual colors become less accurate.

For a separate check I decoded the character and attribute pairs with
the ROM font and compared the result with the prepared input saved as
an 8-bit PNG. After a 3×3 binomial blur in linear light with replicated
edges, I measured absolute OKLab lightness error and Euclidean distance
in the two chromatic channels. Averaging relative changes over the 36
cases, lightness error fell 9.1%, chromatic error rose 10.6% and overall
OKLab distance rose 0.2%. On average 24.7% of native dots changed color.
Both sets of 36 raw exports reproduced their respective previews.

An additional freeform check used `--width 157 --height 117` with
`brick.png`, `logo.png`, `fantasy.png`, `shooter.png`, `makena.jpg` and
`lovers.jpg`. Across the six modes, 17 scores rose and 19 tied to two
decimals. With explicit dimensions, the 40- and 80-column modes share
the same grid at a given cell height.

The table reports median wall time across six images for each grid.
The two CLIs ran in alternating order, one process at a time. These
timings include image loading and PNG export. Standard screens can run
the two fits concurrently. Larger maps run sequentially to limit memory.

## 2026-12-15 · Regular 32-color step contrast

Start from 06192725 (encoder ec5e2782). The last web build and
manifest passed. Reused the two full-frame HAM6 Strips results from
full-strips-abe87528.json at width 320, Atkinson and default swaps.
From 360bb4af to abe87528 fantasy.jpg rose 79.25 → 79.67 and
photo.jpg 66.99 → 67.22 S2.

### Inspection and first trial

At 32 colors the regular Amiga search stops after luma and color
patches. It misses the directional feedback used above and below
that depth. On the 224×144 Floyd–Steinberg (FS) center crop of
ramps the current score is 67.07 but strong-edge MAE is still
4.2721. All 288 strong steps are green or red to black. Green
is exact. The red endpoint uses (238,17,0) on every row, an
overshoot of 8.5442 levels. Picking another dot from the same
palette cannot supply pure red at 255.

Tried moving each nonblack register to the rounded mean source RGB
of the strong-edge pixels using it, holding assignments fixed. On
ramps this restored both steps exactly but external SSIMULACRA2
fell 67.01 → 63.19. The same ink covers 1,799 pixels including
several other reds. Removing just the green component gave 67.010
against 67.014 with edge error 1.8071, now all contrast loss.
On digits-aa, Asterix and space3 the simultaneous refit lost
10.51, 6.87 and 15.01 external points. Reject it. Compare
directional scans on the actual palette and test a refit that
accounts for the remaining pixels using each register.

### Isolating individual edges

Use the eight OCS FS crops at the start of [steps.csv](steps.csv).
Measure strong horizontal and vertical steps as signed byte luma
differences of at least 20 in the source. For each difference,
check whether the new decoded value lies in the closed interval
between the old decoded difference and the source. Count failures
on individual pairs before averaging. This catches a sharp reversal
even when mean loss and mean excess both improve.

- First enable the existing twelve directional scans. Take single
  dots and nested patches, including the stricter RGB check. Seven
  gains and one tie, +0.188 mean internal S2. But 821 strong steps
  moved outside the interval. Grungy gained 0.39 with loss rising
  1.624 → 1.663. Space3 gained 0.30 with excess up 0.002.
- Check the interval inside the shadow-protected patch selector,
  leaving the two other trials eligible. Eight gains, +0.174 mean.
  Still 312 violations, including 158 on chuck29. Grungy gained
  0.39 but excess rose 0.002. The extra candidates can undo
  individual improvements even when overall edge MAE falls.
- Keep only interval-checked patches in this new stage. Eight
  gains, +0.153 mean. No violations. Grungy gained 0.41, loss
  fell 1.624 → 1.549 and excess 1.778 → 1.745. Space3 gained
  0.14 with less overshoot and the largest dark-pair improvement
  in the group (4.964 → 4.842). Prefer this version. It gives
  up some S2 on Asterix and space3 compared with the first test.

Tried further offline palette changes on the first directional
ramps result (external S2 67.194). Rediffusing just the top two
red slots with pure red and (204,0,0) gave at most 65.29 with
exact boundaries. Moving the second slot to (221,0,0) gave at
most 61.10. Also tried dedicating a slot to pure red, dropping
green from the remaining red and merging a nonblack ink into
its nearest other ink in RGB. Dropping (17,0,0) into black
gave 67.62 with exact strong steps but erased the first red
band and raised dark error 0.465 → 0.492. Sharing (0,0,17)
or (0,0,34) for that band gave 65.03 or 59.31. Reject these
options. The retained encoder reaches 67.33 internal S2 on
ramps with dark error 0.433 and unchanged strong overshoot.

### Implementation

Only automatic regular Amiga indexed output with 32 entries
gets the additional phase. Use the existing requested kernel,
strength, clamp and serpentine setting. Compare two starting
directions, two lightness models and three feedback settings.
Each trial takes 1×1, 2×2 or 4×4 patches from a diffusion scan
and checks the combined change in 8×8 tiles. Check both sides
of every changed step, including those crossing tile boundaries
and partial tiles. Preserve direction on weaker strokes of at
least four levels and guard against extra contrast in shadows.
The whole-frame tests for 8×8 tone, one-pixel returns, RGB,
dark and all-step errors still apply. Require an improvement
over 0.001 S2. Leave registers and the previous candidate
intact on rejection. No new palette allocation, hardware mode
or change to the CLI and API entry points.

### Measured quality

[40 baseline and trial pairs](steps.csv) on Apple Clang Release.
Each input is RGB PNG prepared once for both CLIs with --no-scale.
All rows use depth 5, no Copper and default tuning for the named
kernel. Use the examples with the indicated stems. The first 32
are 224×144 center crops without resizing or the native digits-aa
chart from detail_fixture.py. The last eight are full images,
resized to width 320 with Pillow Lanczos and height rounded to
the nearest pixel at the original aspect ratio. Scores below
are internal S2 at CLI precision. Undo display scaling before
measuring the preview PNG against those same input bytes.

| Group | Cases | Higher S2 | Ties | Mean gain |
| --- | ---: | ---: | ---: | ---: |
| OCS FS crops | 8 | 8 | 0 | 0.153 |
| OCS Atkinson | 4 | 4 | 0 | 0.115 |
| OCS Sierra Lite | 4 | 4 | 0 | 0.160 |
| OCS Jarvis | 4 | 3 | 1 | 0.043 |
| OCS Stucki | 4 | 3 | 1 | 0.080 |
| AGA FS Lores and Hires crops | 8 | 8 | 0 | 0.066 |
| OCS FS full frames | 8 | 7 | 1 | 0.063 |
| All | 40 | 37 | 3 | 0.096 |

No scores fell. Macaw and Stucki shooter kept identical pixels.
Jarvis digits-aa changed 22 pixels with a tie at 71.49. Across
all 441,693 strong pairs none fell outside the interval. Mean
per-image edge error fell 6.751 → 6.691, loss 3.612 → 3.558,
excess 3.139 → 3.133 and one-pixel return 1.693 → 1.677.
Dark-pair error fell on 29 of the 37 images with such pairs,
tying on eight. The mean fell 3.893 → 3.849. The two biggest
edge gains are on ramps. With Stucki, 107 rows had dark red
(17,0,0) on the black side of the red step. All 144 now use
black. Contrast loss fell 3.150 → 1.807 with no overshoot and
S2 rose 66.56 → 66.76. AGA FS loss fell 1.172 → 0.796.

- No increases in mean luma step error within the digit,
  horizontal, vertical or checker regions including their
  shadow bands across the six chart tests. Atkinson horizontal
  error fell 4.949 → 4.901, checker 7.130 → 7.082. The FS
  checker in the shadows improved 4.130 → 4.098.
- The mean 2×2 and 4×4 tone errors fell slightly but 11 and
  16 cases respectively got worse. The largest increase at 4×4
  was 0.013 on Jarvis space3. OCS FS ramps had higher error at
  4×4 seams (0.680 → 0.705). FS fantasy had higher absolute
  adjacent error (3.403 → 3.404) despite reduced return.
  Gains on a frame need not improve every fine pattern.
- Native crops, full inputs and decoded outputs are retained
  locally under the ignored build directory for 06192725-steps.
  Added strong_steps_outside_interval to details.py. It compares
  signed gradients directly, including exact 20-level steps on
  either axis. Verified the CSV again from saved PNGs, including
  all region errors, and reproduced 821 and 312 violations in the
  two rejected trials. All 16 analytical tests passed. Also ran
  the portable CLI on a partial 95×53 crop, with zero violations.

### Cost and Makena shootout

Repeated the eight OCS FS crops with alternating executable order.
Every preview matched its saved PNG byte for byte. Average child
CPU time including startup rose 1.405 → 1.796 seconds (+27.8%).
The new phase adds twelve scans and at most 36 patch scores.
Compilation ran concurrently. This does not measure WASM speed.

Checked the cached source SHA-1 and reproduced the cached 320×213
target byte for byte. Ran only the two affected FS preview commands
from tools/shootout/run.sh, skipping the duplicate IFF encodes.
Used its psnr.py and external SSIMULACRA2. Plain five-plane output
rose 59.61 → 59.74 and 23.22 → 23.24 dB. Best stayed at 60.56
and 22.50 dB. Wall times rose from 3.35 and 63.76 to 12.80 and
195.15 seconds across sessions with concurrent builds and tests.
Updated these two [shootout rows](shootout.csv) and the README.
Checked descending S2 order across all 35 rows, all 13 png2amiga
results against the CSV, 22 unchanged external results and both
the 32- and 256-color comparisons in the text.

### Hardware and path verification

- Replayed the exported five-plane ILBM bitplanes, checking 32
  palette entries and no PCHG. The replay matched the CLI PNGs.
  Separately, the native API matched every decoded pixel. OCS
  used FS digits-aa and Asterix, Sierra Lite space3, Atkinson
  ramps, Jarvis fantasy and Stucki shooter. All rendered OCS
  channels were multiples of 17. AGA used FS Hires space3 and
  Lores Asterix. The other quality rows measure decoded preview
  images only.
- Also replayed 95×53 partial tiles with a locked and pinned
  magenta slot, explicit strength 0.63 and clamp 0.13, and
  Best as separate cases. Verified the pin at (9,12). The API
  smoke harness rejected the CLI-only --no-scale flag on the
  first attempt. Setting the API width and height to match the
  input gave pixel parity on all three.
- Eleven partial ILBMs were byte-identical to baseline. Checked
  none, Bayer 4×4, opt-checker, Riemersma, zero strength, zero
  clamp, a reserve, a supplied palette, Sliced, four planes
  and AGA six planes. Extended indexed-channel-detail with
  Atkinson lettering, FS and Stucki ramps and FS grungy.
- Reviewed all 135 survey.py configurations. Shared dispatch
  is unchanged. Keep the previous inventory results for paths
  outside this pass. Added a plain five-plane FS case to the
  wrapper's WASM test. On the previously released SIMD and
  scalar builds both produced 96×213 OCS output at 50.81 S2.
  Checked the new JS syntax. The wrapper rebuilds and tests
  both variants after this pass. The previous release's SIMD
  binary had 56,002 whole bytes free under the 3.6 MiB limit.
- Verified the current and previous preview directories against
  the committed manifests and recomputed both asset hashes
  (06192725 and 968531b3). Live loopback access failed from the
  sandbox and the approval request failed. These are offline
  checks of the last releases. Check ports 4173 and 4174 again
  after the wrapper updates the bundles.
- The benchmark CLI and API linked the changed Release object
  with the previous build's other objects. Compared them with
  a fresh CMake Release build. Both indexed_refine objects
  matched the trial object byte for byte. Other project objects
  differed only by the embedded version string in main and
  cheader. Confirmed identical executable text for both programs.
- All 38 selected CTests passed on the final binaries. CLI/API
  smoke included palette fitting at depths 2–8, Lores and Hires
  including interlace, Sliced and Strips Lores and CGA composite.
  Export replay controls included regular OCS, AGA 64–256,
  Sliced OCS, AGA and EHB, plain and Sliced HAM6/8, four-plane
  Lores Strips, EHB and HAM6 Strips and CGA 320. Also ran the
  indexed and Tandy detail tests. These controls establish
  correctness separately from the five-plane quality results.

### Next experiments

- For 32-color OCS FS ramps try freeing a register at the blue
  end without flattening the dark red band. The current (0,0,17)
  slot can be approximated by a pair of (0,0,34) and black.
  Try the actual diffusion kernel inside that band rather than
  replacing every pixel with black. Check both incident weak
  steps, dark-pair error and 4×4 seams before testing a pure
  red slot. For the macaw tie, count how many otherwise valid
  patches fail because of one bad edge. Try removing that dot
  from the proposal before checking the rest.
- In AGA 64–256, compare the same interval rule on bright and
  shadow strokes. The 32-color data suggest tracking escaped
  steps even when both loss and excess fall on average. For
  two and four inks test paired changes that keep the sum of
  errors within a box but shift the pattern along a weak stroke.
- Next non-Amiga rotation from code inspection. CGA composite
  hires in main.cpp and api.cpp ranks 15 foregrounds against
  solid runs of 16 repeating four-bit patterns. The actual path
  dithers four-pixel means and decodes whole scanlines, so the
  neighboring patterns matter. It does not use the separate
  AABB encode_line helper. Compare the three leading foregrounds
  after whole-line decoding for old and new CGA. Test a one-cell
  substitution with the original neighbors. Decode the exported
  banked bitmap using its actual foreground, and measure color
  error over four-pixel means alongside native step contrast.
- Try the interval rule on Sliced and Strips Hires or Lores
  where a winning frame worsened a flat flank. For HAM6/8,
  check both edges of the span still holding a changed channel
  and replay through the next SET or matching MODIFY.

## 2026-12-15 · CGA composite hires, foreground and artifact patterns

Start from 11fbb88f (encoder d586a1d8). The previous wrapper finished
and both comparison snapshots are from completed releases. Reuse the
320-wide HAM6 Strips follow-up with Atkinson and default swaps. From
360bb4af to abe87528 fantasy.jpg rose 79.25 → 79.67 S2 and photo.jpg
66.99 → 67.22. The Makena shootout contains no CGA rows.

### Inspection and baseline

CLI and API independently rank 15 foregrounds by comparing each source
pixel to the means of 16 repeating patterns. They dither the four-pixel
means then decode the entire row, including transitions between cells.
Test the first three foregrounds through the final decoder and try
changing a single four-bit pattern in context. Check strong steps, dark
pairs and the color of each four-sample cycle against the same input.

Found an export fault on baseline Asterix. The CLI chose RGBI 15 but
its 16-bit C viewer wrote 0x00 to port 0x3D9. It uses the 320-mode
palette and background packing, leaving zero in the foreground nibble.
Mode 06 then displays black even when the preview has thousands of
colors. Check the actual register and both framebuffer banks separately
from preview quality.

### Development trials

- The first 16 FS pairs used the two card revisions on eight images.
  Ranking by S2 alone after dithering each of the three leading
  foregrounds improved nine, with one more change hidden at printed
  precision. Reject it. Strong-edge error grew in five cases. Old-card
  grungy gained 24.83 S2 but edge error rose 31.96 → 48.01, one-pixel
  return 8.35 → 22.36 and four-pixel RGB error 22.92 → 32.90.
  On the new card the 3×5 digit error grew 30.16 → 38.42.
- With only the original foreground, sweep left to right changing
  one four-bit pattern at a time. Try all 16 values and penalize
  squared errors in RGB, luma and incident horizontal and vertical
  luma steps. Compare a fully decoded sweep to the original by S2.
  Twelve wins, four ties. Mean strong-edge error fell 48.26 → 37.74,
  dark-pair error 16.49 → 10.03 and four-pixel color error
  28.64 → 25.26. No increases in these three measures. Five increases
  in 8×8 tone error, at worst +4.04. Try adding a tone penalty to
  the local cost and limits on loss, excess, dark steps, return and
  four-pixel color when comparing different foregrounds.
- The CLI raw writer also treats composite as 320-mode 2bpp. At
  640 pixels this implies 160 bytes per row instead of 80 and an
  out-of-bounds write in the second bank. Established by inspection,
  without running the unsafe baseline raw command. Use the existing
  mode-aware bank packer for CLI and API and check the padded frame
  against the hardware size.

### Tone and polarity

Compare two sweeps for each of the top three inks, keeping either
sweep if eligible. Check decoded edge loss and excess separately,
return on a flat flank, dark steps and cycle RGB. All limits come
from the original decoded frame. The following development means
include both cards and both unchanged ramps.

| Local tone penalty | FS wins / 16 | ΔS2 | Strong MAE | Dark MAE | 4×4 tone | 8×8 tone |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Original encoder | — | — | 48.26 | 16.49 | 13.47 | 9.38 |
| None | 13 | 15.32 | 36.55 | 8.79 | 11.95 | 10.17 |
| 0.5 × squared sum in 8×8 | 12 | 14.98 | 37.25 | 10.84 | 10.44 | 6.42 |
| 0.25 × squared sum in 4×4 | 14 | 19.21 | 35.16 | 8.49 | 10.48 | 8.99 |

- The smaller box follows a single color cycle across four lines.
  Still five increases in 8×8 error. The screen with this cost on
  all five kernels won 46/48, with mean S2 up 15.01. Mean loss,
  excess and return fell and all 10 lettering charts improved in
  all eight regions by mean absolute step error.
- Do not ship that version. Inspecting the native images and
  looking at polarity revealed that the revised card had completely
  flattened the dark horizontal test on FS. The 10 charts averaged
  just 12.9% correct direction there, down from 69.0%, even though
  absolute error fell from 13.52 to 3.97. Dark checker correct pairs
  fell from 35.4% to 2.1%. Many previous steps were just noise, but
  a fully flat result cannot carry the line.
- Also saw a pink center on the old-card space3. The four-pixel RGB
  error fell 24.21 → 21.02, yet the error after removing each cycle's
  neutral component grew 16.24 → 18.05. Test that measure as a
  constraint on foreground changes. Try an explicit penalty for
  merging or reversing a source step of at least four levels.

### Retained search

The shared mode 06 encoder keeps the original first-ranked foreground
and diffusion as the fallback. Precompute source OKLab once for the
15 gamut comparisons. Try the three best foregrounds with the requested
kernel, strength and clamp. After each of two forward sweeps, decode
the entire frame again. Require S2 to improve by more than 0.001 and
all five original error limits above to hold. To change foreground also
require no increase in the sum of absolute cycle RGB residuals after
subtracting their mean across channels. All comparisons use the same
black border and the selected card revision.

- At pixel x the decoder depends on bits x−5 through x+6 and phase
  x mod 4. Precompute the four outputs for each of 4,096 windows by
  probing the actual decoder. Each proposed cell at x affects x−6
  through x+8. Index the table from the seven surrounding nibbles
  with the middle one replaced. In a separate local test against
  complete scanlines, every sample in these spans agreed exactly,
  including both borders. Used 128 pseudorandom 640-bit lines per
  foreground for all 15 inks on each card.
- Score in normalized sRGB with squared RGB error plus three times
  squared luma error and twice squared error on each incident luma
  step. Update the 4×4 sums after choosing the best of 16 patterns.
  The original pattern wins ties. Add 0.06 for a step of at least
  four source levels reproduced with less than half a level of
  contrast in its original direction.
- A first polarity trial with a larger 0.12 penalty in the shadows
  and 0.04 elsewhere improved 14/16 (+18.20 S2), but old-card FS
  dark checker error reached 12.47. With the retained penalty it is
  9.71. The two-sided polarity and foreground checks recover the
  cyan area in space3 and keep the dark horizontal from disappearing.
  Old-card space3 holds foreground 11 and gains 6.26 S2. The other
  colors can still drift. Neutral-subtracted error on that image is
  19.34 versus 16.24 before. The guard governs foreground changes
  only. Across all 48, this error fell 19.74 → 19.22 with 26 increases.
- Enable only for the five regular diffusion kernels with positive
  strength and clamp. Exclude transparency, palette constraints and
  range matching. Both front ends use the same decoded OKLab error
  for reporting. Previously the CLI calculated this against a
  discarded two-color dither. The C viewer now writes the chosen
  foreground to the low nibble of 0x3D9. Keep the raw format at
  16,384 bytes with no palette or register byte appended.

### Measured native quality

[48 paired renders](composite-detail.csv) on Apple Clang Release
against 11fbb88f. Prepare one 640×200 RGB PNG per source and use
the identical file with default tuning for each named kernel. The
CLI performs no further resize. For asterix, grungy, fantasy, shooter
and chuck29 take a native center crop. For space3 and ramps double
columns. Use Pillow Lanczos to fit photo, makena and maui to the
whole frame. Tile detail_fixture.fixture() twice down and three
across, retaining the upper left 640×200 as digits. Invert display
scaling with details.native. Recomputed each metric from the saved
PNGs. Cycle RGB is absolute channel error after averaging four
horizontal bytes per channel. The two ramps ties are pixel-identical.
Retained the inputs and native previews locally in the ignored build
directory for 11fbb88f-composite.

| Kernel | Higher S2 | Ties | Mean ΔS2 | Median ΔS2 |
| --- | ---: | ---: | ---: | ---: |
| Floyd–Steinberg | 14 | 2 | 18.79 | 9.23 |
| Atkinson | 8 | 0 | 11.39 | 7.50 |
| Sierra Lite | 8 | 0 | 9.41 | 8.28 |
| Jarvis | 8 | 0 | 9.23 | 7.41 |
| Stucki | 8 | 0 | 10.91 | 7.29 |
| All | 46 | 2 | 13.09 | 7.51 |

- Mean S2 rose −63.24 → −50.16. The large gain of 125.36 on
  revised-card grungy skews the mean. The 16 full frames alone
  gained 10.76, including the ties. Both cards won 23/24. Four
  foreground changes survived, including revised-card FS Asterix
  from RGBI 14 to 7 with S2 −48.53 → −34.78.
- Mean per-image strong-edge error fell 43.69 → 30.16, loss
  35.96 → 25.86, excess 7.73 → 4.30 and one-pixel return
  10.58 → 5.61. Dark-pair error fell 17.37 → 9.43 across 46
  images with such pairs. Cycle RGB fell 28.36 → 24.44.
  None of these errors increased. Three increases in 4×4 tone
  and 17 in 8×8 tone despite lower means. Worst 8×8 increase
  was 3.61 on revised-card Stucki shooter.
- On the first 224×144 of the ten digit charts, mean step error
  fell in every region in every case. Correct direction on steps
  of at least four levels improved on digits 36.6% → 44.8%, dark
  digits 43.8% → 55.2%, horizontal hairlines 55.7% → 73.1%,
  dark horizontals 69.0% → 98.9%, verticals 29.8% → 40.2%
  and dark verticals 41.2% → 46.7%. Some lines remain too bright.
  The eight-level horizontal in shadow averages 21.13 levels,
  up from 18.80. The dark checker still has very little signed
  contrast. Fewer reversed pairs (34.9% → 29.7%) but more flat
  ones (29.7% → 36.6%) left correct direction down 35.4% → 33.7%.
  Small glyphs remain difficult to read on this hardware.
- Average child CPU seconds including CLI startup rose from 0.35
  to 1.54, with concurrent compilation and tests. Different
  sessions for baseline and candidate. This measures native cost
  only. Reuse all Makena shootout statistics. Verified the 35-row
  descending S2 order, all 13 png2amiga rows and both 32/256-color
  narrative comparisons against the cached scores. No affected rows.

### Verification and release scope

- Native CLI and API used CMake's Apple Clang Release commands
  for the changed translation units and the previous Release
  build's unchanged objects. Stopped a redundant clean build
  under heavy load. Used the generated CTest commands with the
  two executable paths substituted. All 16 analytical tests
  and 26 focused CTests passed. No changes to shared mode
  dispatch. All 135 survey.py cases matched on a 96×48 native
  Asterix center crop. After changing only the composite search
  for polarity and chroma, reran its survey comparison and four
  CTests including the expanded regression. All passed.
- Export replay uses the actual C viewer mode and foreground
  writes, checks raw bytes against both CLI and API viewers and
  API frame data, and separately unpacks the two 8 KiB banks
  MSB first. The project NTSC decoder then reproduced every
  pixel of both previews. This verifies the export with the
  simulator, without testing a physical card. Covered FS digits
  on both cards, old FS space3 and revised FS Asterix in CTest,
  old Sierra Lite shooter and revised Atkinson Asterix at 0.60
  strength and 0.13 clamp separately. Rejected a 641×200
  unscaled raw export cleanly. Other quality rows use decoded
  previews. Controls replayed CGA 320, GBA, regular Amiga mono,
  AGA 64 and 256, Sliced OCS, AGA and EHB, plain and Sliced
  HAM6/8, and Lores four-plane, EHB and HAM6 Strips.
- Thirteen CLI previews matched baseline byte for byte. Both
  cards with none, Bayer 4×4, opt-checker, Riemersma, zero
  strength and zero clamp, plus old-card range matching. The
  first twelve also matched the API natively. CGA 320 and 640
  raw controls with dithering off matched the previous files.
- Checked JS syntax and exercised the new two-card WASM smoke
  on the previously released SIMD and scalar builds. Both passed.
  Compiled cga_composite.cpp with both Emscripten configurations.
  Unlinked LTO object growth of 61,068 and 62,952 bytes excludes
  the removal of duplicate API code. The wrapper measures the
  linked bundles, builds the site, runs smoke and manifest checks,
  publishes and refreshes the local snapshots after handoff.
- Verified current 11fbb88f and previous 06192725 manifests and
  full asset hashes offline. Loopback requests to ports 4173 and
  4174 failed, the approval request failed and the browser host
  was unavailable. Live checks after the next build remain open.

### Next experiments

- Return to regular AGA 64–256 and two inks. Compare protecting
  weak step direction only where a 3×3 neighborhood has at least
  two parallel strokes versus applying it everywhere. Include the
  actual signed mean response to the dark checker as well as MAE.
  On Sliced and Strips, score direction using the rendered colors
  on each side of a palette change. For HAM6/8 check the spans of
  held components, including the boundary at the next overwrite.
- For composite, penalize excess on weak horizontal strokes with
  flat neighbors. Try exchanging two consecutive nibbles on the
  same row with the 8×8 sum fixed, measuring the dark checker
  and revised-card shooter. Compare a second candidate with
  chroma protection even on the same ink. Cache source gradients
  before enumerating patterns to reduce the inner-loop cost.
- Next non-Amiga rotation from inspection of msx.cpp. SCREEN 8
  uses direct GGGRRRBB with blue levels 0, 2, 4 and 7. It skips
  the palette search used by SCREEN 5–7. Try diffusing blue
  relative to its two actual bracketing levels while separately
  correcting luma. Replay the byte stream with that uneven grid
  and test blue shadows, neutral lettering and ramps.

### v1.123.0 release checks

The same fixture can select different diffusion patterns across compilers.
The [four-build comparison](https://github.com/tinic/png2amiga/actions/runs/49679328731)
used GCC 15 on Linux and macOS, and MSVC with and without AVX2 on Windows.
For example, the eight-color Stucki fit had horizontal error 12.04 and
S2 42.77 on Apple Clang. The GCC runs scored 47.43 with horizontal error
13.28 and dark error below 6. The test allows the higher line error only
when the checker, shadow and whole-frame scores support that trade.

The 96×64 OCS Best crop scored 78.82 on Linux and 79.06 on Windows, the
same results as [v1.122.1](https://github.com/tinic/png2amiga/actions/runs/49437605711).
The portable floor is 78.8 and Best must also match or beat the plain
encode from the same binary. The scalar Windows monochrome crop has
separate bounds for its 63 edge pairs. Palette size, raw decoding,
preview comparison and tile reference checks remain exact.
