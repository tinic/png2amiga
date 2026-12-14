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
