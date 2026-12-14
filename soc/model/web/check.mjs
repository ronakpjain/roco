import { readFileSync } from 'node:fs'
import assert from 'node:assert/strict'

for (const name of ['model', 'rtl']) {
  const { default: create } = await import(`../build/web/${name}.mjs`)
  globalThis.fetch = async (url) =>
    new Response(readFileSync(new URL(url)), {
      headers: { 'Content-Type': 'application/wasm' },
    })
  const m = await create()
  for (const [program, expected] of [
    ['hello', 'HI\n'],
    ['duet', '123456789\n'],
  ]) {
    const data = readFileSync(`build/web/${program}.bin`)
    const rtl = name === 'rtl'
    const p = rtl ? m._malloc(data.length) : m._reset_model()
    m.HEAPU8.set(data, p)
    if (rtl) {
      m._boot(p, data.length / 4)
      m._free(p)
    }
    let output = '',
      exit = 0,
      steps = 0
    for (; steps < 100000; steps++) {
      const ptr = rtl ? m._cycle() : m._advance()
      const s = new Uint32Array(m.HEAPU8.buffer, ptr, rtl ? 16 : 13)
      if (rtl) {
        assert.equal(s[15], 0, 'SDRAM protocol errors')
        if (s[12] & 128) output += String.fromCharCode(s[12] >> 8)
        if (s[12] & 32) {
          exit = s[14]
          break
        }
      } else {
        if (s[12]) output += String.fromCharCode(s[12] - 1)
        if (m._reg(0, 33)) {
          exit = m._reg(0, 34)
          break
        }
      }
    }
    console.log(name, program, steps, exit, JSON.stringify(output))
    assert.equal(exit, 1)
    assert.equal(output, expected)
  }
}
