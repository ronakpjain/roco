import { attach, high, inspectScope, refresh, record } from './signals.js'
import { openWires, updateWires } from './detail.js'
export { attach, record }

const $ = (id) => document.getElementById(id)
const svg = $('system')
let bank = 0,
  view = 'system'
const box = (key, scope, x, y, w, h, title, detail = '', query = '') => `
  <g class="module" data-key="${key}" data-scope="${scope}" data-query="${query}"
    tabindex="0" role="button" aria-label="Inspect ${title}" transform="translate(${x} ${y})">
    <title>${scope} · Inspect signals</title><rect width="${w}" height="${h}" rx="7"/>
    <circle cx="12" cy="12" r="3"/>
    <text x="${w / 2}" y="${h / 2 - (detail ? 10 : 0)}">${title}</text>
    ${detail ? `<text class="detail" x="${w / 2}" y="${h / 2 + 12}">${detail}</text>` : ''}
  </g>`
const line = (key, d) => `<path class="link" data-key="${key}" d="${d}"/>`
const portNames = ['I-cache', 'D-cache', 'Sv32 PTW', 'MMIO']
const ports = ['i', 'd', 'ptw', 'mmio']
const channels = ['ar', 'r', 'aw', 'w', 'b']
const masters = ['i0', 'd0', 'boot', 'ptw0', 'mmio0', 'i1', 'd1', 'ptw1', 'mmio1']
const busPorts = [...masters.map((_, i) => 'm' + i), 's0', 's1']
// Each channel comes directly from the xbar's packed port and ready input.
const matrix = busPorts
  .map((port, i) => {
    const x = 239 + 92 * i
    return `<g class="portCell" tabindex="0" role="button" aria-label="Inspect AXI ${port}"
    data-scope="soc.u_xbar" data-query="${port}_" transform="translate(${x} 0)">
    <rect x="-44" y="254" width="88" height="48" rx="5"/>
    <text class="port" x="0" y="266">${port.toUpperCase()}</text>
    ${channels.map((ch, j) => `<text data-channel="${port}_${ch}" x="${(j - 2) * 17}" y="287">${ch.toUpperCase()}</text>`).join('')}
    </g>`
  })
  .join('')
const hart = (h, x) => {
  const root = `soc.u_hart${h}`
  const modules = ['u_icache', 'u_dcache', 'u_cpu.u_mmu', 'u_mmio_axi']
  return `<g transform="translate(${x} 0)">
    <rect class="domain" width="504" y="13" height="198" rx="12"/>
    ${box(`core${h}`, root + '.u_cpu', 14, 27, 476, 72, `HART ${h}   /   RV32IMA · Zicsr · Vector`, 'PC')}
    ${ports
      .map((prefix, i) => {
        const mid = 72 + i * 120
        const key = prefix + h
        const id = (h ? [5, 6, 7, 8] : [0, 1, 3, 4])[i]
        return (
          line(key, `M${mid} 99V124`) +
          line('bus' + id, `M${mid} 193V250`) +
          box(
            key,
            root + '.' + modules[i],
            mid - 53,
            124,
            106,
            69,
            portNames[i],
            ['2 KiB', '4 KiB', 'Walker', 'Uncached'][i],
          ) +
          `<text class="port" x="${mid + 17}" y="231">M${id}</text>`
        )
      })
      .join('')}
  </g>`
}
svg.innerHTML =
  hart(0, 18) +
  hart(1, 758) +
  line('hub', 'M522 65 H551 M729 65 H758') +
  line('fence', 'M522 121 H551 M729 121 H758') +
  line('bus2', 'M640 211 V250') +
  box('hub', 'soc.u_hub', 551, 36, 178, 55, 'Coherence hub', 'Snoop · invalidate') +
  box('fence', 'soc.u_fence', 551, 101, 178, 40, 'Fence controller') +
  box('boot', 'soc.u_boot_axi', 551, 156, 178, 55, 'Boot AXI', 'M2 · loader') +
  box('xbar', 'soc.u_xbar', 18, 250, 1244, 56, '', '') +
  `<g class="busTitle"><text x="104" y="268">AXI4 crossbar</text><text class="detail" x="104" y="289">9 IN   /   2 OUT</text></g>` +
  matrix +
  `<rect class="domain" x="18" y="320" width="460" height="226" rx="12"/>` +
  line('ctrl', 'M360 395 V423') +
  line('dram', 'M264 453 H235') +
  line('cdc', 'M235 366 H264') +
  line('ram', 'M205 306 V337') +
  box('ram', 'soc.u_mem_cdc', 34, 337, 201, 58, 'S0   /   Clock bridge', '48 → 96 MHz') +
  box('cdc', 'soc.u_sdram_axi', 264, 337, 197, 58, 'SDRAM adapter', 'AXI slave') +
  box('ctrl', 'soc.u_sdram', 264, 423, 197, 60, 'SDRAM controller', 'ACT · CAS · REF') +
  box('dram', 'ram', 34, 423, 201, 60, 'SDR SDRAM', '32 MiB · ×16') +
  `<text class="caption" x="248" y="515">0x10000000   —   0x11FFFFFF</text>` +
  line('apb', 'M880 306 V336') +
  box(
    'apb',
    'soc.u_apb',
    506,
    336,
    756,
    54,
    'S1   /   AXI4 → APB4',
    '0x80000000   ·   low 16-bit decode',
  ) +
  line('periph', 'M688 390 V416') +
  line('flash', 'M1156 390 V416') +
  line('uart', 'M588 469 V496') +
  line('boot', 'M766 469 V496') +
  line('loader', 'M871 521 H902') +
  line('flash', 'M1156 469 V496') +
  box(
    'periph',
    'soc.u_peripherals',
    506,
    416,
    365,
    53,
    'APB register bank',
    'GPIO · timer · IRQ · mailbox · tohost',
  ) +
  box('uart', 'soc.u_uart', 506, 496, 166, 50, 'UART', '115200 baud') +
  box('boot', 'soc.u_boot_ctrl', 688, 496, 183, 50, 'Boot control', 'Reset · release') +
  box('loader', 'soc.u_boot', 902, 496, 138, 50, 'UART loader', 'Preloaded') +
  box('flash', 'soc.u_flash_subsys', 1064, 416, 198, 53, 'SPI controller', 'Flash boot · MMIO') +
  box('chip', 'flash', 1064, 496, 198, 50, 'SPI NOR', '1 MiB slot') +
  line('loader', 'M971 496 V444 H1064') +
  line('loader', 'M672 521 H678 V555 H971 V546')

const units = {
  fetch: 'u_if',
  next: 'u_if',
  predict: 'u_bp',
  ic: '../u_icache',
  decode: 'u_id.u_decoder',
  hold: 'u_scoreboard',
  reg: 'u_id.u_regfile',
  imm: 'u_id.u_decoder',
  branch: 'u_ex.u_branch_compare',
  md: 'u_ex',
  exec: 'u_ex',
  operand: 'u_ex',
  alu: 'u_ex.u_alu',
  csr: 'u_ex.u_csr',
  vector: 'u_vec',
  address: 'u_mmu',
  memory: 'u_mem',
  dc: '../u_dcache',
  mmio: '../u_mmio_axi',
  wb: 'u_wb',
  stage1: 'u_if',
  stage2: 'u_id',
  stage3: 'u_ex',
  stage4: 'u_mem',
}
for (const g of document.querySelectorAll('#schematic .unit')) {
  const key = g.dataset.net.split(' ')[0]
  g.dataset.scope = key
  g.setAttribute('tabindex', '0')
  g.setAttribute('role', 'button')
  g.setAttribute('aria-label', 'Inspect ' + g.textContent.trim())
}
function select(el) {
  if (!el) return
  const key = el.dataset.scope
  const suffix = units[key]
  const root = `soc.u_hart${bank}`
  const scope = !suffix
    ? key
    : suffix.startsWith('../')
      ? root + '.' + suffix.slice(3)
      : root + '.u_cpu.' + suffix
  document.querySelectorAll('.picked').forEach((g) => g.classList.remove('picked'))
  el.classList.add('picked')
  $('probe').hidden = true
  $('wiring').hidden = false
  openWires(bank, scope, el.dataset.query || '')
  $('wiring').scrollIntoView({ block: 'start', behavior: 'smooth' })
}
const canvas = svg.parentElement
canvas.onclick = (e) => select(e.target.closest('[data-scope]'))
canvas.onkeydown = (e) => {
  if (e.key === 'Enter' || e.key === ' ') {
    e.preventDefault()
    select(e.target.closest('[data-scope]'))
  }
}
function show(name) {
  view = name
  svg.style.display = view === 'system' ? 'block' : 'none'
  $('schematic').style.display = view === 'core' ? 'block' : 'none'
  $('lanes').hidden = view !== 'core'
  canvas.hidden = view === 'net' || view === 'detail'
  $('wiring').hidden = !(view === 'detail' || view === 'core')
  if (!$('wiring').hidden) {
    openWires(bank)
    updateWires(bank)
  }
  for (const n of ['net', 'core', 'system', 'detail'])
    $(n + 'View').setAttribute('aria-pressed', String(view === n))
  if (view === 'net') inspectScope('', '', false)
  else $('probe').hidden = true
}
for (const n of ['system', 'core', 'net', 'detail']) $(n + 'View').onclick = () => show(n)
$('closeProbe').onclick = () => show(view === 'net' ? 'system' : view)
show(view)
const elements = [...svg.querySelectorAll('[data-key]')]
const cells = [...svg.querySelectorAll('[data-channel]')]
const busy = (prefix) => channels.some((c) => high(`soc.${prefix}_${c}.valid`))
export function update(s, h, hex) {
  bank = h
  updateWires(h)
  refresh()
  if (view !== 'system') return
  const f = s[12]
  const lit = {
    hub: f & 4,
    fence: high('soc.core0_fence_req') || high('soc.core1_fence_req'),
    boot: busy('boot') || high('soc.boot_mem_req'),
    loader: high('soc.boot_mem_req'),
    xbar: f & 2,
    ram: busy('ram'),
    cdc: busy('mem_ram'),
    ctrl: high('soc.c_req') || high('soc.c_rvalid') || high('soc.c_wvalid'),
    dram: f & 1,
    apb: f & 8 || busy('periph'),
    periph: f & 8 && !high('soc.flash_mmio'),
    uart: high('soc.u_uart.tx_busy') || high('soc.uart_rx_valid'),
    flash: high('soc.flash_mmio') || high('soc.flash_active'),
    chip: !high('soc.flash_cs_n'),
  }
  for (let i = 0; i < 2; i++) {
    const flags = s[6 * i],
      parked = i && !(f & 64)
    lit['core' + i] = !parked && flags & 31
    svg.querySelector(`[data-key="core${i}"] .detail`).textContent = parked
      ? 'Parked · waiting for release'
      : `PC  ${hex(s[i * 6 + 1])}    /    ${flags & 16 ? 'Retire ' + hex(s[i * 6 + 3]) : s[16 + i * 8] & 2048 ? 'Stalled' : 'Running'}`
    lit['i' + i] = !parked && flags & 256
    lit['d' + i] = !parked && flags & 512
  }
  for (const cell of cells) {
    const key = cell.dataset.channel
    const path = 'soc.u_xbar.' + key
    const valid = high(path + '.valid')
    const ready = high(path + '_ready')
    cell.classList.toggle('transfer', !!(valid && ready))
    cell.classList.toggle('pending', !!(valid && !ready))
    if (valid && key.startsWith('m')) {
      const id = Number(key[1])
      lit['bus' + id] = lit[masters[id]] = lit.xbar = true
    }
  }
  for (const el of elements) {
    const key = el.dataset.key
    el.classList.toggle('lit', !!lit[key])
    if (/^[id]\d$/.test(key))
      el.classList.toggle('fault', !!(s[6 * Number(key[1])] & (key[0] === 'i' ? 8192 : 16384)))
  }
}
