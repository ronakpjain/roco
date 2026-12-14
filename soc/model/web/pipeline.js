import { high, word } from './signals.js'
// The two probe banks are packed by HART and PIPE in rtl.sv. Each drawing
// uses a single pre-edge sample so a held packet stays in its real stage.
const svg = document.querySelector('#schematic')
const paper = document.querySelector('#paper')
paper.textContent = 'Light diagram'
paper.onclick = () => {
  const night = svg.parentElement.classList.toggle('night')
  paper.textContent = night ? 'Light diagram' : 'Dark diagram'
}
const stages = ['Fetch', 'Decode', 'Execute', 'Memory', 'Writeback']
const codes = ['IF', 'ID', 'EX', 'MEM', 'WB']
const cuts = [0, 248, 490, 842, 1082, 1280]
const latches = ['IF / ID', 'ID / EX', 'EX / MEM', 'MEM / WB']
const text = (x, y, label, cls = '') => `<text x="${x}" y="${y}" class="${cls}">${label}</text>`
const wire = (key, d, control = false) =>
  `<path class="wire ${control ? 'control' : ''}" data-net="${key}" d="${d}"/>`
const unit = (key, x, y, w, h, name, sub = '', shape = '') => {
  const body =
    shape === 'alu'
      ? `M0 0 L${w} 30 V${h - 30} L0 ${h} V${h / 2 + 18} L18 ${h / 2} L0 ${h / 2 - 18} Z`
      : shape === 'mux'
        ? `M0 0 L${w} 13 V${h - 13} L0 ${h} Z`
        : ''
  const label =
    shape === 'mux'
      ? `<text transform="translate(${w / 2} ${h / 2}) rotate(-90)">MUX</text>`
      : text(w / 2, h / 2 - (sub ? 10 : 0), name) + (sub ? text(w / 2, h / 2 + 11, sub, 'sub') : '')
  return `<g transform="translate(${x} ${y})" data-net="${key}" class="unit ${shape}">
    ${body ? `<path d="${body}"/>` : `<rect width="${w}" height="${h}" rx="4"/>`}${label}</g>`
}
const marker = (name, color) => `<marker id="${name}" viewBox="0 0 8 8" refX="8" refY="4"
  markerWidth="8" markerHeight="8" markerUnits="userSpaceOnUse" orient="auto"><path d="M0 0L8 4L0 8Z" fill="${color}"/></marker>`

svg.innerHTML =
  `<defs>${marker('idle', 'var(--line)')}${marker('on', 'var(--signal)')}${marker('ctrl', 'var(--control)')}</defs>` +
  stages
    .map((name, i) => {
      const mid = (cuts[i] + cuts[i + 1]) / 2
      return `<g data-net="stage${i}" class="stage">
      <rect x="${cuts[i]}" width="${cuts[i + 1] - cuts[i]}" height="74"/>
      <path class="rule" d="M${cuts[i]} 74 H${cuts[i + 1]}"/>
      ${text(mid, 24, codes[i] + '  ·  ' + name.toUpperCase(), 'heading')}${text(mid, 51, '', 'packet')}</g>`
    })
    .join('') +
  // Feedback routes sit outside the forward data lanes.
  wire('redirect', 'M680 133 V108 H16 V271 H52', true) +
  wire('predict', 'M82 156 H40 V222 H52', true) +
  wire('next', 'M154 216 V201 H28 V246 H52') +
  wire('fetch', 'M84 246 H111') +
  wire('fetch', 'M154 276 V324') +
  wire('fetch', 'M154 388 V440') +
  wire('response', 'M210 470 H236') +
  wire('decode', 'M260 470 H285 V156 H316', true) +
  wire('imm', 'M260 470 H316') +
  wire('read', 'M285 292 H316') +
  wire('read2', 'M285 372 H316') +
  wire('consume', 'M438 156 H478', true) +
  wire('hold', 'M377 182 V205', true) +
  wire('hold', 'M316 225 H260', true) +
  wire('read', 'M438 292 H478') +
  wire('read2', 'M438 372 H478') +
  wire('imm', 'M438 470 H478') +
  wire('branch', 'M502 156 H611', true) +
  wire('md', 'M502 225 H611') +
  wire('md', 'M755 225 H830') +
  wire('exec', 'M502 292 H561') +
  wire('operand', 'M502 372 H561') +
  wire('immediate', 'M502 470 H536 V404 H561') +
  wire('alu', 'M593 292 H644') +
  wire('alu', 'M593 384 H644') +
  wire('alu', 'M750 338 H830') +
  wire('address', 'M788 338 V438 H757') +
  wire('lookup', 'M757 471 H830') +
  wire('csr', 'M502 440 H544 V464 H552', true) +
  wire('csr', 'M626 464 H640 V510 H830', true) +
  wire('vector', 'M502 497 H552') +
  wire('vector', 'M626 497 H634 V523 H830') +
  wire('store', 'M854 388 H906') +
  wire('cacheAccess', 'M854 470 H868 V358 H906') +
  wire('bypass', 'M854 156 H1070') +
  wire('load', 'M854 327 H906') +
  wire('memory', 'M967 304 V263') +
  wire('load', 'M1028 233 H1070') +
  wire('mmio', 'M854 470 H906') +
  wire('mmio', 'M1028 470 H1070') +
  wire('forward', 'M1048 233 V553 H520 V264 H561') +
  wire('wbResult', 'M1094 156 H1130 V260 H1166') +
  wire('wbLoad', 'M1094 233 H1114 V313 H1166') +
  wire('wbDevice', 'M1094 470 H1130 V370 H1166') +
  wire('write', 'M1202 313 H1248 V594 H459 V397 H438') +
  text(374, 96, 'PC REDIRECT', 'route') +
  text(967, 142, 'ALU RESULT', 'route') +
  text(104, 190, 'PC + 4', 'route') +
  text(457, 279, 'rs1', 'pin') +
  text(457, 359, 'rs2', 'pin') +
  text(618, 278, 'A', 'pin') +
  text(618, 370, 'B', 'pin') +
  text(884, 313, 'RD', 'pin') +
  text(884, 376, 'WR', 'pin') +
  text(686, 542, 'MEM → EX    FORWARD', 'route') +
  text(919, 581, 'REGISTER WRITEBACK', 'route') +
  latches
    .map(
      (
        label,
        i,
      ) => `<g class="unit latch" data-net="stage${i + 1}" transform="translate(${cuts[i + 1]} 0)">
    <rect x="-12" y="130" width="24" height="400" rx="3"/>
    <text transform="translate(0 330) rotate(-90)">${label}</text>
    <path class="clock" d="M-7 530 L0 521 L7 530"/></g>`,
    )
    .join('') +
  unit('fetch', 52, 208, 32, 76, '', '', 'mux') +
  unit('fetch', 111, 216, 86, 60, 'PC', 'Address') +
  unit('predict', 82, 125, 128, 50, 'Predictor', 'BTB') +
  unit('fetch', 98, 324, 112, 64, 'I-MMU', 'Sv32 / TLB') +
  unit('ic', 52, 440, 158, 60, 'I-cache', 'Fetch queue ×4') +
  unit('decode', 316, 130, 122, 52, 'Decoder', 'Control') +
  unit('hold', 316, 205, 122, 40, 'Interlock') +
  unit('reg', 316, 270, 122, 146, 'Register file', '32 × 32') +
  unit('imm', 316, 440, 122, 60, 'Immediate') +
  unit('branch', 611, 133, 144, 46, 'Branch / jump') +
  unit('md', 611, 205, 144, 40, 'Mul / Div') +
  unit('exec forward', 561, 252, 32, 72, '', '', 'mux') +
  unit('operand immediate', 561, 348, 32, 72, '', '', 'mux') +
  unit('alu', 644, 264, 106, 148, 'ALU', '', 'alu') +
  unit('csr', 552, 449, 74, 30, 'CSR') +
  unit('vector', 552, 482, 74, 30, 'Vector') +
  unit('address', 654, 429, 103, 64, 'D-MMU', 'Sv32 / TLB') +
  unit('memory', 906, 203, 122, 60, 'Load align', 'Byte lanes') +
  unit('dc', 906, 304, 122, 112, 'D-cache', 'LR/SC · AMO') +
  unit('mmio', 906, 440, 122, 60, 'MMIO', 'Uncached') +
  unit('wb', 1166, 217, 36, 192, '', '', 'mux') +
  text(1184, 454, '', 'wbLabel') +
  text(1184, 479, '', 'wbValue') +
  text(108, 303, '', 'probePC') +
  text(683, 186, '', 'probeTarget') +
  text(698, 323, '', 'probeA') +
  text(698, 355, '', 'probeB') +
  text(964, 185, '', 'probeResult') +
  text(967, 428, '', 'probeAddr')

const nets = [...svg.querySelectorAll('[data-net]')].map((el) => [el, el.dataset.net.split(' ')])
const packets = svg.querySelectorAll('.packet')
const label = svg.querySelector('.wbLabel'),
  value = svg.querySelector('.wbValue')
export function renderPipeline(s, h, steps, hex, mnemonic, priorMemory) {
  const cpu = `soc.u_hart${h}.u_cpu.`
  const bit = (name) => high(cpu + name)
  const base = 16 + 8 * h,
    parked = h && !(s[12] & 64)
  const flags = parked ? 0 : s[6 * h],
    p = parked ? 0 : s[base]
  const valid = [p & 1, flags & 2, flags & 4, flags & 8, flags & 131072]
  const id = s[base + 1] & 127,
    ex = s[base + 2] & 127
  const rd = (p >>> 16) & 31
  const imm = (op) => [3, 19, 23, 35, 55, 99, 103, 111].includes(op)
  const reg1 = (op) => [3, 19, 35, 47, 51, 99, 103, 115].includes(op)
  const reg2 = (op) => [35, 47, 51, 99].includes(op)
  const live = {
    fetch: p & 1,
    next: p & 1 && !(flags & 4096),
    predict: flags & 4096,
    ic: flags & 256 || p & 2,
    response: p & 2,
    decode: valid[1],
    consume: p & 4,
    hold: p & 6144,
    read: valid[1] && bit('u_id.dec_use_rs1'),
    read2: valid[1] && bit('u_id.dec_use_rs2'),
    imm: valid[1] && imm(id),
    exec: valid[2] && reg1(ex),
    operand: valid[2] && reg2(ex),
    immediate: valid[2] && imm(ex),
    alu: valid[2] && [3, 19, 23, 35, 51, 55, 103, 111].includes(ex) && !(flags & 64),
    md: flags & 64,
    vector: flags & 2048,
    csr: flags & 65536 || p & 16384,
    branch: flags & 32 || p & 32768,
    redirect: p & 8224,
    forward: p & 64,
    address: p & 128,
    lookup: p & 8,
    store: !(p & 1024) && bit('dmem_valid') && bit('dmem_we'),
    load: !(p & 1024) && bit('dmem_valid') && (!bit('dmem_we') || bit('dmem_amo_read')),
    mmio: p & 1024,
    dc: flags & 512 || (!(p & 1024) && p & 768),
    memory: !(p & 1024) && p & 256,
    bypass: valid[3] && !(p & 1792) && s[6 * h + 4] !== 0,
    wb: p & 16,
    write: p & 16,
  }
  live.cacheAccess = live.load || live.store
  live.memory = live.load
  live.dc = live.dc || live.cacheAccess
  for (const [id, enabled, name] of [
    ['PC', live.fetch, 'fetch_pc'],
    ['Target', live.redirect, 'ex_redirect_pc'],
    ['A', live.alu, 'u_ex.ex_alu_a'],
    ['B', live.alu, 'u_ex.ex_alu_b'],
    ['Result', live.bypass, 'exmem_wbval'],
    ['Addr', live.cacheAccess || live.mmio, 'dmem_addr'],
  ])
    svg.querySelector('.probe' + id).textContent = enabled ? word(cpu + name) : ''
  live.wbDevice = live.write && priorMemory & 1024
  live.wbLoad = live.write && !live.wbDevice && priorMemory & 256
  live.wbResult = live.write && !live.wbLoad && !live.wbDevice
  live.reg = live.read || live.read2 || live.write
  valid.forEach((v, i) => {
    live['stage' + i] = v
    packets[i].textContent = !v
      ? '—'
      : i === 0
        ? hex(s[h * 6 + 1])
        : i === 4
          ? live.write
            ? `x${rd}  ←  ${hex(s[base + 7])}`
            : 'No GPR write'
          : `${hex(s[base + 3 + i])}   ${mnemonic(s[base + i])}`
  })
  for (const [el, keys] of nets) {
    el.classList.toggle(
      'lit',
      keys.some((k) => live[k]),
    )
    el.classList.toggle(
      'fault',
      !!(keys[0] === 'ic' ? flags & 8192 : keys[0] === 'dc' ? flags & 16384 : 0),
    )
  }
  label.textContent = live.write ? `rd  ·  x${rd}` : 'rd  ·  —'
  value.textContent = live.write ? hex(s[base + 7]) : '—'
  document.querySelector('#cycleLabel').textContent = `Cycle ${steps.toLocaleString()}`
  document.querySelector('#flow').textContent = parked
    ? 'Parked'
    : [
        live.redirect && 'Redirect',
        live.forward && 'Forward',
        p & 2048 && 'Stall',
        p & 4096 && 'Bubble',
        flags & 16 && 'Retire',
        s[12] & 32 && 'Halted',
      ]
        .filter(Boolean)
        .join('  /  ') || 'Single cycle'
}
