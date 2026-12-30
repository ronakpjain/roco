// Baku / Blender: millivolt relief of KiCad In3, looking from the front.
// Run with pcb/build as root. Both inputs must use the 30 µm DC mesh.
await ba.session.reset({width:2400,height:1440,fps:24})
const scene = C.scene
const angle = 0.80, ca = Math.cos(angle), sa = Math.sin(angle)
const cam = D.objects.new("Field camera", D.cameras.new("Orthographic"))
scene.collection.objects.link(cam)
cam.data.type = "ORTHO"
cam.data.ortho_scale = 80
cam.data.clip_end = 300
cam.rotation_euler = [angle, 0, 0]
cam.location = [0, -100 * sa, 100 * ca]
scene.camera = cam
scene.render.resolution_x = 2400
scene.render.resolution_y = 1440
scene.render.resolution_percentage = 100
scene.render.engine = "CYCLES"
scene.cycles.samples = 24
scene.cycles.use_denoising = false
scene.view_settings.view_transform = "Standard"
scene.world = D.worlds.new("Midnight")
scene.world.use_nodes = true
scene.world.node_tree.nodes.get("Background").inputs[0].default_value = [.004,.009,.021,1]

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
const white = ink("Paper", [.84,.92,1])
const muted = ink("Slate", [.35,.52,.68])
const accent = ink("Mint", [.12,.93,.73])
const lines = ink("Grid", [.038,.077,.125])
const side = ink("Skirt", [.035,.085,.14])
const ramp = [[.03,.14,.98],[.02,.72,.98],[.02,.94,.59],[.96,.86,.12],[1,.28,.055],[.98,.045,.12]]
const palette = Array.from({length: 101}, (_, i) => {
  const t = i/20, k = Math.min(4,Math.floor(t))
  return ink(`Level ${i}`, ramp[k].map((a,j) => a + (t-k)*(ramp[k+1][j]-a)))
})
function object(name, data, material) {
  const ob = D.objects.new(name, data)
  scene.collection.objects.link(ob)
  if (material) data.materials.append(material)
  return ob
}
function label(str,x,y,size,material=white,align="LEFT") {
  const data = D.curves.new(str, "FONT")
  data.body = str
  data.size = size
  data.align_x = align
  data.align_y = "CENTER"
  const ob = object(str,data,material)
  ob.parent = cam
  ob.location = [x,y,-50]
}
function bar(x,y,w,h,m,rotation=0) {
  const mesh = D.meshes.new("Rule")
  mesh.from_pydata([[0,0,0],[w,0,0],[w,h,0],[0,h,0]],[],[[0,1,2,3]])
  const ob = object("Rule",mesh,m)
  ob.parent = cam
  ob.location = [x,y,-51]
  ob.rotation_euler = [0,0,rotation]
}
async function field(folder, offset, title) {
  const data = fs.read_bytes(folder+"/PWR.npy")
  if (data.length !== 128 + 8*2502*2502) throw Error("Expected 30 µm grid")
  const a = new Float64Array(data.buffer,data.byteOffset+128,2502*2502)
  const drops = JSON.parse(fs.read(folder+"/drops.json"))["+1V1"]
  const mesh = D.meshes.new(title)
  const ob = object(title,mesh)
  for (const m of [...palette,side,lines]) mesh.materials.append(m)
  const xyz=[], faces=[], ids=[]
  const point = (x,y,z) => { xyz.push(x,y,z); return xyz.length/3-1 }
  const quad = (a,b,c,d,id) => { faces.push(a,b,c,d); ids.push(id) }
  for(let i=-15;i<=15;i+=3) {
    quad(point(i,-15,0),point(i+.022,-15,0),point(i+.022,15,0),point(i,15,0),102)
    quad(point(-15,i,0),point(15,i,0),point(15,i+.022,0),point(-15,i+.022,0),102)
  }
  // Omit cells along voids. Join only adjacent samples of the same sheet.
  const grid = new Int32Array(2502*2502).fill(-1)
  const step=2, dx=step*2502
  for(let x=680;x<1630;x+=step) for(let y=400;y<1350;y+=step) {
    const i=x*2502+y
    if(a[i]>=0) grid[i]=point(.03*x-34.6,26-.03*y,.42+.23*a[i])
  }
  function wall(u,v) {
    quad(u,v,point(xyz[3*v],xyz[3*v+1],.03),point(xyz[3*u],xyz[3*u+1],.03),101)
  }
  for(let x=680;x<1630;x+=step) for(let y=400;y<1350;y+=step) {
    const i=x*2502+y, p=grid[i], q=grid[i+dx], r=grid[i+dx+step], s=grid[i+step]
    if(Math.min(p,q,r,s)<0) continue
    quad(p,s,r,q,Math.min(100,Math.round(100*a[i]/35)))
    if(grid[i-dx]<0 || grid[i-dx+step]<0) wall(p,s)
    if(grid[i+2*dx]<0 || grid[i+2*dx+step]<0) wall(r,q)
    if(grid[i-step]<0 || grid[i+dx-step]<0) wall(q,p)
    if(grid[i+2*step]<0 || grid[i+dx+2*step]<0) wall(s,r)
  }
  await bulk.mesh_upload({object:ob.name,positions:new Float32Array(xyz),
    face_vertices:new Int32Array(faces),face_sizes:new Int32Array(ids.length).fill(4),
    material_indices:new Int32Array(ids)})
  ob.location=[offset,-3.4,0]
  ob.rotation_euler=[0,0,-.28]
  label(title,offset-17.4,15.55,1.12,muted)
  label(drops.U1.toFixed(2)+" mV",offset+17.4,15.55,1.55,white,"RIGHT")
  label("L1   /   source",offset-16,5.8,1.02)
  bar(offset-14.7,4.95,4.99,.055,muted,-.92)
  label("U1   /   FPGA",offset+6.5,8.85,1.02)
  const dy=11.5-.165*(drops.U1-1)
  bar(offset+7,8,Math.hypot(3.8,dy),.055,muted,Math.atan2(-dy,-3.8))
  label("R50 to worst ball     "+(drops.U1-drops.R50).toFixed(2)+" mV",offset,-16.1,1.2,white,"CENTER")
  return drops.U1
}
const old = await field(params.before,-19.8,"BEFORE    /    NARROW FEED")
const now = await field("si",19.8,"AFTER    /    WIDER FEED")
label("ROCO    /    POWER INTEGRITY", -37.2,22.1,.96,accent)
label("FPGA core supply drop", -37.2,19.8,2.25)
label("In3 copper    /    1.50 A at U1    /    30 µm mesh",37.2,20.25,1.13,muted,"RIGHT")
bar(-37.2,17.6,74.4,.038,lines)
bar(-37.2,-18,74.4,.038,lines)
label("Height and color: drop from L1", -37.2,-20.25,1.15)
label("Panel values include vias to the worst U1 ball. Ground return excluded.", -37.2,-22.1,.86,muted)
for(let i=0;i<=100;i++) bar(5+i*.318,-20.6,.32,.68,palette[i])
for(let i=0;i<=5;i++) label(String(7*i)+(i===5?" mV":""),5+i*6.36,-21.94,.95,muted,"CENTER")
// Animation for the video take: panels grow from flat to full relief
// over frames 1-72 while the ortho camera pushes in, then hold.
// Render frames 1-120 for the 5 s video; frame 120 is the still.
scene.frame_start = 1
scene.frame_end = 120
for (const title of ["BEFORE    /    NARROW FEED", "AFTER    /    WIDER FEED"]) {
  const ob = D.objects.get(title)
  ob.scale = [1, 1, 0.02]
  ob.keyframe_insert("scale", {index: 2, frame: 1})
  ob.scale = [1, 1, 1]
  ob.keyframe_insert("scale", {index: 2, frame: 72})
  ob.keyframe_insert("scale", {index: 2, frame: 120})
}
cam.data.ortho_scale = 88
cam.data.keyframe_insert("ortho_scale", {frame: 1})
cam.data.ortho_scale = 80
cam.data.keyframe_insert("ortho_scale", {frame: 120})
scene.frame_set(120)
C.view_layer.update()
return {old,now}
