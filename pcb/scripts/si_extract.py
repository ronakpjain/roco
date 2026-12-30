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
print("LPF pin comparisons:", len(ports), "differences:", errors)
out = root / "build" / "si"
out.mkdir(parents=True, exist_ok=True)
(out / "board.json").write_text(json.dumps(nets))

# In2 is closer to the split In3 plane than to In1. Record filled copper,
# including antipads, so the screen can identify multi-rail projections.
polys = []
for zone in b.Zones():
    if zone.GetLayer() != pcbnew.In3_Cu:
        continue
    shape = zone.GetFilledPolysList(pcbnew.In3_Cu)
    for i in range(shape.OutlineCount()):
        ring = shape.Outline(i)
        if shape.HoleCount(i):
            raise ValueError("Expected fractured KiCad fill polygons")
        polys.append(
            [zone.GetNetname(), [mm(ring.CPoint(j)) for j in range(ring.PointCount())]]
        )
(out / "in3.json").write_text(json.dumps(polys))
