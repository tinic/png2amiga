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
  const convert = (width, best) => {
    const r = encoder.convertRGBA(image, { mode: 'ham6', width, best })
    assert.ok(!r.error, r.error)
    assert.equal(r.width, width)
    assert.equal(r.rgba.length, width * r.height * 4)
    assert.ok(Number.isFinite(r.s2))
    for (let i = 0; i < r.rgba.length; i++) {
      if (i % 4 !== 3) assert.equal(r.rgba[i] % 17, 0)
    }
    return r.s2
  }
  const normal = convert(320, false)
  const small = convert(96, false)
  const best = convert(96, true)
  console.log(name, { normal, small, best })
  assert.ok(normal >= 60)
  assert.ok(best >= small)
}
process.exit(0)
