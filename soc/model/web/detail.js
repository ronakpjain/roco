import { catalog, word, inspectScope } from './signals.js'

const $ = (id) => document.getElementById(id)
const topology = window.rocoBundle
  ? JSON.parse(new TextDecoder().decode(window.rocoBundle.bytes('topology.json')))
  : await (await fetch('topology.json')).json()
const sources = new Map(),
  sinks = new Map(),
  ports = new Map()
const { names, direction, modules } = topology
for (const [i, dir] of Object.entries(direction)) ports.set(names[i], dir)
for (const [i, inputs] of Object.entries(topology.input)) {
  const dst = names[i]
  sources.set(
    dst,
    inputs.map((j) => names[j]),
  )
  for (const j of inputs) {
    const src = names[j]
    if (!sinks.has(src)) sinks.set(src, [])
    sinks.get(src).push(dst)
  }
}

const regions = [
  'All signals',
  'Fetch',
  'Decode',
  'Execute',
  'Memory',
  'Writeback',
  'Core control',
  'Cache & AXI',
  'SoC & devices',
]
const lane = (net) => {
  const rel = net.scope.replace(/^soc\.u_hart[01]\.?/, '')
  if (rel === net.scope) return 8
  if (!rel.startsWith('u_cpu')) return 7
  const part = rel.split('.')[1]
  if (['u_if', 'u_bp'].includes(part)) return 1
  if (['u_id', 'u_scoreboard'].includes(part)) return 2
  if (['u_ex', 'u_vec', 'u_redirect'].includes(part)) return 3
  if (['u_mem', 'u_mmu'].includes(part)) return 4
  if (part === 'u_wb') return 5
  if (/^(if_|fetch_|imem_)/.test(net.name)) return 1
  if (/^(dec_|idex_)/.test(net.name)) return 2
  if (/^(ex_|exmem_)/.test(net.name)) return 3
  if (/^(mem_|dmem_)/.test(net.name)) return 4
  if (/^(wb_|memwb_)/.test(net.name)) return 5
  return 6
}
let bank = 0,
  selected = '',
  rows = [],
  history = [],
  watched = [],
  previous = new Map(),
  ready = false
const pageSize = 12
let page = 0
const lanes = $('lanes')
const primarySignals = [
  ['fetch_pc', 'if_valid', 'if_instr', 'if_pred_taken', 'imem_req'],
  ['idex_valid', 'idex_pc', 'idex_instr', 'idex_rs1', 'idex_rs2'],
  ['exmem_valid', 'exmem_pc', 'exmem_instr', 'exmem_alu', 'ex_redirect_en'],
  ['dmem_valid', 'dmem_addr', 'dmem_we', 'dmem_wdata', 'dmem_ready'],
  ['memwb_valid', 'wb_we', 'wb_rd', 'wb_data', 'memwb_data'],
]
let laneBank = -1,
  lanesDrawn = []
function buildLanes(h) {
  laneBank = h
  const groups = Array.from({ length: 5 }, () => [])
  for (const net of catalog().values()) {
    if (!net.scope.startsWith(`soc.u_hart${h}`)) continue
    let stage = lane(net)
    // Local interconnect, shared controls and cache signals live alongside
    // their consumers. The exact qualified instance is retained on each row.
    if (stage === 6) stage = /priv|trap|csr|redirect|vec/.test(net.name) ? 3 : 2
    if (stage === 7) stage = /icache|imem|u_i_axi/.test(net.path) ? 1 : 4
    groups[stage - 1].push(net)
  }
  lanes.innerHTML = groups
    .map(
      (group, i) => `<div class="bundle">
    <div>${regions[i + 1]} <small>${group.length}</small></div>
    <div class="bundleRows"></div>
    <div class="pager"><button aria-label="Previous ${regions[i + 1]} signals">‹</button>
    <span></span><button aria-label="Next ${regions[i + 1]} signals">›</button></div></div>`,
    )
    .join('')
  lanesDrawn = groups.map((group, i) => {
    const order = primarySignals[i].map((name) => `soc.u_hart${h}.u_cpu.${name}`)
    const rank = (n) => (order.includes(n.path) ? order.indexOf(n.path) : order.length)
    group.sort((a, b) => rank(a) - rank(b))
    const rail = lanes.children[i].querySelector('.bundleRows')
    const [prev, range, next] = lanes.children[i].lastElementChild.children
    const binding = { elements: [] }
    let start = 0
    const draw = () => {
      const end = Math.min(start + 5, group.length)
      prev.disabled = start === 0
      next.disabled = end === group.length
      range.textContent = `${start + 1}–${end}`
      rail.innerHTML = group
        .slice(start, end)
        .map(
          (n) => `<button
        title="${esc(n.path)}" data-branch="${esc(n.path)}">
        <small>${esc(relative(n.scope))} · ${n.width}b</small>
        <span>${esc(n.name)}</span><code></code></button>`,
        )
        .join('')
      binding.elements = [...rail.children]
      updateBundle(binding)
    }
    prev.onclick = () => {
      start -= 5
      draw()
    }
    next.onclick = () => {
      start += 5
      draw()
    }
    draw()
    return binding
  })
}
function updateBundle(binding) {
  for (const el of binding.elements) {
    const path = el.dataset.branch
    const v = word(path)
    const code = el.lastElementChild
    el.classList.toggle('activeLine', v === '1' || (code.textContent !== '' && code.textContent !== v))
    el.classList.toggle('chosenLine', path === selected)
    code.textContent = v
  }
}
lanes.onclick = (e) => {
  const target = e.target.closest('[data-branch]')
  if (!target) return
  const net = catalog().get(target.dataset.branch)
  region.value = '0'
  search.value = net.scope + '.'
  filter(false)
  focus(net.path)
  lanesDrawn.forEach(updateBundle)
  $('connections').scrollIntoView({ block: 'nearest', behavior: 'smooth' })
}
const region = $('region'),
  search = $('findNet'),
  list = $('wireList')
region.replaceChildren(...regions.map((s, i) => new Option(s, String(i))))
const relative = (path) => path.replace(`soc.u_hart${bank}.u_cpu.`, '').replace(`soc.u_hart${bank}.`, '')
const esc = (s) =>
  s.replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;')
function ends(map, path) {
  return (map.get(path) || []).filter((p) => catalog().has(p))
}
function terminal(path, cls = '') {
  const net = catalog().get(path)
  const suffix = net.dims.map(([low]) => `[${low}]`).join('')
  return `<button class="terminal ${cls}" data-wire="${esc(path)}" title="${esc(path)}">
    <span>${esc(relative(net.scope))}</span>
    <strong>${esc(net.name + suffix)}</strong>
    <code data-value="${esc(path)}"></code>${cls ? `<small>${ports.get(path) || 'INTERNAL'} · ${net.width} BIT${net.dims.length ? ' · ARRAY' : ''}</small>` : ''}</button>`
}
function connect() {
  const graph = $('connections')
  const center = graph.querySelector('.chosen')
  if (!center || !graph.clientWidth) return
  const { left, top } = graph.getBoundingClientRect()
  const vertical = matchMedia('(max-width:760px)').matches
  function point(el, out) {
    const rect = el.getBoundingClientRect()
    return vertical
      ? [rect.left + rect.width / 2 - left, (out ? rect.bottom : rect.top) - top]
      : [(out ? rect.right : rect.left) - left, rect.top + rect.height / 2 - top]
  }
  graph.querySelector('svg').innerHTML = [...graph.querySelectorAll('.branches button')]
    .map((btn) => {
      const from = btn.closest('.incoming') ? btn : center
      const to = from === center ? btn : center
      const [x, y] = point(from, true),
        [u, v] = point(to, false)
      const m = (x + u) / 2,
        n = (y + v) / 2
      const curve = vertical ? `${x} ${n} ${u} ${n}` : `${m} ${y} ${m} ${v}`
      return `<path d="M${x} ${y} C${curve} ${u} ${v}"/><circle cx="${u}" cy="${v}" r="3"/>`
    })
    .join('')
}
new ResizeObserver(connect).observe($('connections'))
function focus(path, remember = true) {
  if (!catalog().has(path)) return
  if (remember && selected && selected !== path) history.push(selected)
  selected = path
  $('backNet').disabled = !history.length
  const net = catalog().get(path)
  const before = ends(sources, path),
    after = ends(sinks, path)
  const center = terminal(path, 'chosen')
  const wing = (items, title, side) => `<div class="wing ${side}">
    <div>${title} · ${items.length}</div><div class="branches"></div>
    ${items.length > 4 ? `<div class="pager"><button aria-label="Previous ${title}">‹</button><span></span><button aria-label="Next ${title}">›</button></div>` : ''}</div>`
  $('connections').innerHTML =
    '<svg aria-hidden="true"></svg>' +
    wing(before, 'Inputs & controls', 'incoming') +
    `<div class="focus"><span>${esc(modules[net.scope] || net.scope)}</span>${center}</div>` +
    wing(after, 'Destinations', 'outgoing')
  for (const [i, items] of [before, after].entries()) {
    const branch = $('connections').querySelectorAll('.branches')[i]
    const pager = branch.nextElementSibling
    let start = 0
    const draw = () => {
      branch.innerHTML =
        items
          .slice(start, start + 4)
          .map((p) => terminal(p))
          .join('') || '<small>No mapped edge</small>'
      if (pager) {
        const [prev, range, next] = pager.children
        prev.disabled = start === 0
        next.disabled = start + 4 >= items.length
        range.textContent = `${start + 1}–${Math.min(start + 4, items.length)}`
        prev.onclick = () => {
          start -= 4
          draw()
          bindValues()
        }
        next.onclick = () => {
          start += 4
          draw()
          bindValues()
        }
      }
    }
    draw()
  }
  renderRows()
}
function renderRows() {
  const start = page * pageSize
  const visible = rows.slice(start, start + pageSize)
  $('wireCount').textContent = rows.length
    ? `${start + 1}–${start + visible.length} / ${rows.length.toLocaleString()}`
    : 'No matches'
  $('wirePrev').disabled = page === 0
  $('wireNext').disabled = start + pageSize >= rows.length
  list.innerHTML = visible
    .map((n) => {
      const src = ends(sources, n.path),
        dst = ends(sinks, n.path)
      return `<button class="conductor ${n.path === selected ? 'chosen' : ''}" data-wire="${esc(n.path)}" title="${esc(n.path)}">
        <div>${esc(n.name)}${n.dims.map(([l]) => `[${l}]`).join('')}</div>
        <span>${esc(relative(n.scope))}</span><span>${n.width}</span>
        <code data-value="${esc(n.path)}"></code><span>${src.length}</span><span>${dst.length}</span></button>`
    })
    .join('')
  bindValues()
}
function bindValues() {
  watched = Array.from($('wiring').querySelectorAll('[data-value]'))
  updateValues()
  connect()
}
function updateValues() {
  for (const el of watched) {
    const path = el.dataset.value,
      value = word(path)
    const cell = el.closest('button')
    cell.classList.toggle('energized', catalog().get(path).width === 1 && value === '1')
    cell.classList.toggle('transition', previous.has(path) && previous.get(path) !== value)
    el.textContent = value
    el.title = '0x' + value
  }
  for (const el of watched) previous.set(el.dataset.value, el.textContent)
}
function filter(choose = true) {
  const query = search.value.toLowerCase().trim(),
    id = Number(region.value)
  rows = [...catalog().values()].filter(
    (n) =>
      (!id || (lane(n) === id && (id === 8 || n.scope.startsWith(`soc.u_hart${bank}`)))) &&
      n.path.toLowerCase().includes(query),
  )
  page = 0
  $('connections').hidden = !rows.length
  $('pinNet').disabled = !rows.length
  if (choose && rows.length) focus(rows[0])
  else renderRows()
}
export function openWires(h, scope = '', query = '') {
  bank = h
  ready = true
  region.value = '0'
  search.value = scope ? scope + '.' + query : ''
  filter(false)
  const primary = scope ? rows.find((n) => n.scope === scope && n.name === 'result') || rows[0] : null
  focus(primary?.path || `soc.u_hart${h}.u_cpu.u_ex.u_alu.result`)
  if (!scope) {
    page = Math.floor(
      Math.max(
        0,
        rows.findIndex((n) => n.path === selected),
      ) / pageSize,
    )
    renderRows()
  }
}
export function updateWires(h) {
  if ($('wiring').hidden) return
  if (!ready || bank !== h) openWires(h)
  else updateValues()
  if (!lanes.hidden) {
    if (laneBank !== h) buildLanes(h)
    else lanesDrawn.forEach(updateBundle)
  }
}
$('wirePrev').onclick = () => {
  page--
  renderRows()
}
$('wireNext').onclick = () => {
  page++
  renderRows()
}
search.oninput = region.onchange = () => filter()
$('backNet').onclick = () => focus(history.pop(), false)
$('pinNet').onclick = () => {
  const net = catalog().get(selected)
  inspectScope(net.scope, net.name)
}
$('wiring').onclick = (e) => {
  const row = e.target.closest('[data-wire]')
  if (row) focus(row.dataset.wire)
}
