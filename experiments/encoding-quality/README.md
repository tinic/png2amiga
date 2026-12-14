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

- First, isolate the incremental gain of the Best held-channel fit on a
  larger corpus. Try changing one channel at a time when a complete slot
  update loses. Test a second beam pass with the improved palette.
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
and Best scored 38.574. The web release bundle has not been published.
