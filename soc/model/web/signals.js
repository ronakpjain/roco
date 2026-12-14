const $ = (id) => document.getElementById(id)
const pageSize = 10
let heap,
  nets,
  matches,
  page = 0,
  rows = [],
  watches = [],
  tick = 0

// Verilator stores packed values little-endian, with struct members sharing
// their parent's storage. Unpacked arrays are indexed from the lowest bound.
function read(net, index = 0) {
  const { addr, stride, offset, width } = net
  const p = addr + index * stride + (offset >> 3)
  const shift = offset & 7
  if (width === 1) return BigInt((heap[p] >> shift) & 1)
  let value = 0n
  for (let i = Math.ceil((width + shift) / 8) - 1; i >= 0; i--)
    value = (value << 8n) | BigInt(heap[p + i])
  return BigInt.asUintN(width, value >> BigInt(shift))
}

export function high(path) {
  const net = nets.get(path)
  return net && read(net) !== 0n
}
export function catalog() {
  return nets
}
export function word(path) {
  const net = nets.get(path)
  return net
    ? read(net)
        .toString(16)
        .padStart(Math.ceil(net.width / 4), '0')
    : '—'
}

function format(net, value) {
  const base = Number($('radix').value)
  return value
    .toString(base)
    .padStart(base === 16 ? Math.ceil(net.width / 4) : base === 2 ? net.width : 1, '0')
}

export function attach(model) {
  heap = model.HEAPU8
  const p = model._catalog()
  const data = new TextDecoder().decode(heap.subarray(p, heap.indexOf(0, p)))
  nets = new Map()
  const scopes = new Set()
  for (const line of data.trimEnd().split('\n')) {
    const [raw, name, addr, width, stride, offset, ...ranges] = line.split('\t')
    const scope = raw.replace(/^TOP\./, '').replace(/^rtl\./, '')
    const path = `${scope}.${name}`
    const dims = ranges.map((r) => r.split(':').map(Number))
    nets.set(path, {
      path,
      scope,
      name,
      addr: +addr,
      width: +width,
      stride: +stride,
      offset: +offset,
      dims,
    })
    scopes.add(scope)
  }
  $('scope').replaceChildren(
    new Option('All instances', ''),
    ...[...scopes].sort().map((s) => new Option(s, s)),
  )
  $('count').textContent = `${nets.size.toLocaleString()} signals · ${scopes.size} scopes`
  watches = []
  tick = 0
  $('watches').replaceChildren()
  filter()
}

function filter() {
  const scope = $('scope').value
  const query = $('search').value.toLowerCase().trim()
  matches = [...nets.values()].filter(
    (n) => (!scope || n.scope === scope) && n.path.toLowerCase().includes(query),
  )
  page = 0
  display()
}

export function inspectScope(scope = '', query = '', scroll = true) {
  $('probe').hidden = false
  $('scope').value = scope
  $('search').value = query
  filter()
  if (scroll) $('probe').scrollIntoView({ block: 'start', behavior: 'smooth' })
}

function pin(net, index, name) {
  if (watches.some((w) => w.name === name)) return
  const row = document.createElement('div')
  row.className = 'watch'
  row.innerHTML =
    '<button aria-label="Remove watch">×</button><span></span><code></code><canvas width="640" height="30"></canvas>'
  row.querySelector('span').textContent = name
  const watch = {
    net,
    index,
    name,
    row,
    history: [read(net, index)],
    ctx: row.querySelector('canvas').getContext('2d'),
  }
  row.querySelector('button').onclick = () => {
    watches = watches.filter((w) => w !== watch)
    row.remove()
  }
  watches.push(watch)
  $('watches').append(row)
  refresh()
}

function display() {
  const start = page * pageSize
  $('page').textContent = matches.length
    ? `${start + 1}–${Math.min(start + pageSize, matches.length)} / ${matches.length}`
    : 'No matches'
  $('prev').disabled = !page
  $('next').disabled = start + pageSize >= matches.length
  rows = matches.slice(start, start + pageSize).map((net) => {
    const row = document.createElement('div')
    row.className = 'signal'
    row.innerHTML =
      '<button title="Watch the last 64 sampled cycles">+ Pin</button><span></span><small></small><code></code>'
    const path = row.querySelector('span')
    path.textContent = net.path
    const entry = { net, index: 0, code: row.querySelector('code'), row }
    const inputs = net.dims.map(([low, length]) => {
      const input = document.createElement('input')
      input.type = 'number'
      input.min = low
      input.max = low + length - 1
      input.value = low
      input.title = `Index ${low}…${input.max}`
      input.oninput = () => {
        if (inputs.some((el) => !el.checkValidity() || !el.value)) return
        entry.index = inputs.reduce(
          (n, el, i) => n * net.dims[i][1] + Number(el.value) - net.dims[i][0],
          0,
        )
        refresh()
      }
      path.append(input)
      return input
    })
    row.querySelector('small').textContent = net.width + ' bit'
    row.querySelector('button').onclick = () =>
      pin(net, entry.index, net.path + inputs.map((el) => `[${el.value}]`).join(''))
    return entry
  })
  $('nets').replaceChildren(...rows.map((r) => r.row))
  refresh()
}

export function record(cycle) {
  tick = cycle
  for (const w of watches) {
    w.history.push(read(w.net, w.index))
    if (w.history.length > 64) w.history.shift()
  }
}

export function refresh() {
  if ($('probe').hidden) return
  for (const r of rows) {
    const value = read(r.net, r.index)
    r.code.textContent = format(r.net, value)
    r.code.classList.toggle('asserted', r.net.width === 1 && value === 1n)
  }
  for (const { net, history, ctx, row } of watches) {
    row.querySelector('code').textContent = format(net, history.at(-1))
    ctx.canvas.title = `Cycles ${tick - history.length + 1}–${tick}: ${history.map((v) => format(net, v)).join(' ')}`
    ctx.clearRect(0, 0, 640, 30)
    ctx.lineWidth = 2
    ctx.strokeStyle =
      getComputedStyle(document.documentElement).getPropertyValue('--mint').trim() || '#61eac0'
    ctx.beginPath()
    history.forEach((v, i) => {
      const x = (64 - history.length + i) * 10
      if (net.width === 1) {
        const y = v ? 5 : 25
        ctx.lineTo(x, y)
        ctx.lineTo(x + 10, y)
      } else {
        ctx.moveTo(x, 5)
        ctx.lineTo(x + 10, 5)
        ctx.moveTo(x, 25)
        ctx.lineTo(x + 10, 25)
        if (i && v !== history[i - 1]) ctx.lineTo(x, 5)
      }
    })
    ctx.stroke()
  }
}
$('scope').onchange = $('search').oninput = filter
$('radix').onchange = refresh
$('prev').onclick = () => {
  page--
  display()
}
$('next').onclick = () => {
  page++
  display()
}
