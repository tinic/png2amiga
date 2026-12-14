// Run with Node from the project root after building both WASM targets.
import assert from 'node:assert/strict'
import { readFile } from 'node:fs/promises'
import { resolve } from 'node:path'
import { pathToFileURL } from 'node:url'

const image = new Uint8Array(await readFile('examples/chuck29.png'))
for (const name of ['png2amiga', 'png2amiga-nosimd']) {
  const path = resolve('build-wasm', name)
  const { default: create } = await import(pathToFileURL(path + '.js').href)
  const encoder = await create({ wasmBinary: await readFile(path + '.wasm') })
  const convert = (width, best, options = {}) => {
    const mode = options.mode || 'ham6'
    const r = encoder.convertRGBA(image, { mode, width, best, ...options })
    assert.ok(!r.error, r.error)
    assert.equal(r.width, width)
    assert.equal(r.rgba.length, width * r.height * 4)
    assert.ok(Number.isFinite(r.s2))
    if (mode === 'ham6' || mode === 'ehb' || mode === 'lores') {
      for (let i = 0; i < r.rgba.length; i++) {
        if (i % 4 !== 3) assert.equal(r.rgba[i] % 17, 0)
      }
    }
    return r.s2
  }
  const normal = convert(320, false)
  const small = convert(96, false)
  const best = convert(96, true)
  const sliced = convert(96, false, { copper: true, height: 64 })
  const ham8 = convert(96, false, { mode: 'ham8', copper: true, height: 64 })
  const strips = { copper: true, scap: true, copperChanges: 1, height: 16 }
  const hamStrips = convert(320, false, strips)
  const ehbStrips = convert(320, false, { ...strips, mode: 'ehb' })
  const loresStrips = convert(320, false, { ...strips, mode: 'lores', depth: 3 })
  const gba = convert(240, false, { mode: 'gba-mode3' })
  console.log(name, { normal, small, best, sliced, ham8, hamStrips, ehbStrips, loresStrips, gba })
  assert.ok(gba >= 89.2)
  assert.ok(normal >= 60)
  assert.ok(best >= small)
}
process.exit(0)
