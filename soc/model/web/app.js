import { renderPipeline } from './pipeline.js'
import { setOS } from './os.js'
import * as fabric from './soc.js'

const snapshot = new Uint32Array(32)
const priorMemory = [0, 0]
const $ = (id) => document.getElementById(id)
const hex = (n) => (n >>> 0).toString(16).padStart(8, '0')
const engines = {}
let m,
  rtl,
  custom,
  running,
  done,
  steps,
  retired,
  released,
  output,
  history,
  bank = 0
let registers, pc, active, changed, misses, lastBus, previous, credit, loading
const coreLabels = [
  ['IF', 'ID', 'EX', 'MEM', 'WB'],
  ['Branch', 'Mul / Div', 'Atomic', 'Vector', 'CSR'],
  ['Predict', 'Sv32', 'Walker', 'I-cache', 'D-cache'],
]
const block = (id, text) => `<button class="block" id="${id}">${text}</button>`
const core = (
  h,
) => `<div class="core"><div class="title">Hart ${h}<span class="pc" id="pc${h}"></span></div>
  ${coreLabels.map((row) => `<div class="row">${row.map((label) => block(h + label, label)).join('')}</div>`).join('')}</div>`
$('cores').innerHTML = core(0) + core(1)
$('devices').innerHTML = ['UART', 'Timer / IRQ', 'GPIO', 'Boot / IPI', 'SPI flash', 'tohost']
  .map((s, i) => block('d' + i, s))
  .join('')
let selected = '0IF',
  counts,
  last
const explanations = {
  IF: 'Instruction fetch request',
  ID: 'Instruction available for decode',
  EX: 'Execute stage valid',
  MEM: 'Memory stage valid',
  WB: 'Writeback stage valid',
  Branch: 'Conditional branch in execute',
  'Mul / Div': 'Integer multiplication or division',
  Atomic: 'Atomic memory operation',
  Vector: 'Vector instruction in execute',
  CSR: 'Control and status register operation',
  Predict: 'Taken prediction',
  Sv32: 'Virtual address translation',
  Walker: 'Page table AXI read request',
  'I-cache': 'Instruction cache hit or miss',
  'D-cache': 'Data cache hit or miss',
  hub: 'Peer data cache snoop request',
  bus: 'Memory or peripheral bus activity',
  ram: 'SDRAM command or data transfer',
  apb: 'Peripheral register selected',
  d0: 'Serial data and status',
  d1: 'Clock, timer compare and software interrupts',
  d2: 'Board LEDs and buttons',
  d3: 'Boot state and hart 1 release mailbox',
  d4: 'SPI controller registers',
  d5: 'Simulation exit register',
}
const abi = [
  'zero',
  'ra',
  'sp',
  'gp',
  'tp',
  't0',
  't1',
  't2',
  's0',
  's1',
  'a0',
  'a1',
  'a2',
  'a3',
  'a4',
  'a5',
  'a6',
  'a7',
  's2',
  's3',
  's4',
  's5',
  's6',
  's7',
  's8',
  's9',
  's10',
  's11',
  't3',
  't4',
  't5',
  't6',
]
function inspect() {
  const b = $(selected)
  const label = selected.replace(/^[01]/, '')
  const total = counts.get(selected) || 0
  const detail = b.classList.contains('off')
    ? 'RTL only'
    : `${total.toLocaleString()} ${rtl ? 'cycles' : 'steps'} · Last: ${last.get(selected) ?? '—'}`
  $('inspect').innerHTML =
    `<b>${b.textContent}</b><span>${explanations[label]}</span><small>${detail}</small>`
}
$('board').onclick = (e) => {
  if (!e.target.matches('.block')) return
  $(selected).classList.remove('selected')
  selected = e.target.id
  e.target.classList.add('selected')
  inspect()
}
function mark(id) {
  active.add(id)
  if (last.get(id) !== steps) counts.set(id, (counts.get(id) || 0) + 1)
  last.set(id, steps)
}
function mnemonic(w) {
  const f = (w >> 12) & 7,
    alt = (w >> 30) & 1
  switch (w & 127) {
    case 3:
      return ['lb', 'lh', 'lw', '?', 'lbu', 'lhu'][f] || '?'
    case 35:
      return ['sb', 'sh', 'sw'][f] || '?'
    case 99:
      return ['beq', 'bne', '?', '?', 'blt', 'bge', 'bltu', 'bgeu'][f]
    case 19:
      return ['addi', 'slli', 'slti', 'sltiu', 'xori', alt ? 'srai' : 'srli', 'ori', 'andi'][f]
    case 51:
      return w >>> 25 === 1
        ? ['mul', 'mulh', 'mulhsu', 'mulhu', 'div', 'divu', 'rem', 'remu'][f]
        : [alt ? 'sub' : 'add', 'sll', 'slt', 'sltu', 'xor', alt ? 'sra' : 'srl', 'or', 'and'][f]
    case 47:
      return (
        { 0: 'amoadd', 1: 'amoswap', 2: 'lr', 3: 'sc', 4: 'amoxor', 8: 'amoor', 12: 'amoand' }[
          w >>> 27
        ] || 'amo'
      )
    default:
      return (
        {
          15: 'fence',
          23: 'auipc',
          55: 'lui',
          87: 'vector',
          103: 'jalr',
          111: 'jal',
          115: f ? 'csr' : 'system',
        }[w & 127] || '—'
      )
  }
}

function commit(h, address, w, rd, value) {
  retired++
  if (rd) {
    registers[h][rd] = value
    changed.add(h * 32 + rd)
  }
  history.push(
    `<div class="traceRow"><span class="hartTag h${h}">H${h}</span><span class="tracePc">${hex(address)}</span><b class="traceOp">${mnemonic(w)}</b><span class="traceWord">${hex(w)}</span></div>`,
  )
  if (history.length > 9) history.shift()
}

function peripheral(addr) {
  mark('apb')
  lastBus = hex(addr)
  const a = addr & 0xfffc
  if (a <= 4) mark('d0')
  if (rtl && (a === 16 || a === 20)) mark('d2')
  if ((a >= 24 && a <= 44) || [80, 84, 96, 100].includes(a)) mark('d1')
  if (a >= 256 && a <= 276) mark('d3')
  if (a >= 512 && a <= 520) mark('d4')
  if (a === 4096) mark('d5')
}

// Signal positions mirror the HART macro in rtl.sv. Accumulate short pulses
// across one display frame; single stepping always replaces the whole set.
const bits = [
  'IF',
  'ID',
  'EX',
  'MEM',
  null,
  'Branch',
  'Mul / Div',
  'Atomic',
  'I-cache',
  'D-cache',
  'Walker',
  'Vector',
  'Predict',
  null,
  null,
  'Sv32',
  'CSR',
  'WB',
]
function cycle() {
  const s = new Uint32Array(m.HEAPU8.buffer, m._cycle(), 32)
  // The current WB packet came from the previous cycle's MEM stage.
  priorMemory[0] = snapshot[16]
  priorMemory[1] = snapshot[24]
  snapshot.set(s)
  fabric.record(steps)
  for (let h = 0; h < 2; h++) {
    const i = h * 6,
      flags = s[i]
    pc[h] = s[i + 1]
    if (h && !(s[12] & 64)) continue
    for (let j = 0; j < bits.length; j++) if (bits[j] && flags & (1 << j)) mark(h + bits[j])
    if (flags & 8192) misses.add(h + 'I-cache')
    if (flags & 16384) misses.add(h + 'D-cache')
    if (flags & 16) commit(h, s[i + 2], s[i + 3], s[i + 4], s[i + 5])
  }
  const f = s[12]
  released = !!(f & 64)
  if (f & 1) mark('ram')
  if (f & 2) mark('bus')
  if (f & 4) mark('hub')
  if (f & 8) peripheral(s[13])
  if (f & 128) output += String.fromCharCode(f >> 8)
  if (f & 32) done = 'Halted · exit ' + s[14]
  if (s[15]) done = 'SDRAM protocol error'
}

function instruction() {
  const [h, addr, fetched, w, vm, trap, cause, read, write, address, value, size, tx] = new Uint32Array(
    m.HEAPU8.buffer,
    m._advance(),
    13,
  )
  const op = w & 127,
    rd = (w >> 7) & 31
  pc[h] = m._reg(h, 32)
  released ||= !m._reg(1, 33)
  if (fetched) {
    for (const name of [h + 'IF', h + 'ID', h + 'EX', 'bus', 'ram']) mark(name)
    if (op === 99) mark(h + 'Branch')
    if (op === 51 && w >>> 25 === 1) mark(h + 'Mul / Div')
    if (op === 47) mark(h + 'Atomic')
    if (op === 115) mark(h + 'CSR')
    if (!trap) {
      const dest = [3, 19, 23, 47, 51, 55, 103, 111, 115].includes(op) ? rd : 0
      if (dest) mark(h + 'WB')
      commit(h, addr, w, dest, m._reg(h, dest))
    }
  }
  if (vm) mark(h + 'Sv32')
  if (trap) lastBus = 'trap ' + hex(cause)
  if (read || write) {
    mark('bus')
    mark(h + 'MEM')
    if (address >= 0x10000000 && address < 0x12000000) mark('ram')
    else peripheral(address)
    lastBus = `${write ? 'W' : 'R'}${size * 8} ${hex(address)}`
  }
  if (tx) output += String.fromCharCode(tx - 1)
  if (m._reg(0, 33) && m._reg(1, 33)) done = 'Halted · exit ' + (m._reg(0, 34) >>> 0)
}

function draw() {
  $('pipeline').hidden = !rtl
  if (rtl) {
    renderPipeline(snapshot, bank, steps, hex, mnemonic, priorMemory[bank])
    fabric.update(snapshot, bank, hex)
    $('hart').textContent = `Hart ${bank} ⇄`
    $('retire').disabled = !!done || !!(bank && !released)
  }
  inspect()
  for (const b of document.querySelectorAll('.block')) {
    b.classList.toggle('active', active.has(b.id))
    b.classList.toggle('miss', misses.has(b.id))
    b.classList.toggle('selected', b.id === selected)
  }
  for (let h = 0; h < 2; h++) $('pc' + h).textContent = h && !released ? 'PARKED' : 'PC ' + hex(pc[h])
  const st = $('status')
  st.textContent = done || (running ? 'Running' : 'Paused')
  st.className = done ? 'stateDone' : running ? 'stateRun' : 'statePause'
  $('run').textContent = running ? 'Ⅱ Pause' : done ? '↻ Replay' : '▶ Run'
  $('step').disabled = !!done
  $('stats').innerHTML = [
    [rtl ? 'Core cycles' : 'Steps', steps.toLocaleString()],
    ['Retired', retired.toLocaleString()],
    [rtl ? 'Last APB' : 'Data / trap', lastBus],
  ]
    .map(([k, v]) => `<div><span>${k}</span><b>${v}</b></div>`)
    .join('')
  $('trace').innerHTML =
    history.slice(rtl ? -5 : -9).join('') || '<div class="emptyTrace">Waiting for retirement…</div>'
  const uart = $('console')
  const tail = output.slice(-2048) || '▏'
  if (uart.textContent !== tail) {
    const follow = uart.scrollHeight - uart.scrollTop <= uart.clientHeight + 2
    uart.textContent = tail
    if (follow) uart.scrollTop = uart.scrollHeight
  }
  $('bank').textContent = `Hart ${bank} ⇄`
  $('regs').innerHTML = Array.from(registers[bank], (v, i) => {
    const isChanged = changed.has(bank * 32 + i)
    const isZero = (v >>> 0) === 0
    return `<div class="regCell${isChanged ? ' changed' : ''}${isZero ? ' zero' : ''}"><span class="regName">x${i}<em>${abi[i]}</em></span><b>${hex(v)}</b></div>`
  }).join('')
}
function advance(n) {
  active.clear()
  changed.clear()
  misses.clear()
  for (let j = 0; j < n && !done; j++) {
    steps++
    if (rtl) cycle()
    else instruction()
  }
  if (done) running = false
  draw()
}
function frame(now) {
  if (running) {
    credit += (Math.min(100, now - previous) * Number($('speed').value)) / 1000
    previous = now
    if (credit >= 1) {
      advance(Math.floor(credit))
      credit %= 1
    }
  }
  requestAnimationFrame(frame)
}
function play() {
  previous = performance.now()
  credit = 0
  running = true
  draw()
}
async function reset(autoplay = false) {
  if (loading) return
  loading = true
  running = false
  const controls = document.querySelectorAll(
    'nav button, nav select, nav input, #hardwareView h2 button',
  )
  controls.forEach((c) => (c.disabled = true))
  $('status').textContent = 'Loading…'
  try {
    const name = $('engine').value
    rtl = name === 'rtl'
    engines[name] ??= await (window.rocoBundle
      ? window.rocoBundle.engine(name)
      : (await import(`./${name}.mjs`)).default())
    m = engines[name]
    const file = $('image').value
    const data =
      file === 'custom'
        ? custom
        : window.rocoBundle
          ? window.rocoBundle.bytes(file)
          : new Uint8Array(await (await fetch(file)).arrayBuffer())
    if (rtl) {
      const words = Math.ceil(data.length / 4)
      const p = m._malloc(words * 4)
      if (!p) throw Error('Image allocation failed')
      m.HEAPU8.fill(0, p, p + words * 4)
      m.HEAPU8.set(data, p)
      m._boot(p, words)
      m._free(p)
      fabric.attach(m)
    } else m.HEAPU8.set(data, m._reset_model())
    steps = retired = 0
    snapshot.fill(0)
    priorMemory.fill(0)
    done = output = ''
    lastBus = '—'
    released = false
    history = []
    counts = new Map()
    last = new Map()
    pc = [0x10000000, 0x10000000]
    registers = [new Uint32Array(32), new Uint32Array(32)]
    active = new Set()
    changed = new Set()
    misses = new Set()
    $('fabric').innerHTML =
      block('bus', rtl ? 'AXI4 crossbar · 9 masters' : 'Address decoder') + block('hub', 'Snoop hub')
    $('memory').innerHTML =
      block('ram', rtl ? 'CDC → SDRAM · 32 MiB' : 'SDRAM · 32 MiB') +
      block('apb', rtl ? 'AXI → APB4' : 'APB registers')
    for (const b of document.querySelectorAll('.block'))
      b.classList.toggle('off', !rtl && /cache|Predict|Vector|Walker|hub|d2/.test(b.id))
    $('legend').textContent = rtl ? '● Active · Amber = miss' : 'Dashed = RTL only'
    $('note').textContent = rtl
      ? '48 MHz core / 96 MHz memory · Activity since last frame. Step isolates one core cycle. Predict = taken, Sv32 = enabled. UART shows FIFO writes.'
      : 'One instruction attempt per step. Stage highlights show instruction functions, not pipeline timing. SDRAM loads at 0x10000000.'
    controls.forEach((c) => (c.disabled = false))
    document.body.classList.toggle('hardware', rtl)
    // Fast-forward only idle SDRAM initialization, preserving cycle counts.
    if (rtl) {
      while (steps < 20000) {
        steps++
        const s = new Uint32Array(m.HEAPU8.buffer, m._cycle(), 32)
        snapshot.set(s)
        if (s[15]) throw Error('SDRAM reset error')
        if (s[12] & 16) break
      }
    }
    draw()
    if (autoplay) play()
  } catch (e) {
    $('status').textContent = e.message
    $('engine').disabled = $('image').disabled = $('reset').disabled = false
  } finally {
    loading = false
  }
}
function speeds() {
  const rtl = $('engine').value === 'rtl'
  $('speed').replaceChildren(
    ...[1, 10, 50, 250, 1000, 10000, 100000].map(
      (n) =>
        new Option(n.toLocaleString() + (rtl ? ' cyc/s' : ' steps/s'), n, false, n === (rtl ? 250 : 10)),
    ),
  )
}
$('run').onclick = () => {
  if (done) reset(true)
  else if (running) {
    running = false
    draw()
  } else play()
}
$('step').onclick = () => {
  running = false
  advance(1)
}
$('reset').onclick = $('image').onchange = () => reset()
$('engine').onchange = () => {
  speeds()
  reset()
}
$('retire').onclick = () => {
  running = false
  active.clear()
  changed.clear()
  misses.clear()
  const limit = steps + 10000
  do {
    steps++
    cycle()
  } while (!done && !(snapshot[bank * 6] & 16) && steps < limit)
  draw()
}
$('hart').onclick = $('bank').onclick = () => {
  bank = 1 - bank
  draw()
}
$('file').onchange = async (e) => {
  const f = e.target.files[0]
  if (!f) return
  e.target.value = ''
  if (!f.size || f.size > 33554432) return alert('Choose a flat binary of 1 byte to 32 MiB.')
  custom = new Uint8Array(await f.arrayBuffer())
  $('image').options[2] = new Option(f.name, 'custom', false, true)
  reset()
}
let resumeHardware = false
async function switchMode(open) {
  if (open === !$('osView').hidden) return
  if (open) {
    resumeHardware = running
    running = false
  }
  $('osView').hidden = !open
  $('hardwareView').hidden = open
  document.body.classList.toggle('osOpen', open)
  $('osMode').setAttribute('aria-pressed', String(open))
  $('osMode').setAttribute('aria-selected', String(open))
  $('socMode').setAttribute('aria-pressed', String(!open))
  $('socMode').setAttribute('aria-selected', String(!open))
  await setOS(open)
  if (!open && resumeHardware && !done) play()
}
$('osMode').onclick = () => switchMode(true)
$('socMode').onclick = () => switchMode(false)
speeds()
reset(true)
requestAnimationFrame(frame)
