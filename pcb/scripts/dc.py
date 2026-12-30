"""Estimate hot DC supply drop on the routed board; see docs/si.md."""

import json
import sys
from pathlib import Path

import numpy as np
import shapely as sh
from scipy import sparse
from scipy.sparse.csgraph import connected_components
from scipy.sparse.linalg import spsolve

# Sinks in amperes, shared equally among a component's pins on each rail.
loads = {
    "+1V1": ("L1", {"U1": 1.5}),
    "+2V5": ("FB1", {"U1": 0.1}),
    "+3V3": (
        "U55",
        {
            "U1": 0.25,
            "U10": 0.18,
            "U32": 0.2,
            "U30": 0.12,
            "U11": 0.03,
            "U20": 0.015,
            "Y1": 0.015,
            "U34": 0.005,
            "U24": 0.25,
            "U40": 0.05,
        },
    ),
    "+5V_HOST": ("U56", {"U22": 0.506, "U33": 0.2}),
    "SYS_5V": ("U7", {"U53": 0.45, "U54": 0.07, "U55": 1.0, "U56": 0.95}),
}
# Depth from front in mm and copper thickness in microns.
layers = {
    "F.Cu": (0, 35),
    "In2.Cu": (0.35, 15.2),
    "PWR": (0.47, 15.2),
    "In5.Cu": (1.25, 15.2),
    "B.Cu": (1.6, 35),
}
root = Path(__file__).resolve().parents[1] / "build/si"
step = float(sys.argv[1]) if len(sys.argv) > 1 else 0.1
rho = 21.6e-9


def solve(rail, a):
    source, sinks = loads[rail]
    size = round(75 / step) + 2
    ids = {}
    count = 0
    edges = []
    term = {}

    def link(i, j, g):
        edges.append((np.atleast_1d(i), np.atleast_1d(j), np.full(np.size(i), g)))

    for l, (_, thick) in layers.items():
        parts = [sh.Polygon(pts).buffer(0) for layer, pts in a["zones"] if layer == l]
        if not parts:
            continue
        for _, layer, x, y, w, h, circle in a["pads"]:
            if layer == l:
                parts.append(
                    sh.Point(x, y).buffer(w / 2)
                    if circle
                    else sh.box(x - w / 2, y - h / 2, x + w / 2, y + h / 2)
                )
        parts.extend(sh.Point(x, y).buffer(0.15) for x, y in a["vias"])
        mask = np.zeros((size, size), bool)
        for part in sh.get_parts(sh.union_all(parts)):
            if part.is_empty:
                continue
            x, y, u, v = part.bounds
            X = np.arange(max(0, int(x / step)), min(size, int(u / step) + 1))
            Y = np.arange(max(0, int(y / step)), min(size, int(v / step) + 1))
            sh.prepare(part)
            mask[np.ix_(X, Y)] |= sh.contains_xy(part, X[:, None] * step, Y * step)
        grid = np.full(mask.shape, -1, np.int32)
        ids[l] = grid
        grid[mask] = np.arange(count, count + mask.sum())
        count += mask.sum()
        for axis in (grid, grid.T):
            near = (axis[:-1] >= 0) & (axis[1:] >= 0)
            link(axis[:-1][near], axis[1:][near], thick * 1e-6 / rho)
    for x, y in a["vias"]:
        prev = None
        last = 0.0
        for l, grid in ids.items():
            depth = layers[l][0]
            node = grid[round(x / step), round(y / step)]
            assert node >= 0
            if prev is not None:
                # 150 um finished hole, assumed 20 um plating.
                link(prev, node, np.pi * 150e-6 * 20e-6 / (rho * (depth - last) * 1e-3))
            prev = node
            last = depth
    for ref, l, x, y, *_ in a["pads"]:
        if ref in sinks or ref == source or (ref == "R50" and rail == "+1V1"):
            idx = ids[l][round(x / step), round(y / step)]
            assert idx >= 0
            term.setdefault(ref, []).append(idx)
    i, j, g = [np.concatenate(cols) for cols in zip(*edges)]
    mat = sparse.coo_matrix(
        (np.r_[g, g, -g, -g], (np.r_[i, j, i, j], np.r_[i, j, j, i])),
        shape=(count, count),
    ).tocsr()
    _, label = connected_components(mat, directed=False)
    active = np.isin(label, label[term[source]])
    active[term[source]] = False
    current = np.zeros(count)
    for ref, amps in sinks.items():
        assert active[term[ref]].all(), (rail, ref, "disconnected on grid")
        np.add.at(current, term[ref], amps / len(term[ref]))
    drop = np.zeros(count)
    drop[active] = spsolve(mat[active, :][:, active], current[active])
    if rail == "+1V1":
        for l, grid in ids.items():
            np.save(root / f"{l}.npy", np.where(grid >= 0, drop[grid] * 1000, -1))
    assert np.max(np.abs((mat @ drop - current)[active])) < 1e-6
    print(
        rail,
        step,
        "mm",
        count,
        "nodes; mV from",
        source,
        {ref: round(float(max(drop[ids]) * 1000), 2) for ref, ids in term.items()},
        flush=True,
    )


for rail, a in json.loads((root / "copper.json").read_text()).items():
    if len(sys.argv) < 3 or rail in sys.argv[2:]:
        solve(rail, a)
