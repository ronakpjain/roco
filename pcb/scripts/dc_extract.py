"""Extract filled power layers and pad geometry for the DC sheet solver."""

import json
from pathlib import Path

import pcbnew as p

root = Path(__file__).resolve().parents[1]
b = p.LoadBoard(str(root / "roco_pcb.kicad_pcb"))
rails = {
    n: {"zones": [], "pads": [], "vias": [], "tracks": []}
    for n in [
        "+1V1", "+2V5_REG", "+2V5", "+3V3", "+5V_HOST", "SYS_5V", "GND",
        "/USB full-speed host/HOST_VBUS", "EXT_5V_IN", "EXT_5V_RAW",
        "EXT_5V_PROT", "VBUS", "USB_5V_PROT",
    ]
}
mm = p.ToMM
for z in b.Zones():
    if z.GetNetname() not in rails:
        continue
    shape = z.GetFilledPolysList(z.GetLayer())
    for i in range(shape.OutlineCount()):
        ring = shape.Outline(i)
        assert not shape.HoleCount(i)
        # In1/In4/In6 share the user-facing name "GND"; the solver needs
        # them as separate sheets.
        layer_names = {
            p.In1_Cu: "In1.Cu",
            p.In4_Cu: "In4.Cu",
            p.In6_Cu: "In6.Cu",
        }
        rails[z.GetNetname()]["zones"].append(
            [
                layer_names.get(z.GetLayer(), b.GetLayerName(z.GetLayer())),
                [mm(ring.CPoint(j)) for j in range(ring.PointCount())],
            ]
        )
values = {}
for f in b.GetFootprints():
    if f.GetReference().startswith("R"):
        values[f.GetReference()] = f.GetValue()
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
            rails[pad.GetNetname()]["vias"].append(
                [*mm(pad.GetPosition()), mm(pad.GetDrillSize().x), mm(pad.GetSize().x)]
            )
for t in b.GetTracks():
    if t.GetNetname() not in rails:
        continue
    if t.GetClass() == "PCB_VIA":
        rails[t.GetNetname()]["vias"].append(
            [*mm(t.GetPosition()), mm(t.GetDrillValue()), mm(t.GetWidth(p.F_Cu))]
        )
    else:
        rails[t.GetNetname()]["tracks"].append(
            [b.GetLayerName(t.GetLayer()), mm(t.GetStart()), mm(t.GetEnd()), mm(t.GetWidth())]
        )
out = root / "build/si"
out.mkdir(exist_ok=True, parents=True)
(out / "copper.json").write_text(json.dumps(rails))
(out / "resistors.json").write_text(json.dumps(values))
