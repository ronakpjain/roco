"""Extract filled power layers and pad geometry for the DC sheet solver."""

import json
from pathlib import Path

import pcbnew as p

root = Path(__file__).resolve().parents[1]
b = p.LoadBoard(str(root / "roco_pcb.kicad_pcb"))
rails = {
    n: {"zones": [], "pads": [], "vias": []}
    for n in ["+1V1", "+2V5", "+3V3", "+5V_HOST", "SYS_5V"]
}
mm = p.ToMM
for z in b.Zones():
    if z.GetNetname() not in rails:
        continue
    shape = z.GetFilledPolysList(z.GetLayer())
    for i in range(shape.OutlineCount()):
        ring = shape.Outline(i)
        assert not shape.HoleCount(i)
        rails[z.GetNetname()]["zones"].append(
            [
                b.GetLayerName(z.GetLayer()),
                [mm(ring.CPoint(j)) for j in range(ring.PointCount())],
            ]
        )
for f in b.GetFootprints():
    for pad in f.Pads():
        if pad.GetNetname() not in rails:
            continue
        box = pad.GetBoundingBox()
        rails[pad.GetNetname()]["pads"].append(
            [
                f.GetReference(),
                b.GetLayerName(f.GetLayer()),
                *mm(pad.GetPosition()),
                mm(box.GetWidth()),
                mm(box.GetHeight()),
                pad.GetShape() == p.PAD_SHAPE_CIRCLE,
            ]
        )
        if pad.GetAttribute() == p.PAD_ATTRIB_PTH:
            rails[pad.GetNetname()]["vias"].append(mm(pad.GetPosition()))
for t in b.GetTracks():
    if t.GetNetname() not in rails:
        continue
    if t.GetClass() == "PCB_VIA":
        rails[t.GetNetname()]["vias"].append(mm(t.GetPosition()))
    else:
        print("Unmodeled track", t.GetNetname())
out = root / "build/si"
out.mkdir(exist_ok=True, parents=True)
(out / "copper.json").write_text(json.dumps(rails))
