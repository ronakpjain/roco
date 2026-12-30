// Baku / Blender: boards-only full-simulation video (no chart cards).
// One continuous camera flight over four stations built from the routed
// board data: the board slab with components and highlighted SDRAM
// traces plus the In3 core-drop relief, the In3 plane split under the
// clock, a 3D waveform wall, and a USB pair with a stackup cutaway.
// Run with pcb/build as root after `make electrical`:
//   ba --session roco-boards script --root "$PWD/build" \
//     --params '{"before":"before/build/si"}' scripts/board_video.js
// then render.sequence frames 1-864 (36 s at 24 fps).
await ba.session.reset({width: 2400, height: 1440, fps: 24})
const scene = C.scene
const angle = 0.80, ca = Math.cos(angle), sa = Math.sin(angle)
const cam = D.objects.new("Field camera", D.cameras.new("Orthographic"))
scene.collection.objects.link(cam)
cam.data.type = "ORTHO"
cam.data.ortho_scale = 95
cam.data.clip_end = 600
cam.rotation_euler = [angle, 0, 0]
cam.location = [0, -100 * sa, 100 * ca]
scene.camera = cam
scene.render.resolution_x = 2400
scene.render.resolution_y = 1440
scene.render.resolution_percentage = 100
scene.render.engine = "CYCLES"
scene.cycles.samples = 16
scene.cycles.use_denoising = false
scene.view_settings.view_transform = "Standard"
scene.world = D.worlds.new("Midnight")
scene.world.use_nodes = true
scene.world.node_tree.nodes.get("Background").inputs[0].default_value = [.004, .009, .021, 1]
scene.frame_start = 1
scene.frame_end = 864

function ink(name, rgb) {
  const m = D.materials.new(name)
  m.diffuse_color = [...rgb, 1]
  m.use_nodes = true
  const nt = m.node_tree
  const em = nt.nodes.new("ShaderNodeEmission")
  em.inputs[0].default_value = [...rgb, 1]
  nt.links.new(em.outputs[0], nt.nodes.get("Material Output").inputs[0])
  return m
}
const white = ink("Paper", [.84, .92, 1])
const muted = ink("Slate", [.45, .62, .78])
const accent = ink("Mint", [.12, .93, .73])
const yellow = ink("Clock", [1, .89, .35])
const orange = ink("Alert", [1, .55, .2])
const red = ink("Read25", [1, .3, .22])
const blue = ink("Read50", [.3, .65, 1])
const slabMat = ink("SolderMask", [.012, .06, .045])
const icMat = ink("IC", [.045, .065, .1])
const icMat2 = ink("IC2", [.08, .11, .17])
const copperMat = ink("Copper", [.72, .42, .2])
const railMats = {
  "+3V3": ink("In3_3V3", [.07, .32, .42]),
  "+2V5": ink("In3_2V5", [.83, .38, .22]),
  "+1V1": ink("In3_1V1", [.5, .42, .85]),
}
const railDefault = ink("In3Other", [.35, .34, .5])
const ramp = [[.03, .14, .98], [.02, .72, .98], [.02, .94, .59], [.96, .86, .12], [1, .28, .055], [.98, .045, .12]]
const palette = Array.from({length: 101}, (_, i) => {
  const t = i / 20, k = Math.min(4, Math.floor(t))
  return ink(`Level ${i}`, ramp[k].map((a, j) => a + (t - k) * (ramp[k + 1][j] - a)))
})
const side = ink("Skirt", [.035, .085, .14])

function link(ob, mat) {
  scene.collection.objects.link(ob)
  if (mat) ob.data.materials.append(mat)
  return ob
}
function box(name, cx, cy, cz, sx, sy, sz, mat) {
  const x = sx / 2, y = sy / 2, z = sz / 2
  const v = [
    [cx - x, cy - y, cz - z], [cx + x, cy - y, cz - z], [cx + x, cy + y, cz - z], [cx - x, cy + y, cz - z],
    [cx - x, cy - y, cz + z], [cx + x, cy - y, cz + z], [cx + x, cy + y, cz + z], [cx - x, cy + y, cz + z],
  ]
  const f = [[0, 3, 2, 1], [4, 5, 6, 7], [0, 1, 5, 4], [1, 2, 6, 5], [2, 3, 7, 6], [3, 0, 4, 7]]
  const mesh = D.meshes.new(name)
  mesh.from_pydata(v, [], f)
  return link(D.objects.new(name, mesh), mat)
}
function textObj(str, loc, size, mat, rotX = 0, parent = null, align = "LEFT") {
  const data = D.curves.new(str, "FONT")
  data.body = str
  data.size = size
  data.align_x = align
  data.align_y = "CENTER"
  const ob = link(D.objects.new(str, data), mat)
  ob.location = loc
  if (rotX) ob.rotation_euler = [rotX, 0, 0]
  if (parent) ob.parent = parent
  return ob
}
// Board coords (mm, KiCad origin) to local station coords centred on the board.
const BX = x => x - 37.5
const BY = y => 37.5 - y
function ribbon(name, segs, width, z, mat, cx = 0, drape = false) {
  const pos = [], faces = []
  const vz = (bx2, by2) => {
    if (!drape) return z
    const ix = Math.round((bx2 - cx + 37.5) / 0.03), iy = Math.round((37.5 - by2) / 0.03)
    const v = (ix >= 0 && ix < 2502 && iy >= 0 && iy < 2502) ? reliefData[ix * 2502 + iy] : -1
    return v >= 0 ? 1.6 + 0.18 * v + 0.35 : z
  }
  for (const [x1, y1, x2, y2] of segs) {
    const ax = cx + BX(x1), ay = BY(y1), bx = cx + BX(x2), by = BY(y2)
    const dx = bx - ax, dy = by - ay, len = Math.hypot(dx, dy) || 1
    const px = -dy / len * width / 2, py = dx / len * width / 2
    const b = pos.length
    pos.push([ax + px, ay + py, vz(ax + px, ay + py)], [ax - px, ay - py, vz(ax - px, ay - py)],
             [bx - px, by - py, vz(bx - px, by - py)], [bx + px, by + py, vz(bx + px, by + py)])
    faces.push([b, b + 1, b + 2, b + 3])
  }
  const mesh = D.meshes.new(name)
  mesh.from_pydata(pos, [], faces)
  return link(D.objects.new(name, mesh), mat)
}
function windows(ob, wins) {
  ob.hide_render = !(wins[0][0] === 1)
  ob.keyframe_insert("hide_render", {frame: 1})
  for (const [s, e] of wins) {
    ob.hide_render = false
    ob.keyframe_insert("hide_render", {frame: s})
    if (e < 864) {
      ob.hide_render = true
      ob.keyframe_insert("hide_render", {frame: e + 1})
    }
  }
}

const board = JSON.parse(fs.read("si/board.json"))
const boardGroup = []
// --- Station 1: board slab, components, SDRAM traces, core relief ------
boardGroup.push(box("Board", 0, 0, 0.8, 75, 75, 1.6, slabMat))
const heights = {U1: 1.2, U10: 1.5, J1: 6, J2: 6, J20: 6, J21: 5, J22: 5}
const major = ["U1", "U10", "U20", "U22", "U30", "U32", "U33", "U53", "U55", "J1", "J20"]
const boxes = {}
for (const net of Object.values(board)) {
  for (const [ref, pin, x, y] of net.pads) {
    if (!major.includes(ref)) continue
    boxes[ref] = boxes[ref] || [1e9, 1e9, -1e9, -1e9]
    const b = boxes[ref]
    b[0] = Math.min(b[0], x); b[1] = Math.min(b[1], y)
    b[2] = Math.max(b[2], x); b[3] = Math.max(b[3], y)
  }
}
for (const [ref, [x0, y0, x1, y1]] of Object.entries(boxes)) {
  const h = heights[ref] || 1.3
  const shrink = ref === "U1" ? 0.62 : 0.8
  boardGroup.push(box(ref, BX((x0 + x1) / 2), BY((y0 + y1) / 2), 1.6 + h / 2,
    Math.max((x1 - x0) * shrink + 1.2, 2), Math.max((y1 - y0) * shrink + 1.2, 2), h, ref === "U1" ? icMat2 : icMat))
}
const compLabels = [
  textObj("U1 · ECP5", [BX(38.5) - 8, BY(29) + 11, 6.5], 3.2, white, 0, null, "CENTER"),
  textObj("U10 · SDRAM", [BX(38.5), BY(10) + 4, 5.5], 2.6, white, 0, null, "CENTER"),
]
const memclk = Object.keys(board).find(n => n.endsWith("/SDRAM_CLK_MEM"))
function netSegs(name, layer = null) {
  return board[name].tracks.filter(t => !layer || t[0] === layer).map(t => [t[2], t[3], t[4], t[5]])
}
const raw = fs.read_bytes("si/PWR.npy")
const reliefData = new Float64Array(raw.buffer, raw.byteOffset + 128, 2502 * 2502)
const tracesGroup = [
  ribbon("CLK", [...netSegs(memclk), ...netSegs("sdram_clk")], 0.55, 3.8, yellow),
  ribbon("DQ9", netSegs("sdram_dq[9]"), 0.55, 3.8, accent),
  ribbon("CAS", netSegs("sdram_cas_n"), 0.55, 3.8, muted),
  ribbon("DQM1", netSegs("sdram_dqm[1]"), 0.55, 3.8, orange),
]

// Core-drop relief on the board (same crop/scale as the still).
const reliefMesh = D.meshes.new("CoreRelief")
const relief = link(D.objects.new("CoreRelief", reliefMesh))
for (const m of [...palette, side]) reliefMesh.materials.append(m)
{
  const xyz = [], faces = [], ids = []
  const point = (x, y, z) => { xyz.push(x, y, z); return xyz.length / 3 - 1 }
  const quad = (a, b, c, d, id) => { faces.push(a, b, c, d); ids.push(id) }
  const grid = new Int32Array(2502 * 2502).fill(-1)
  const step = 2, dx = step * 2502
  for (let x = 680; x < 1630; x += step) for (let y = 400; y < 1350; y += step) {
    const i = x * 2502 + y
    if (reliefData[i] >= 0) grid[i] = point(BX(0.03 * x), BY(0.03 * y), 0.26 * reliefData[i])
  }
  const wall = (u, v) => quad(u, v, point(xyz[3 * v], xyz[3 * v + 1], 0), point(xyz[3 * u], xyz[3 * u + 1], 0), 101)
  for (let x = 680; x < 1630; x += step) for (let y = 400; y < 1350; y += step) {
    const i = x * 2502 + y, p = grid[i], q = grid[i + dx], r = grid[i + dx + step], s = grid[i + step]
    if (Math.min(p, q, r, s) < 0) continue
    quad(p, s, r, q, Math.min(100, Math.round(100 * reliefData[i] / 35)))
    if (grid[i - dx] < 0 || grid[i - dx + step] < 0) wall(p, s)
    if (grid[i + 2 * dx] < 0 || grid[i + 2 * dx + step] < 0) wall(r, q)
    if (grid[i - step] < 0 || grid[i + dx - step] < 0) wall(q, p)
    if (grid[i + 2 * step] < 0 || grid[i + dx + 2 * step] < 0) wall(s, r)
  }
  await bulk.mesh_upload({object: relief.name, positions: new Float32Array(xyz),
    face_vertices: new Int32Array(faces), face_sizes: new Int32Array(ids.length).fill(4),
    material_indices: new Int32Array(ids)})
  relief.location = [0, 0, 1.6]
}
compLabels.push(textObj("21.4 mV", [BX(38.5) + 12, BY(24), 11], 3.4, accent, 0, null, "CENTER"))

// --- Station 2: In3 plane split under the clock -------------------------
const CX2 = 130
const in3Group = [box("BoardIn3", CX2, 0, 0.4, 75, 75, 0.8, slabMat)]
{
  // Rasterized In3 copper (build/in3grid.json from sim_charts.py):
  // concave zone ngons fan-triangulate badly in Blender.
  const grid = JSON.parse(fs.read("in3grid.json"))
  const verts = [], faces = [], matIdx = []
  const mesh = D.meshes.new("In3Planes")
  for (const m of [...grid.rails.slice(0, 3).map(r => railMats[r]), railDefault]) mesh.materials.append(m)
  const s = grid.dx / 2 + 0.02
  grid.cells.forEach((row, j) => row.forEach((v, i) => {
    if (v < 0) return
    const x = CX2 + BX(grid.x0 + (i + 0.5) * grid.dx), y = BY(grid.y0 + (j + 0.5) * grid.dy)
    const b = verts.length
    verts.push([x - s, y - s, 0.95], [x + s, y - s, 0.95], [x + s, y + s, 0.95], [x - s, y + s, 0.95])
    faces.push([b, b + 1, b + 2, b + 3])
    matIdx.push(v)
  }))
  mesh.from_pydata(verts, [], faces)
  mesh.polygons.forEach((p, i) => p.material_index = matIdx[i])
  in3Group.push(link(D.objects.new("In3Planes", mesh)))
}
in3Group.push(ribbon("CLK2", netSegs("sdram_clk", "In2.Cu"), 0.55, 1.5, yellow, CX2))
in3Group.push(ribbon("CAS2", netSegs("sdram_cas_n", "In2.Cu"), 0.55, 1.5, muted, CX2))
in3Group.push(textObj("+2V5 branch removed", [CX2 - 6, BY(19) - 3, 3], 2.6, orange, 0, null, "CENTER"))

// --- Station 3: waveform wall -------------------------------------------
const CX3 = 260
const waveGroup = [box("WavePanel", CX3 + 34, 6.5, 8.5, 76, 1.6, 30, ink("Panel", [.04, .07, .12]))]
for (const [v, name] of [[2.0, "2.0 V"], [0.8, "0.8 V"]]) {
  waveGroup.push(box("Thresh" + v, CX3 + 34, 5.0, 1 + v * 4.6, 72, 0.3, 0.22, muted))
  waveGroup.push(textObj(name, [CX3 - 1, 4.2, 1 + v * 4.6], 2.2, muted, Math.PI / 2, null, "CENTER"))
}
const waveData = JSON.parse(fs.read("wave.json"))
const waveStyles = [
  ["sdram_dq[9]:s04", accent, 433, "DQ9 write · slow 4 mA"],
  ["sdram_dq[9]:read25", red, 447, "DQ9 read · 25 Ω"],
  ["sdram_dq[9]:read50", blue, 461, "DQ9 read · 50 Ω"],
  ["sdram_clk:s08", yellow, 475, "CLK · slow 8 mA"],
]
for (const [key, mat, start, label] of waveStyles) {
  const pts = waveData[key]
  const pos = [], faces = []
  pts.forEach(([t, v], i) => {
    const x = t * 8.5, z = 1 + v * 4.6
    pos.push([x, -0.7, z], [x, 0.7, z])
    if (i) {
      const b = (i - 1) * 2
      faces.push([b, b + 1, b + 3, b + 2])
    }
  })
  const mesh = D.meshes.new(key)
  mesh.from_pydata(pos, [], faces)
  const ob = link(D.objects.new(key, mesh), mat)
  ob.location = [CX3, 4.6, 0]
  ob.scale = [0.02, 1, 1]
  ob.keyframe_insert("scale", {index: 0, frame: start})
  ob.scale = [1, 1, 1]
  ob.keyframe_insert("scale", {index: 0, frame: start + 58})
  waveGroup.push(ob)
  waveGroup.push(textObj(label, [CX3 + 70, 4.2, 21 - waveStyles.findIndex(w => w[0] === key) * 2.6], 2.1, mat, Math.PI / 2, null, "CENTER"))
}

// --- Station 4: USB pair and stackup cutaway ----------------------------
const CX4 = 390
const usbGroup = [box("BoardUSB", CX4, 14, 0.8, 75, 75, 1.6, slabMat)]
usbGroup.push(ribbon("USBP", netSegs("USB_UP_D_P"), 0.55, 1.85, accent, CX4))
usbGroup.push(ribbon("USBN", netSegs("USB_UP_D_N"), 0.55, 1.85, orange, CX4))
usbGroup.push(box("GndPlane", CX4, 16, 0.4, 15, 44, 0.8, copperMat))
usbGroup.push(box("Dielectric", CX4, 16, 3, 15, 44, 4.4, ink("Diel", [.05, .25, .35])))
usbGroup.push(box("TraceP", CX4 + 3, 16, 5.55, 2.7, 44, 0.7, accent))
usbGroup.push(box("TraceN", CX4 - 3, 16, 5.55, 2.7, 44, 0.7, orange))
usbGroup.push(textObj("91.9 Ω outer · 87.0 Ω inner", [CX4, 8, 9.5], 3.2, white, Math.PI / 2, null, "CENTER"))
usbGroup.push(textObj("165 µm gap · cutaway ×20", [CX4, 8, 6.8], 2.0, muted, Math.PI / 2, null, "CENTER"))

// --- Summary labels over the board --------------------------------------
const summaryGroup = [
  textObj("+0.92 ns  WRITE @96", [-19, 30, 16], 3.0, accent, 0, null, "CENTER"),
  textObj("+1.60 ns  READ @96", [19, 30, 16], 3.0, accent, 0, null, "CENTER"),
  textObj("11/11  DC PASS", [-19, -30, 16], 3.0, accent, 0, null, "CENTER"),
  textObj("87 / 92 Ω  USB", [19, -30, 16], 3.0, accent, 0, null, "CENTER"),
]

// --- Segment titles (camera-parented) -----------------------------------
const titles = [
  ["CORE SUPPLY DROP", "In3 copper · 1.5 A at U1 · terrain height = mV from L1"],
  ["SDRAM INTERFACE", "DQ9 and clock paths · U1 to U10 flyover"],
  ["RETURN PLANES", "In2 traces over In3 copper · split under CLK removed"],
  ["BOARD-EDGE WAVEFORMS", "50 Ω lines · thresholds 0.8 / 2.0 V · traces draw on"],
  ["USB PAIR + STACKUP", "odd-mode solve · 165 µm gap"],
  ["SUMMARY", "both profiles pass the model · see pcb/docs/si.md"],
]
const titleSegs = [[1, 144], [145, 288], [289, 432], [433, 576], [577, 720], [721, 864]]
titles.forEach(([t, s], i) => {
  const a = textObj(t, [-28, 16.5, -50], 1.7, white, 0, cam)
  const b = textObj(s, [-28, 14.4, -50], 0.95, muted, 0, cam)
  windows(a, [titleSegs[i]])
  windows(b, [titleSegs[i]])
})

// --- Visibility windows ---------------------------------------------------
for (const ob of boardGroup) windows(ob, [[1, 288], [721, 864]])
for (const ob of compLabels) windows(ob, [[1, 288]])
for (const ob of tracesGroup) windows(ob, [[145, 288]])
windows(relief, [[1, 144]])
for (const ob of in3Group) windows(ob, [[289, 432]])
for (const ob of waveGroup) windows(ob, [[433, 576]])
for (const ob of usbGroup) windows(ob, [[577, 720]])
for (const ob of summaryGroup) windows(ob, [[721, 864]])

// --- Camera flight ---------------------------------------------------------
const flight = [
  [1, 0, 0, 2, 132], [144, 0, 0, 2, 124], [160, 1, 18, 1, 78], [288, 4, 18, 1, 72],
  [304, CX2 + 1, 15, 1, 66], [432, CX2 + 3, 15, 1, 60],
  [448, CX3 + 34, 4.6, 10.5, 102], [576, CX3 + 36, 4.6, 10, 94],
  [592, CX4, 6, 3, 88], [720, CX4 + 3, 6, 3, 80],
  [736, 0, 0, 3, 136], [864, 0, 0, 3, 128],
]
for (const [f, tx, ty, tz, ortho] of flight) {
  cam.location = [tx, ty - 100 * sa, tz + 100 * ca]
  cam.keyframe_insert("location", {frame: f})
  cam.data.ortho_scale = ortho
  cam.data.keyframe_insert("ortho_scale", {frame: f})
}
// Relief grows during the opening segment.
relief.scale = [1, 1, 0.02]
relief.keyframe_insert("scale", {index: 2, frame: 8})
relief.scale = [1, 1, 1]
relief.keyframe_insert("scale", {index: 2, frame: 84})
scene.frame_set(96)
C.view_layer.update()
return {objects: D.objects.length}
