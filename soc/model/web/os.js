const $ = (id) => document.getElementById(id)
const hex = (value) => (value >>> 0).toString(16).padStart(8, '0')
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
let m,
  image,
  term,
  init,
  raf,
  visible = false,
  paused = false,
  finished = false,
  hart = 0
let queued = [],
  offset = 0,
  lastDraw = 0
let ram, symbols, lastModes, modeMix
const read = (addr) =>
  addr >= 0x10000000 && addr <= 0x11fffffc ? ram.getUint32(addr - 0x10000000, true) : 0
const rootAt = (slot) => symbols.page_tables + slot * 8192
const count = (n) => n.toLocaleString()
const pair = (key, value) => `<div>${key} <b>${value}</b></div>`
const flags = (pte) => [...'VRWXUGAD'].map((l, i) => (pte & (1 << i) ? l : '·')).join('')
const ppn = (pte) => ((pte >>> 10) << 12) >>> 0
const valid = (pte) => pte & 1 && (pte & 6) !== 4

// Read-only walk of the model's physical SDRAM. No emulated load, TLB
// insertion, trap or permission update is caused by inspecting a mapping.
function pageTables() {
  const reg = (i) => m._reg(hart, i) >>> 0
  const satp = reg(36),
    forced = $('rootSelect').value
  const root = forced !== '' ? rootAt(+forced) : satp >>> 31 ? (satp << 12) >>> 0 : 0
  const entry = $('virtual').value.trim()
  const va = entry ? (/^(0x)?[\da-f]{1,8}$/i.test(entry) ? parseInt(entry, 16) : NaN) : reg(32)
  $('pageRoot').textContent = `H${hart} · satp ${hex(satp)} · ${root ? 'root ' + hex(root) : 'Bare'}`
  $('tlb').textContent = `ITLB ${reg(46)}/16 · DTLB ${reg(47)}/16`
  const path = []
  if (!root) path.push('Paging off')
  else if (!Number.isFinite(va)) path.push('Enter a 32-bit hexadecimal address')
  else {
    path.push('VA ' + hex(va))
    let base = root
    for (const level of [1, 0]) {
      const index = (va >>> (level ? 22 : 12)) & 1023
      const pte = read(base + index * 4)
      path.push(`L${level}[${index}] ${hex(pte)}`)
      if (!valid(pte)) {
        path.push('Unmapped')
        break
      }
      if (pte & 10) {
        if (level && pte & 0xffc00) {
          path.push('Misaligned superpage')
          break
        }
        path.push('PA ' + hex(ppn(pte) + (va & (level ? 0x3fffff : 0xfff))), flags(pte))
        break
      }
      if (!level || pte & 0xd0) {
        path.push('Invalid entry')
        break
      }
      base = ppn(pte)
    }
  }
  if (reg(35) === 3 && root) path.push('M-mode bypass')
  $('walk').textContent = path.join('  →  ')
  const ranges = []
  function collect(base, start, level) {
    const size = level ? 4194304 : 4096
    for (let i = 0; i < 1024; i++) {
      const p = read(base + i * 4)
      if (!valid(p)) continue
      const v = start + i * size,
        physical = ppn(p)
      if (!(p & 10)) {
        if (level && !(p & 0xd0)) collect(physical, v, 0)
        continue
      }
      if (level && p & 0xffc00) continue
      const prev = ranges.at(-1)
      if (
        prev &&
        prev.end === v &&
        prev.pa + v - prev.va === physical &&
        prev.perm === (p & 255) &&
        prev.size === size
      )
        prev.end += size
      else ranges.push({ va: v, end: v + size, pa: physical, perm: p & 255, size })
    }
  }
  if (root) collect(root, 0, 1)
  const html = ranges
    .map((r) => {
      const kind =
        r.perm & 16
          ? 'User'
          : r.va === symbols.FS_RAM_BASE
            ? 'RAM FS'
            : r.va === 0x80000000
              ? 'MMIO'
              : 'Kernel'
      return `<button data-va="${hex(r.va)}">
      <span>${kind}</span><span>${hex(r.va)} – ${hex(r.end - 1)}</span>
      <span>→ ${hex(r.pa)}</span><span>${(r.end - r.va) / r.size} × ${r.size === 4096 ? '4 KiB' : '4 MiB'}</span>
      <span>${flags(r.perm)}</span></button>`
    })
    .join('')
  const table = $('pageMap')
  if (table.markup !== html) {
    table.innerHTML = html
    table.markup = html
  }
  ranges.forEach((r, i) => table.children[i].classList.toggle('mapped', va >= r.va && va < r.end))
}

function overview() {
  const modes = ['User', 'Supervisor', 'Machine']
  const codes = [0, 1, 3]
  for (let h = 0; h < 2; h++) {
    const totals = codes.map((i) => m._os_counter(h, i))
    const delta = totals.map((t, i) => t - lastModes[h][i])
    const total = delta.reduce((a, b) => a + b, 0)
    if (total) modeMix[h] = delta.map((n) => (100 * n) / total)
    lastModes[h] = totals
    $('pick' + h).setAttribute('aria-pressed', String(hart === h))
  }
  $('modeHistory').innerHTML = modes
    .map(
      (name, i) => `<div>${pair(name, modeMix[hart][i].toFixed(1) + '%')}
    <meter min="0" max="100" value="${modeMix[hart][i]}"></meter></div>`,
    )
    .join('')
  const reg = (i) => m._reg(hart, i) >>> 0
  $('traps').innerHTML =
    pair('Taken', count(m._os_counter(hart, 4))) +
    ['mstatus', 'mepc', 'mcause', 'mtval', 'sepc', 'scause', 'stval']
      .map((name, i) => pair(name, hex(reg(i + 39))))
      .join('')
  $('slots').innerHTML = Array.from({ length: symbols.MAX_PROCS }, (_, s) => {
    const state = read(symbols.job_state + s * 4)
    const status = !s
      ? finished
        ? 'Exited'
        : m._reg(0, 36)
          ? 'Shell · H0'
          : 'Booting'
      : state >= symbols.JOB_FAULT
        ? 'Fault ' + (state & 255)
        : state >= symbols.JOB_DONE
          ? 'Exit ' + (state & 255)
          : state >= symbols.JOB_ACTIVE
            ? 'Active · H' + (state - symbols.JOB_ACTIVE)
            : 'Idle'
    return pair('PID ' + (s + 1), status) + pair('brk', hex(read(symbols.proc_brk + s * 4)))
  }).join('')
  pageTables()
}

function send(text) {
  if (finished || !m) return
  if (offset === queued.length) {
    queued = []
    offset = 0
  }
  for (const b of new TextEncoder().encode(text)) queued.push(b)
}

function stats() {
  const mode = ['U', 'S', '–', 'M']
  $('osState').textContent = finished
    ? `Halted · exit ${m._reg(0, 34) >>> 0}`
    : paused
      ? 'Paused'
      : 'Running'
  $('osPause').textContent = paused ? 'Resume' : 'Pause'
  $('osPause').disabled = finished
  $('osStep').disabled = finished
  $('osStats').innerHTML =
    `<div>mtime <b>${m._ticks().toLocaleString()}</b></div>` +
    [0, 1]
      .map(
        (
          i,
        ) => `<div>Hart ${i} · ${m._reg(i, 33) ? 'halted' : mode[m._reg(i, 35)]} <b>PC ${hex(m._reg(i, 32))}</b></div>
      <div>Retired <b>${count(m._os_counter(i, 5))}</b></div>
      <div>satp <b>${hex(m._reg(i, 36))}</b></div>`,
      )
      .join('')
  $('osRegs').innerHTML = Array.from({ length: 32 }, (_, i) => {
    const v = m._reg(hart, i) >>> 0
    return `<div class="regCell${v === 0 ? ' zero' : ''}"><span class="regName">x${i}<em>${abi[i]}</em></span><b>${hex(v)}</b></div>`
  }).join('')
  overview()
}

function batch(n) {
  while (offset < queued.length && m._input_byte(queued[offset])) offset++
  const size = m._run_console(n)
  if (size) {
    const start = m._console_bytes()
    term.write(m.HEAPU8.slice(start, start + size))
  }
  finished = !!m._reg(0, 38)
}
function frame(now) {
  if (!visible || paused || finished) return
  // Yield between bounded batches so keystrokes and paint stay responsive.
  const deadline = performance.now() + 4
  do {
    batch(50000)
  } while (!finished && performance.now() < deadline)
  if (finished || now - lastDraw > 120) {
    stats()
    lastDraw = now
  }
  if (!finished) raf = requestAnimationFrame(frame)
}

function resume() {
  cancelAnimationFrame(raf)
  stats()
  if (visible && !paused && !finished) {
    raf = requestAnimationFrame(frame)
    // Do not raise the soft keyboard just because the OS view opened.
    if (window.innerWidth >= 680) term.focus()
  }
}

function boot() {
  const p = m._reset_model()
  m.HEAPU8.set(image, p)
  ram = new DataView(m.HEAPU8.buffer, p, 33554432)
  modeMix = [
    [0, 0, 0],
    [0, 0, 0],
  ]
  lastModes = [
    [0, 0, 0],
    [0, 0, 0],
  ]
  $('rootSelect').value = $('virtual').value = ''
  queued = []
  offset = 0
  paused = finished = false
  term.reset()
  term.clear()
  resume()
}

async function initialize() {
  const bundle = window.rocoBundle
  symbols = bundle
    ? JSON.parse(new TextDecoder().decode(bundle.bytes('os.json')))
    : await (await fetch('os.json')).json()
  image = bundle ? bundle.bytes('os.bin') : new Uint8Array(await (await fetch('os.bin')).arrayBuffer())
  const model = bundle ? await bundle.engine('model') : await (await import('./model.mjs')).default()
  // Force the same Hack face the site terminal preloads before xterm measures
  // character cells; a later fallback swap would blur the 80-column grid.
  await Promise.allSettled([
    document.fonts.load('400 16px "Hack"'),
    document.fonts.load('700 16px "Hack"'),
  ])
  const isNarrow = window.innerWidth < 680
  // Match the site terminal: same Hack metrics, Catppuccin Mocha palette and
  // bar cursor. Keep the grid at 80 × 24 because the guest vi draws for it.
  term = new Terminal({
    cols: 80,
    rows: 24,
    convertEol: true,
    cursorBlink: true,
    cursorStyle: 'bar',
    scrollback: 1000,
    fontFamily: 'Hack, monospace',
    fontSize: isNarrow ? 11.5 : 13.5,
    lineHeight: 1.25,
    theme: {
      background: '#1e1e2e',
      foreground: '#cdd6f4',
      cursor: '#fab387',
      selectionBackground: 'rgba(250, 179, 135, 0.25)',
      black: '#45475a',
      red: '#f38ba8',
      green: '#a6e3a1',
      yellow: '#f9e2af',
      blue: '#89b4fa',
      magenta: '#f5c2e7',
      cyan: '#94e2d5',
      white: '#bac2de',
    },
  })
  term.open($('tty'))
  term.onData(send)
  m = model
  $('commands').onclick = (e) => {
    if (e.target.tagName === 'BUTTON') {
      send(e.target.textContent + '\r')
      term.focus()
    }
  }
  $('interrupt').onclick = () => {
    send('\x03')
    term.focus()
  }
  $('escape').onclick = () => {
    send('\x1b')
    term.focus()
  }
  $('osBoot').onclick = boot
  $('osPause').onclick = () => {
    paused = !paused
    resume()
  }
  $('osStep').onclick = () => {
    paused = true
    batch(1)
    resume()
  }
  function select(id) {
    hart = id
    $('rootSelect').value = ''
    $('osHart').textContent = `Hart ${hart} ⇄`
    stats()
  }
  $('osHart').onclick = () => select(1 - hart)
  $('pick0').onclick = () => select(0)
  $('pick1').onclick = () => select(1)
  for (let s = 0; s < symbols.MAX_PROCS; s++) $('rootSelect').add(new Option(`PID ${s + 1}`, s))
  $('rootSelect').onchange = $('virtual').oninput = pageTables
  $('followPC').onclick = () => {
    $('virtual').value = $('rootSelect').value = ''
    pageTables()
  }
  $('userVA').onclick = () => {
    $('virtual').value = hex(symbols.USER_BASE)
    pageTables()
  }
  $('pageMap').onclick = (e) => {
    const b = e.target.closest('[data-va]')
    if (b) {
      $('virtual').value = b.dataset.va
      pageTables()
    }
  }
  boot()
}

export async function setOS(open) {
  visible = open
  cancelAnimationFrame(raf)
  if (!visible) return
  try {
    if (!init) init = initialize()
    else if (m) resume()
    await init
  } catch (error) {
    $('osState').textContent = error.message
    init = null
  }
}
