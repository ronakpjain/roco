#!/usr/bin/env python3
"""Print a per-net routing inventory (widths, lengths, vias, layers, rules).

Run with KiCad's Python (pcbnew):
  make -C pcb route-inventory
"""

from __future__ import annotations

import math
import sys
from collections import defaultdict
from pathlib import Path

import pcbnew

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import net_rules as NR

BOARD = ROOT / "roco_pcb.kicad_pcb"
OUT_REPORT = ROOT / "build" / "route_inventory.txt"


def mm(val: int) -> float:
    return pcbnew.ToMM(val)


def main() -> None:
    board = pcbnew.LoadBoard(str(BOARD))
    all_nets = sorted({p.GetNetname() for fp in board.GetFootprints()
                       for p in fp.Pads() if p.GetNetname()})
    ratings = NR.classify(all_nets)

    tracks_by_net: dict[str, list] = defaultdict(list)
    vias_by_net: dict[str, list] = defaultdict(list)
    zones_by_net: dict[str, set[str]] = defaultdict(set)

    for item in board.GetTracks():
        net = item.GetNetname()
        if item.GetClass() == "PCB_VIA":
            vias_by_net[net].append(item)
        else:
            tracks_by_net[net].append(item)

    for z in board.Zones():
        net = z.GetNetname()
        if net:
            zones_by_net[net].add(board.GetLayerName(z.GetLayer()))

    real_nets = [n for n in all_nets if not n.startswith("unconnected-")]
    lines = []
    lines.append(f"roco_pcb routing inventory ({len(real_nets)} real nets)")
    lines.append("=" * 98)
    lines.append(f"{'Net':38s} {'Rating':10s} {'HS':6s} {'MinW':6s} {'Len(mm)':8s} {'Vias':4s} {'Layers'}")
    lines.append("-" * 98)

    hs_groups: dict[str, list[tuple[str, float, int, float]]] = defaultdict(list)
    total_tracks = 0
    total_vias = 0
    total_len = 0.0

    for n in real_nets:
        info = ratings[n]
        trks = tracks_by_net.get(n, [])
        vias = vias_by_net.get(n, [])
        zlayers = zones_by_net.get(n, set())
        total_tracks += len(trks)
        total_vias += len(vias)
        length = 0.0
        min_w = float("inf")
        layers = set(zlayers)
        for t in trks:
            s, e = t.GetStart(), t.GetEnd()
            length += math.hypot(mm(e.x - s.x), mm(e.y - s.y))
            w = mm(t.GetWidth())
            if w < min_w:
                min_w = w
            layers.add(board.GetLayerName(t.GetLayer()))
        total_len += length
        min_w_s = f"{min_w:.3f}" if trks else ("pour" if zlayers else "-")
        hs_tag = info["hs"] or "-"
        if info["hs"]:
            hs_groups[info["hs"]].append((n, length, len(vias), min_w if trks else 0.0))
        lines.append(
            f"{n[:38]:38s} {info['rating']:10s} {hs_tag:6s} {min_w_s:6s} "
            f"{length:8.2f} {len(vias):4d} {','.join(sorted(layers))}"
        )

    lines.append("-" * 98)
    lines.append(f"Totals: {total_tracks} track segments, {total_vias} vias, {total_len:.1f} mm copper length")
    lines.append("")
    lines.append("High-speed group summary:")
    for grp in ("usb", "sdram", "osc", "clock", "fifo", "spi", "other"):
        items = hs_groups.get(grp, [])
        if not items:
            continue
        lens = [x[1] for x in items]
        vs = [x[2] for x in items]
        lines.append(
            f"  {grp:8s}: {len(items):2d} nets | len {min(lens):.2f}..{max(lens):.2f} mm "
            f"| max vias {max(vs)}"
        )

    report = "\n".join(lines) + "\n"
    OUT_REPORT.parent.mkdir(parents=True, exist_ok=True)
    OUT_REPORT.write_text(report)
    print(f"Wrote {OUT_REPORT} ({len(real_nets)} real nets, {total_tracks} tracks, {total_vias} vias)")
    for line in lines[-10:]:
        print(line)


if __name__ == "__main__":
    main()
