// Run from the repo root after building both WASM targets.
import assert from 'node:assert/strict'
import { readFile } from 'node:fs/promises'
import { resolve } from 'node:path'
import { pathToFileURL } from 'node:url'

const file = await readFile('web/src/lib/options.ts', 'utf8')
const table = file.split('const ALL_MODES:')[1].split('\n]')[0]
const modes = Array.from(table.matchAll(/\{ value: '([^']+)'/g), m => m[1])
assert.ok(modes.includes('ham8') && modes.includes('nibnib'))
const amiga = modes.slice(0, modes.indexOf('c64-multicolor'))
const cases = [
  ...modes.map(mode => ({ mode, ...((amiga.includes(mode) || mode === 'nibnib')
    ? { width: 96, height: 64 } : {}) })),
  ...amiga.map(mode => ({ mode, width: 96, height: 64, copper: true })),
  ...[{ mode: 'lores', dualPlayfield: true }, { mode: 'hires', chipset: 'aga', depth: 8 },
    { mode: 'lores', chipset: 'aga', depth: 8 }].flatMap(opts =>
    [false, true].map(copper => ({ ...opts, copper, height: 32 }))),
  ...[{ mode: 'ehb' }, { mode: 'ham6' }, { mode: 'lores', dualPlayfield: true },
    ...[1, 2, 3, 4].map(depth => ({ mode: 'lores', depth }))].map(opts =>
    ({ ...opts, width: 320, height: 16, copper: true, scap: true, copperChanges: 1 }))
]
const image = new Uint8Array(await readFile('examples/chuck29.png'))
const failures = []
for (const name of ['png2amiga', 'png2amiga-nosimd']) {
  const path = resolve(process.argv[2] || 'build-wasm', name)
  const { default: create } = await import(pathToFileURL(path + '.js').href)
  const encoder = await create({ wasmBinary: await readFile(path + '.wasm') })
  for (const options of cases) {
    try {
      const r = encoder.convertRGBA(image, options)
      assert.ok(!r.error, r.error)
      assert.ok(r.width > 0 && r.height > 0)
      assert.equal(r.rgba.length, r.width * r.height * 4)
      assert.ok(Number.isFinite(r.s2))
      console.log(name, JSON.stringify(options), r.width, r.height, r.s2.toFixed(3))
    } catch (e) {
      failures.push({ name, options, error: e.message })
      console.error('FAIL', name, options, e.message)
    }
  }
}
console.log(2 * cases.length, 'checks,', failures.length, 'failures')
process.exit(failures.length ? 1 : 0)
