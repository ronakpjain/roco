// The two probe banks are packed by HART and PIPE in rtl.sv. Each drawing
// uses a single pre-edge sample so a held packet stays in its real stage.
const svg = document.querySelector('#schematic')
const stages = ['IF   Fetch', 'ID   Decode', 'EX   Execute', 'MEM   Memory', 'WB   Writeback']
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
    ${body ? `<path d="${body}"/>` : `<rect width="${w}" height="${h}" rx="7"/>`}${label}</g>`
}
const marker = (name, color) => `<marker id="${name}" viewBox="0 0 8 8" refX="8" refY="4"
  markerWidth="6" markerHeight="6" orient="auto"><path d="M0 0L8 4L0 8Z" fill="${color}"/></marker>`

svg.innerHTML =
  `<defs>${marker('idle', '#51677e')}${marker('on', '#61eac0')}${marker('ctrl', '#baa2ff')}</defs>` +
  stages
    .map((name, i) => {
      const mid = (cuts[i] + cuts[i + 1]) / 2
      return `<g data-net="stage${i}" class="stage">
      <rect x="${cuts[i] + 5}" y="6" width="${cuts[i + 1] - cuts[i] - 10}" height="68" rx="7"/>
      ${text(mid, 26, name)}${text(mid, 52, '', 'packet')}</g>`
    })
    .join('') +
  // Feedback routes sit outside the forward data lanes.
  wire('redirect', 'M708 126 V93 H34 V208', true) +
  wire('predict', 'M105 157 H46 V208', true) +
  wire('next', 'M94 216 V194 H158 V208') +
  wire('next', 'M197 230 H228 V109 H22 V208') +
  wire('fetch', 'M50 245 H72') +
  wire('fetch', 'M104 273 V315') +
  wire('fetch', 'M104 364 V391') +
  wire('response', 'M186 420 H236') +
  wire('decode', 'M260 420 H281 V157 H311', true) +
  wire('decode', 'M260 420 H320') +
  wire('read', 'M281 276 H315') +
  wire('read2', 'M281 317 H315') +
  wire('consume', 'M438 157 H478', true) +
  wire('hold', 'M378 186 V199 M318 215 H260', true) +
  wire('read', 'M438 276 H478') +
  wire('read2', 'M438 317 H478') +
  wire('imm', 'M437 420 H478') +
  wire('branch', 'M502 157 H635', true) +
  wire('exec', 'M502 276 H552') +
  wire('operand', 'M502 317 H532 V353 H552') +
  wire('immediate', 'M502 420 H520 V380 H552') +
  wire('alu', 'M584 257 H641') +
  wire('alu', 'M584 358 H641') +
  wire('alu', 'M750 305 H830') +
  wire('md', 'M502 210 H643') +
  wire('md', 'M751 210 H808 V285 H830') +
  wire('csr', 'M502 184 H518 V140 H536', true) +
  wire('csr', 'M616 140 H625 V184 H819 V252 H830', true) +
  wire('vector', 'M502 440 H548 V422 H596') +
  wire('vector', 'M689 422 H830') +
  wire('address', 'M787 305 V395') +
  wire('lookup', 'M826 422 H830 M854 422 H879 V317 H907') +
  wire('store', 'M502 317 H540 V461 H811 V382 H830') +
  wire('store', 'M854 382 H894 V348 H907') +
  wire('bypass', 'M854 252 H884 V159 H1070') +
  wire('load', 'M854 305 H907') +
  wire('memory', 'M971 275 V233') +
  wire('load', 'M1036 205 H1052 V273 H1070') +
  wire('mmio', 'M854 382 H894 V422 H907') +
  wire('mmio', 'M1036 422 H1053 V332 H1070') +
  wire('forward', 'M1045 273 V483 H518 V239 H552') +
  wire('wb', 'M1094 159 H1120 V235 H1150') +
  wire('wb', 'M1094 273 H1150') +
  wire('wb', 'M1094 332 H1150') +
  wire('write', 'M1184 283 H1245 V513 H378 V362') +
  text(371, 100, 'REDIRECT', 'route') +
  text(962, 144, 'RESULT', 'route') +
  text(691, 476, 'MEM → EX   FORWARD', 'route') +
  text(920, 527, 'REGISTER WRITEBACK', 'route') +
  latches
    .map(
      (label, i) => `<g class="unit latch" data-net="stage${i + 1}" transform="translate(${cuts[i]} 0)">
    <rect x="-12" y="124" width="24" height="332" rx="5"/>
    <text transform="translate(0 290) rotate(-90)">${label}</text></g>`,
    )
    .join('') +
  unit('fetch', 14, 208, 36, 74, '', '', 'mux') +
  unit('fetch', 72, 216, 64, 57, 'PC') +
  unit('next', 148, 208, 49, 44, '+4') +
  unit('predict', 105, 132, 110, 50, 'Predictor', 'BTB') +
  unit('fetch', 43, 315, 122, 49, 'I-MMU', 'Sv32 / TLB') +
  unit('ic', 22, 391, 164, 58, 'I-cache', 'Fetch queue ×4') +
  unit('decode', 311, 128, 127, 58, 'Decoder', 'Control') +
  unit('hold', 318, 199, 116, 33, 'Interlock') +
  unit('reg', 315, 247, 123, 115, 'Registers', '32 × 32') +
  unit('imm', 320, 396, 117, 48, 'Immediate') +
  unit('csr', 536, 118, 80, 44, 'CSR') +
  unit('branch', 635, 126, 146, 48, 'Branch / jump') +
  unit('md', 643, 190, 108, 40, 'Mul / Div') +
  unit('exec', 552, 222, 32, 71, '', '', 'mux') +
  unit('operand immediate', 552, 328, 32, 70, '', '', 'mux') +
  unit('alu', 641, 239, 109, 132, 'ALU', '', 'alu') +
  unit('vector', 596, 398, 93, 48, 'Vector') +
  unit('address', 714, 395, 112, 54, 'D-MMU', 'Sv32 / TLB') +
  unit('memory', 907, 177, 129, 56, 'Load align', 'Byte lanes') +
  unit('dc', 907, 275, 129, 92, 'D-cache', 'LR/SC · AMO') +
  unit('mmio', 907, 396, 129, 52, 'MMIO', 'Uncached') +
  unit('wb', 1150, 201, 34, 164, '', '', 'mux') +
  text(1170, 395, '', 'wbLabel') +
  text(1170, 420, '', 'wbValue')

const nets = [...svg.querySelectorAll('[data-net]')].map((el) => [el, el.dataset.net.split(' ')])
const packets = svg.querySelectorAll('.packet')
const label = svg.querySelector('.wbLabel'),
  value = svg.querySelector('.wbValue')
export function renderPipeline(s, h, steps, hex, mnemonic) {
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
    read: valid[1] && reg1(id),
    read2: valid[1] && reg2(id),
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
    store: p & 512,
    load: p & 256,
    mmio: p & 1024,
    dc: flags & 512,
    memory: p & 256,
    bypass: valid[3] && !(p & 1792) && s[6 * h + 4] !== 0,
    wb: valid[4],
    write: p & 16,
  }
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
