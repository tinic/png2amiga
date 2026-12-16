// Run with Node from the project root after building both WASM targets.
import assert from 'node:assert/strict'
import { readFile } from 'node:fs/promises'
import { resolve } from 'node:path'
import { pathToFileURL } from 'node:url'

// Hardware indexes never follow a brightness sort. Decode the even/odd
// banks with the register value emitted by the DOS viewer.
async function checkCga(encoder) {
  const image = new Uint8Array(await readFile('examples/ramps.png'))
  const opts = { mode: 'cga-320' }
  const cga = encoder.convertRGBA(image, opts)
  const raw = encoder.convertRaw(image, opts)
  const viewer = encoder.convertViewer(image, opts)
  for (const result of [cga, raw, viewer]) assert.ok(!result.error, result.error)
  const ctrl = parseInt(viewer.header.match(/outb\(0x3D9, 0x([0-9A-F]{2})\)/)[1], 16)
  const inks = [
    [0, 0x00a600, 0xa60000, 0xa66900], [0, 0x4cdd4c, 0xdd4c4c, 0xf3f34c],
    [0, 0x00a6a6, 0xa600a6, 0xa6a6a6], [0, 0x4cf3f3, 0xf34cf3, 0xffffff],
  ][ctrl >> 4]
  assert.equal(ctrl & 15, 0)
  assert.equal(raw.data.length, 16384)
  assert.equal(cga.rgba.length, 320 * 200 * 4)
  for (let y = 0; y < 200; y++) {
    for (let x = 0; x < 320; x++) {
      const byte = raw.data[(y & 1) * 8192 + (y >> 1) * 80 + (x >> 2)]
      const rgb = inks[(byte >> (6 - 2 * (x & 3))) & 3]
      const i = (y * 320 + x) * 4
      assert.equal(cga.rgba[i] << 16 | cga.rgba[i + 1] << 8 | cga.rgba[i + 2], rgb)
    }
  }
}

// Freeform CGA text averages source rows in pairs, then pads to the
// visible ROM height. Check the preview and exported character count.
async function checkCgaText(encoder) {
  const image = new Uint8Array(await readFile('examples/maui.jpg'))
  for (const grid of ['80x200', '80x100', '80x50', '80x25', '40x200', '40x100']) {
    const opts = { mode: 'cga-text' + grid, cellRefine: true, width: 93, height: 69 }
    const frame = encoder.convertRGBA(image, opts)
    const raw = encoder.convertRaw(image, opts)
    for (const result of [frame, raw]) assert.ok(!result.error, result.error)
    const cellHeight = 200 / Number(grid.split('x')[1])
    const rows = Math.ceil(35 / cellHeight)
    assert.equal(frame.width, 96)
    assert.equal(frame.height, rows * cellHeight)
    assert.equal(raw.data.length, 12 * rows * 2)
  }
}

async function checkComposite(encoder) {
  const image = new Uint8Array(await readFile('examples/space3.png'))
  const cards = []
  for (const cgaCompositeNewCga of [false, true]) {
    const opts = { mode: 'cga-composite-hires', cgaCompositeNewCga }
    const frame = encoder.convertRGBA(image, opts)
    const raw = encoder.convertRaw(image, opts)
    const viewer = encoder.convertViewer(image, opts)
    for (const result of [frame, raw, viewer]) assert.ok(!result.error, result.error)
    assert.equal(frame.rgba.length, 640 * 200 * 4)
    assert.ok(Number.isFinite(frame.s2))
    assert.equal(raw.data.length, 16384)
    assert.match(viewer.header, /outb\(0x3D8, 0x1A\)/)
    assert.match(viewer.header, /outb\(0x3D9, 0x0[1-9A-F]\)/)
    const bank = viewer.header.match(/_data\[16384\] = \{([^}]+)\}/)[1]
    const bytes = Uint8Array.from(bank.match(/0x[0-9A-F]{2}/gi), x => parseInt(x, 16))
    assert.deepEqual(bytes, new Uint8Array(raw.data))
    cards.push(new Uint8Array(frame.rgba))
  }
  assert.notDeepEqual(cards[0], cards[1])
}

const image = new Uint8Array(await readFile('examples/chuck29.png'))
for (const name of ['png2amiga', 'png2amiga-nosimd']) {
  const path = resolve('build-wasm', name)
  const { default: create } = await import(pathToFileURL(path + '.js').href)
  const encoder = await create({ wasmBinary: await readFile(path + '.wasm') })
  await checkCga(encoder)
  await checkCgaText(encoder)
  // Compare against the single-quantizer fallback within each WASM build.
  const photo = new Uint8Array(await readFile('examples/makena.jpg'))
  const plain = { mode: 'lores', depth: 4, width: 160, height: 112, refineIterations: 8 }
  const original = encoder.convertRGBA(photo, { ...plain, quantizer: 'ocs-bruteforce' })
  const adaptive = encoder.convertRGBA(photo, plain)
  for (const frame of [original, adaptive]) assert.ok(!frame.error, frame.error)
  assert.ok(adaptive.s2 >= original.s2, `${name} adaptive palette lost quality`)
  console.log(name, 'makena.jpg', 'OCS 16', original.s2, adaptive.s2)
  await checkComposite(encoder)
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
  // Exercise plain palettes separately from the copper paths above.
  for (const [file, options, floor] of [
    ['ramps.png', { mode: 'lores', depth: 1 }, -95],
    ['maui.jpg', { mode: 'lores', chipset: 'aga', depth: 6 }, 72],
    ['fantasy.png', { mode: 'lores', chipset: 'aga', depth: 7 }, 81.5],
    ['fantasy.png', { mode: 'lores', chipset: 'aga', depth: 8 }, 86.1],
    ['maui.jpg', { mode: 'lores', depth: 2 }, -29],
    ['ramps.png', { mode: 'lores', depth: 4, dither: 'atkinson' }, 8],
    ['ramps.png', { mode: 'lores', depth: 5, dither: 'none' }, 16.5],
    ['shooter.png', { mode: 'hires', depth: 4 }, 38],
    ['fantasy.png', { mode: 'ehb' }, 65],
    ['lovers.jpg', { mode: 'ehb' }, 62],
    ['photo.jpg', { mode: 'ehb' }, 59],
  ]) {
    const r = encoder.convertRGBA(new Uint8Array(await readFile('examples/' + file)), options)
    assert.ok(!r.error, r.error)
    assert.equal(r.width, options.mode === 'hires' ? 640 : 320)
    assert.equal(r.rgba.length, r.width * r.height * 4)
    assert.ok(Number.isFinite(r.s2) && r.s2 >= floor, `${file} ${options.mode} S2 ${r.s2}`)
    if (options.chipset === 'aga') {
      assert.equal(r.depth, options.depth)
      assert.ok(r.rgba.some((v, i) => i % 4 !== 3 && v % 17 !== 0))
    } else {
      for (let i = 0; i < r.rgba.length; i++) {
        if (i % 4 !== 3) assert.equal(r.rgba[i] % 17, 0)
      }
    }
    console.log(name, file, options, r.s2)
  }
  const normal = convert(320, false)
  // Both builds scored 50.81 before the five-plane directional search.
  const indexed = convert(96, false, { mode: 'lores', depth: 5, dither: 'floyd-steinberg' })
  assert.ok(indexed >= 50.8, `${name} five-plane diffusion S2 ${indexed}`)
  const small = convert(96, false)
  const best = convert(96, true)
  const sliced = convert(96, false, { copper: true, height: 64 })
  const ham8 = convert(96, false, { mode: 'ham8', copper: true, height: 64 })
  const strips = { copper: true, scap: true, copperChanges: 1, height: 16 }
  const hamStrips = convert(320, false, strips)
  const ehbStrips = convert(320, false, { ...strips, mode: 'ehb' })
  const loresStrips = convert(320, false, { ...strips, mode: 'lores', depth: 3 })
  const gba = convert(240, false, { mode: 'gba-mode3' })
  const spectrum = {}
  for (const [mode, floor] of [['stf-spectrum512', 0], ['ste-spectrum4096', 62]]) {
    // Repeated palette seeds scored -17.65 and 56.48 on this image.
    const r = encoder.convertRGBA(image, { mode })
    assert.ok(!r.error, r.error)
    assert.equal(r.width, 320)
    assert.equal(r.height, 199)
    assert.ok(Number.isFinite(r.s2) && r.s2 >= floor, `${mode} S2 ${r.s2}`)
    spectrum[mode] = r.s2
    const raw = encoder.convertRaw(image, { mode })
    assert.ok(!raw.error, raw.error)
    assert.equal(raw.data.length, 51104)
    assert.ok(raw.data.subarray(0, 160).every(byte => byte === 0))
  }
  console.log(name, { normal, indexed, small, best, sliced, ham8, hamStrips, ehbStrips, loresStrips, gba, spectrum })
  assert.ok(gba >= 89.2)
  assert.ok(normal >= 60)
  assert.ok(best >= small)
}
process.exit(0)
