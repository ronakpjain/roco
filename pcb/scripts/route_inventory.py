"""Rank routed nets for manual review; estimates do not account for obstacles."""

import csv
from collections import defaultdict
from math import dist
from pathlib import Path

import pcbnew as pcb


def span(points):
    """Euclidean minimum spanning tree of distinct component pad centers."""
    if not points:
        return 0
    first, *rest = sorted(points)
    costs = {p: dist(first, p) for p in rest}
    total = 0
    while costs:
        nearest = min(costs, key=costs.get)
        total += costs.pop(nearest)
        for p in costs:
            costs[p] = min(costs[p], dist(nearest, p))
    return total / 1e6


def inventory(board):
    pads = defaultdict(set)
    rails = {z.GetNetname() for z in board.Zones() if z.GetNetname()}
    for fp in board.GetFootprints():
        for p in fp.Pads():
            if p.GetNetname():
                pads[p.GetNetname()].add(tuple(p.GetPosition()))
    lengths = defaultdict(float)
    vias = defaultdict(int)
    short = defaultdict(int)
    for item in board.GetTracks():
        net = item.GetNetname()
        if item.GetClass() == "PCB_VIA":
            vias[net] += 1
        else:
            length = pcb.ToMM(item.GetLength())
            lengths[net] += length
            short[net] += length < .1
    for net in sorted(lengths.keys() | vias.keys() | rails):
        count = len(pads[net])
        length = lengths[net]
        baseline = span(pads[net])
        flags = []
        if net in rails or count < 2:
            flags.append("inspect copper separately")
        else:
            if length - baseline >= 5:
                flags.append("detour")
            if vias[net] >= 4:
                flags.append("vias")
            if short[net] >= 10:
                flags.append("fragmented")
        yield (net, count, round(length, 3), vias[net], short[net],
               round(baseline, 3), round(length - baseline, 3), "; ".join(flags))


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[1]
    rows = list(inventory(pcb.LoadBoard(str(root / "roco_pcb.kicad_pcb"))))
    path = root / "build" / "route-inventory.csv"
    with path.open("w", newline="") as handle:
        out = csv.writer(handle)
        out.writerow(("net", "pad_centers", "track_mm", "vias", "segments_under_0.1mm",
                      "pad_tree_mm", "track_minus_tree_mm", "review"))
        out.writerows(sorted(rows, key=lambda row: -row[6]))
    print(f"{len(rows)} nets written to {path}")
