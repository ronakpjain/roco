"""Export the routed board with KiCad Python for the SI screening model."""

import json
import os
import re
from pathlib import Path

import net_rules
import pcbnew

root = Path(__file__).resolve().parents[1]
b = pcbnew.LoadBoard(os.getenv("SI_BOARD", str(root / "roco_pcb.kicad_pcb")))
pads = {q.GetNetname() for f in b.GetFootprints() for q in f.Pads() if q.GetNetname()}
rules = net_rules.classify(sorted(pads))
nets = {
    n: {
        "group": rules[n]["hs"],
        "funcs": rules[n]["funcs"],
        "tracks": [],
        "vias": [],
        "pads": [],
        "caps": [],
    }
    for n in sorted(pads)
    if not n.startswith("unconnected-")
}
mm = pcbnew.ToMM
pins = {}
for f in b.GetFootprints():
    ref = f.GetReference()
    connected = []
    for q in f.Pads():
        n = q.GetNetname()
        if n not in nets:
            continue
        connected.append(n)
        nets[n]["pads"].append([ref, q.GetNumber(), *mm(q.GetPosition())])
        if ref == "U1":
            pins[q.GetNumber()] = n
    if ref.startswith("C") and "GND" in connected and len(connected) == 2:
        connected.remove("GND")
        val = f.GetValue().split()[0]
        nets[connected[0]]["caps"].append(
            float(val[:-1]) * {"p": 1e-12, "n": 1e-9, "u": 1e-6}[val[-1]]
        )
    if ref == "R100" and f.GetValue() != "22R":
        raise ValueError("Update the modeled SDRAM series resistance")
for t in b.GetTracks():
    net = nets[t.GetNetname()]
    if t.GetClass() == "PCB_VIA":
        net["vias"].append(mm(t.GetPosition()))
    else:
        net["tracks"].append(
            [
                b.GetLayerName(t.GetLayer()),
                mm(t.GetWidth()),
                *mm(t.GetStart()),
                *mm(t.GetEnd()),
            ]
        )
lpf = (root.parent / "soc/constraints/roco.lpf").read_text()
ports = re.findall(r'^LOCATE COMP "(.*?)" SITE "(.*?)";', lpf, re.MULTILINE)
errors = [(p, k, pins.get(k)) for p, k in ports if pins.get(k) != p]
if errors or len(ports) != 54:
    raise ValueError(f"LPF: {len(ports)} locations; pad mismatches {errors}")
for port, _ in ports:
    if port.startswith("sdram_"):
        drive = 8 if port == "sdram_clk" else 4
        if (
            f'IOBUF PORT "{port}" IO_TYPE=LVCMOS33 DRIVE={drive} SLEWRATE=SLOW;'
            not in lpf
        ):
            raise ValueError(f"{port}: update the SI driver model")
top = (root.parent / "soc/rtl/roco_top.sv").read_text()
if "always_ff @(posedge clk_forward" not in top or "sdram_dq_in[i] <= rx" not in top:
    raise ValueError("DQ input capture must use the forwarded SDRAM clock")
print("LPF pin comparisons:", len(ports), "differences:", errors)
out = root / "build" / "si"
out.mkdir(parents=True, exist_ok=True)
(out / "board.json").write_text(json.dumps(nets))

# In2 is closer to the split In3 plane than to In1. Record filled copper,
# including antipads, so the screen can identify multi-rail projections.
polys = []
# All three have the same user-facing layer name ("GND").
ground_names = {
    pcbnew.In1_Cu: "In1.Cu",
    pcbnew.In4_Cu: "In4.Cu",
    pcbnew.In6_Cu: "In6.Cu",
}
grounds = {name: [] for name in ground_names.values()}
for zone in b.Zones():
    layer = zone.GetLayer()
    if layer != pcbnew.In3_Cu and layer not in ground_names:
        continue
    shape = zone.GetFilledPolysList(layer)
    for i in range(shape.OutlineCount()):
        ring = shape.Outline(i)
        if shape.HoleCount(i):
            raise ValueError("Expected fractured KiCad fill polygons")
        points = [mm(ring.CPoint(j)) for j in range(ring.PointCount())]
        if layer == pcbnew.In3_Cu:
            polys.append([zone.GetNetname(), points])
        elif zone.GetNetname() == "GND":
            grounds[ground_names[layer]].append(points)
(out / "in3.json").write_text(json.dumps(polys))
if not all(grounds.values()):
    raise ValueError("Missing GND fill; refill and save the board")
(out / "ground.json").write_text(json.dumps(grounds))
