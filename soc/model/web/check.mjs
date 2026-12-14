import { readFileSync } from 'node:fs'
import assert from 'node:assert/strict'

for (const name of ['model', 'rtl']) {
  const { default: create } = await import(`../build/web/${name}.mjs`)
  globalThis.fetch = async (url) =>
    new Response(readFileSync(new URL(url)), {
      headers: { 'Content-Type': 'application/wasm' },
    })
  const m = await create()
  if (name === 'model') {
    m.HEAPU8.set(readFileSync('build/web/os.bin'), m._reset_model())
    let transcript = ''
    const runUntil = (predicate) => {
      for (let i = 0; i < 1000; i++) {
        const size = m._run_console(50000)
        const start = m._console_bytes()
        transcript += new TextDecoder().decode(m.HEAPU8.subarray(start, start + size))
        if (predicate()) return
      }
      assert.fail(transcript.slice(-200))
    }
    runUntil(() => transcript.endsWith('roco_os> '))
    const sym = JSON.parse(readFileSync('build/web/os.json'))
    assert.equal(m._reg(0, 36) << 12, sym.page_tables, 'shell Sv32 root')
    assert(m._os_counter(0, 0) > 0 && m._os_counter(0, 1) > 0 && m._os_counter(0, 3) > 0)
    assert(m._os_counter(0, 4) > 0, 'OS took traps')
    for (const byte of Buffer.from('ps\rls /\rexit\r')) assert.equal(m._input_byte(byte), 1)
    runUntil(() => m._reg(0, 38))
    assert.match(transcript, /shell: active on hart 0/)
    assert.match(transcript, /d bin/)
    assert.equal(m._reg(0, 34), 1)
    console.log('OS shell: boot, ps, ls and exit passed')
  }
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
    const writes = [new Set(), new Set()]
    let fetchPC
    if (rtl) {
      const p = m._catalog()
      const catalog = new TextDecoder().decode(m.HEAPU8.subarray(p, m.HEAPU8.indexOf(0, p)))
      fetchPC = Number(catalog.match(/rtl\.soc\.u_hart0\.u_cpu\tfetch_pc\t(\d+)/)[1])
      assert.match(catalog, /rtl\.soc\tram_ar\.valid\t/)
      assert.match(catalog, /rtl\.ram\tmem\t.*\t0:16777216/)
    }
    for (; steps < 100000; steps++) {
      const ptr = rtl ? m._cycle() : m._advance()
      const s = new Uint32Array(m.HEAPU8.buffer, ptr, rtl ? 32 : 13)
      if (rtl) {
        assert.equal(
          new DataView(m.HEAPU8.buffer).getUint32(fetchPC, true),
          s[1],
          'same-edge catalog PC',
        )
        for (let h = 0; h < 2; h++) {
          const base = 16 + h * 8
          if (s[base] & 16) writes[h].add(`${s[base] >>> 16}:${s[base + 7]}`)
          if (s[6 * h] & 16) {
            assert.equal(s[base + 3], s[6 * h + 3], 'retiring MEM instruction')
            assert.equal(s[base + 6], s[6 * h + 2], 'retiring MEM address')
          }
        }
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
    if (rtl && program === 'duet') {
      assert(writes[0].has('10:9'), 'consumer received 9 in a0')
      assert(writes[1].has('12:64'), 'producer squared 8 in a2')
    }
  }
}
