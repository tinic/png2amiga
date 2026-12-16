#!/usr/bin/env node
// Bundle-size budget check. Runs after vite build. Fails the build if any
// JS / WASM / CSS asset in service/html/assets exceeds its budget.
//
// Budgets are intentionally loose for headroom but tight enough to flag
// accidental dep bloat. Tighten over time. Sizes are RAW bytes, not gzip,
// because that's what the user agent fetches when CDN-compression isn't
// available (e.g. local dev, MITM proxies).

import { readdir, stat } from 'node:fs/promises'
import path from 'node:path'

const ASSETS = path.resolve(import.meta.dirname, '../../service/html/assets')

// pattern → max bytes. Patterns checked in order; first match wins.
const BUDGETS = [
  { match: /^index-.*\.js$/,        max: 700 * 1024, label: 'app bundle' },
  // 64 KB up from 50 KB — Emscripten's pthread shim adds the worker
  // bootstrap + Atomics.wait helpers + dispatch-queue plumbing to the
  // glue. Without pthreads we sit at ~24 KB; with pthreads ~50 KB.
  // Headroom for future Emscripten updates.
  { match: /^png2amiga-.*\.js$/,    max:  64 * 1024, label: 'wasm glue'  },
  // 2.45 MB up from 2.40 MB — cga-composite mode replaced its fixed
  // 16-color palette dither with a port of Andrew "reenigne" Jenner's
  // NTSC chroma-multiplexer (the same decoder MartyPC / DOSBox / 86Box
  // use). The 1024-entry signal table + IQ rotation + per-row aabb
  // cell-pattern search adds ~5 KB to the WASM binary in exchange for
  // an artifact-colour gamut the user actually sees on hardware.
  // 2.55 MB up from 2.45 MB — the Thomson (TO7/70 + TO8) and Commodore TED
  // encoders plus the 128-entry TED palette + Thomson gamma/colour tables
  // add ~50 KB of binary in exchange for seven new hardware target modes.
  // 2.65 MB up from 2.55 MB — the Master System / Game Gear tile encoder
  // (clustering, flip dedup, merge + Lloyd refit) and the Amstrad CPC /
  // CPC Plus encoders add ~80 KB for eight new hardware target modes.
  // 2.75 MB up from 2.65 MB — strip lifetime color refinement and the
  // Emscripten 6 toolchain bring the SIMD release build to 2.67 MB.
  // 2.85 MB up from 2.75 MB — constrained cell refinement and S2-guarded
  // Amiga / TO8 palette fitting bring the SIMD release build to 2.78 MB.
  // 3.00 MB up from 2.85 MB — joint palette refit across every
  // chosen-palette mode and the dither-checked sliced planner bring the
  // SIMD release build to 2.94 MB.
  // 3.25 MB up from 3.00 MB — the resumable per-row diffuser and batched
  // parallel sliced-planner trials bring the SIMD release build to 3.05 MB.
  // 3.50 MB up from 3.25 MB — the HAM-aware HAM6 strips planner with
  // resumable DP scoring brings the SIMD release build to 3.27 MB.
  // 3.60 MiB up from 3.50 MiB — lightness-aware diffusion and palette
  // refitting for up to 256 colors bring the SIMD build to 3.51 MiB.
  // 3.70 MiB up from 3.60 MiB for the additional palette searches,
  // stroke refinement and CGA text fits. SIMD now exceeds 3.61 MiB.
  { match: /^png2amiga-.*\.wasm$/,  max:   3.7 * 1024 * 1024, label: 'wasm binary' },
  { match: /^wasm\.worker-.*\.js$/, max:  20 * 1024, label: 'worker'     },
  { match: /^crt-.*\.js$/,          max:  30 * 1024, label: 'crt module' },
  { match: /^index-.*\.css$/,       max: 500 * 1024, label: 'css'        },
]

const fmt = (b) => b >= 1024 ? `${(b / 1024).toFixed(1)} KB` : `${b} B`

let failed = false
const files = await readdir(ASSETS)
for (const file of files.sort()) {
  // Skip pre-compressed siblings (.gz / .br) — we only check the original.
  if (file.endsWith('.gz') || file.endsWith('.br')) continue
  const budget = BUDGETS.find(b => b.match.test(file))
  if (!budget) continue
  const { size } = await stat(path.join(ASSETS, file))
  const pct = ((size / budget.max) * 100).toFixed(0)
  const status = size > budget.max ? 'FAIL' : 'OK'
  console.log(`  [${status}] ${file.padEnd(40)} ${fmt(size).padStart(10)} / ${fmt(budget.max).padStart(10)} (${pct}%)`)
  if (size > budget.max) failed = true
}

if (failed) {
  console.error('\nbundle-size: budget exceeded. Either trim deps / split chunks, or raise the budget in scripts/check-bundle-size.mjs (with a justification).')
  process.exit(1)
}
