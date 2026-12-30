"""Chart images for the full-simulation video (pcb/docs/core-drop.mp4).

Reads the local screen outputs under build/si and writes dark-theme PNGs
to build/charts/ at the video plane aspect (12:7.2). Run after
`make electrical`:

    uv run --with numpy --with scipy scripts/sim_charts.py
"""

import csv
import json
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

root = Path(__file__).resolve().parents[1]
si = root / "build" / "si"
out = root / "build" / "charts"
out.mkdir(parents=True, exist_ok=True)
sys.path.insert(0, str(Path(__file__).resolve().parent))

BG = "#0e1b2c"
FG = "#d7e5f2"
MUTED = "#8fb0cc"
ACCENT = "#2ee6b8"
RED = "#ff5a4e"

plt.rcParams.update(
    {
        "figure.facecolor": BG,
        "axes.facecolor": BG,
        "savefig.facecolor": BG,
        "text.color": FG,
        "axes.labelcolor": FG,
        "xtick.color": MUTED,
        "ytick.color": MUTED,
        "axes.edgecolor": "#33506e",
        "grid.color": "#22405e",
        "font.size": 13,
    }
)


def dark(fig, title, subtitle=""):
    fig.suptitle(title, fontsize=25, fontweight="bold", x=0.04, ha="left", y=0.985)
    if subtitle:
        fig.text(0.04, 0.915, subtitle, color=MUTED, fontsize=13)
    return fig


# --- DC margins and per-rail drops -------------------------------------
margins = json.loads((si / "margins.json").read_text())
drops = json.loads((si / "drops.json").read_text())
fig, axes = plt.subplots(1, 2, figsize=(12, 7.2), gridspec_kw={"width_ratios": [1.25, 1]})
names = list(margins)
vals = [margins[n] * 1000 for n in names]
axes[0].barh(names[::-1], vals[::-1], color=[ACCENT if v > 0 else RED for v in vals[::-1]])
axes[0].axvline(0, color=FG, lw=1)
for y, v in enumerate(vals[::-1]):
    axes[0].text(v + 3, y, f"{v:+.1f}", va="center", color=FG, fontsize=11)
axes[0].set_xlabel("headroom (mV)")
axes[0].set_title("DC corner headroom — all 11 pass", loc="left", color=FG)
axes[0].grid(axis="x", alpha=0.5)
axes[0].set_xlim(-8, max(vals) * 1.18)

rails = {k: max(v.values()) for k, v in drops.items()}
labels = [r.replace("/USB full-speed host/", "") for r in rails]
axes[1].barh(labels[::-1], list(rails.values())[::-1], color="#3d9bff")
axes[1].set_xlabel("worst component drop (mV)")
axes[1].set_title("Sheet-solver drop by rail", loc="left", color=FG)
axes[1].grid(axis="x", alpha=0.5)
dark(fig, "Power integrity — DC corners", "Hot 21.6 nΩ·m copper · divider tolerances · ground return included for the core")
fig.tight_layout(rect=[0, 0, 1, 0.88])
fig.savefig(out / "dc.png", dpi=300)
plt.close(fig)

# --- SDRAM waveforms and timing budgets --------------------------------
waves = np.load(si / "waves.npz")
t = np.linspace(0, 8, 801)
fig, axes = plt.subplots(1, 2, figsize=(12, 7.2), gridspec_kw={"width_ratios": [1.5, 1]})
for key, color in [
    ("sdram_clk:s08", "#ffe45e"),
    ("sdram_dq[9]:s04", ACCENT),
    ("sdram_dq[9]:read25", RED),
    ("sdram_dq[9]:read50", "#3d9bff"),
]:
    axes[0].plot(t, waves[key], label=key, color=color, lw=1.6)
for v in (0.8, 2.0):
    axes[0].axhline(v, color=MUTED, ls="--", lw=0.9)
axes[0].set_xlabel("time from source transition center (ns)")
axes[0].set_ylabel("receiver voltage (V)")
axes[0].set_title("Board-edge waveforms, 50 Ω lines", loc="left", color=FG)
axes[0].legend(frameon=False, fontsize=10.5, loc="lower right")
axes[0].grid(alpha=0.5)
axes[0].set_xlim(0, 8)
axes[0].set_ylim(-0.4, 4.0)

# Waveform points for the boards-only video (3D trace wall in
# scripts/board_video.js); every 4th sample of the stored traces.
wave_export = {
    key: [[round(float(t[i]), 3), round(float(waves[key][i]), 4)] for i in range(0, 801, 4)]
    for key in ("sdram_clk:s08", "sdram_dq[9]:s04", "sdram_dq[9]:read25", "sdram_dq[9]:read50")
}
root.joinpath("build", "wave.json").write_text(json.dumps(wave_export))

# In3 copper raster for the boards-only video: cell rail indices on a
# 0.3 mm grid over the U1/U10 region (concave zone ngons do not
# triangulate reliably in Blender).
from matplotlib.path import Path as MplPath

grid = {"x0": 18.0, "dx": 0.3, "nx": 131, "y0": 8.0, "dy": 0.3, "ny": 98,
        "rails": ["+3V3", "+2V5", "+1V1", "other"],
        "cells": [[-1] * 131 for _ in range(98)]}
rail_index = {r: i for i, r in enumerate(grid["rails"])}
xs = grid["x0"] + (np.arange(grid["nx"]) + 0.5) * grid["dx"]
ys = grid["y0"] + (np.arange(grid["ny"]) + 0.5) * grid["dy"]
GX, GY = np.meshgrid(xs, ys)
points = np.column_stack([GX.ravel(), GY.ravel()])
for rail, pts in json.loads((si / "in3.json").read_text()):
    path = MplPath(pts)
    inside = path.contains_points(points).reshape(GY.shape)
    idx = rail_index.get(rail, 3)
    for j in range(grid["ny"]):
        row = np.flatnonzero(inside[j])
        for i in row:
            grid["cells"][j][i] = idx
root.joinpath("build", "in3grid.json").write_text(json.dumps(grid))

rows = list(csv.DictReader(open(si / "timing.csv")))
groups = []
for profile, short in (("bringup", "48 MHz"), ("performance", "96 MHz")):
    for direction in ("write", "read"):
        sub = [r for r in rows if r["profile"] == profile and r["direction"] == direction]
        groups.append(
            (
                f"{short}\n{direction}",
                min(float(r["setup_ns"]) for r in sub),
                min(float(r["hold_ns"]) for r in sub),
            )
        )
x = np.arange(len(groups))
w = 0.36
axes[1].bar(x - w / 2, [g[1] for g in groups], w, label="setup", color=ACCENT)
axes[1].bar(x + w / 2, [g[2] for g in groups], w, label="hold", color="#3d9bff")
axes[1].axhline(0, color=FG, lw=1)
axes[1].set_xticks(x, [g[0] for g in groups], fontsize=11)
axes[1].set_ylabel("remaining time (ns)")
axes[1].set_title("Timing screen minima", loc="left", color=FG)
axes[1].legend(frameon=False)
axes[1].grid(axis="y", alpha=0.5)
dark(fig, "SDRAM interface — signal integrity", "Threshold windows 0.8–2.0 V, driver corners swept · read after pad route: +1.60 ns at 96 MHz")
fig.tight_layout(rect=[0, 0, 1, 0.88])
fig.savefig(out / "sdram.png", dpi=300)
plt.close(fig)

# --- USB impedance and bypass banks ------------------------------------
import usb_cross_section as usb  # noqa: E402  (prints its sweep on import)

fig, axes = plt.subplots(1, 2, figsize=(12, 7.2))
for inner, color in ((True, ACCENT), (False, "#3d9bff")):
    nominal_w = 115 if inner else 135.6
    zs = [usb.differential(inner, nominal_w + off, 165 - off) for off in (-10, 0, 10)]
    axes[0].plot([-10, 0, 10], zs, "o-", color=color, label="inner" if inner else "outer")
axes[0].axhline(90, color=RED, ls="--", lw=1.2, label="90 Ω target")
axes[0].set_xlabel("width offset at fixed pitch (µm)")
axes[0].set_ylabel("differential impedance (Ω)")
axes[0].set_title("USB odd-mode solve", loc="left", color=FG)
axes[0].legend(frameon=False)
axes[0].grid(alpha=0.5)

banks = list(csv.DictReader(open(si / "bypass.csv")))
for rail in ("+1V1", "+3V3", "+2V5", "SYS_5V"):
    for frac, ls in ((1.0, "-"), (0.5, "--")):
        sub = [r for r in banks if r["rail"] == rail and float(r["C_fraction"]) == frac]
        sub.sort(key=lambda r: float(r["Hz"]))
        axes[1].plot(
            [float(r["Hz"]) for r in sub],
            [float(r["Z_ohm"]) for r in sub],
            ls,
            label=f"{rail} ×{frac:g}",
            lw=1.3,
        )
axes[1].set_xscale("log")
axes[1].set_yscale("log")
axes[1].set_xlabel("frequency (Hz)")
axes[1].set_ylabel("bank |Z| (Ω)")
axes[1].set_title("Local bypass banks (solid nominal, dashed ½C)", loc="left", color=FG)
axes[1].legend(frameon=False, fontsize=9.5, ncol=2)
axes[1].grid(alpha=0.5, which="both")
dark(fig, "USB impedance and decoupling", "2-D Laplace odd-mode · bank model excludes regulator and plane impedance")
fig.tight_layout(rect=[0, 0, 1, 0.88])
fig.savefig(out / "usb.png", dpi=300)
plt.close(fig)

# --- Summary card --------------------------------------------------------
lines = [
    ("SDRAM 48 MHz (bring-up)", "write +3.09/+12.09 ns · read +11.89/+2.21 ns"),
    ("SDRAM 96 MHz", "write +0.92/+3.84 ns · read +1.60/+2.21 ns"),
    ("Clock pulse width", "9.98/9.80 ns @48 MHz · 4.77/4.59 ns @96 MHz (≥2 ns)"),
    ("DQ turnaround (monitored)", "≥68 ns gaps before tHZ at 96 MHz"),
    ("DC corners", "11/11 pass · core +15.0 mV @3 A incl. ground return"),
    ("Ground coverage", "no centreline gaps outside launch clearances (99 nets)"),
    ("USB impedance", "87.0 Ω inner · 91.9 Ω outer nominal (90 Ω ±10%)"),
    ("FPGA routing", "clk_mem 108.0 MHz · clk_core 51.4 MHz (seed 98)"),
]
fig, ax = plt.subplots(figsize=(12, 7.2))
ax.axis("off")
for i, (k, v) in enumerate(lines):
    y = 0.86 - i * 0.095
    ax.text(0.04, y, k, fontsize=17, fontweight="bold", color=FG, va="center")
    ax.text(0.04, y - 0.038, v, fontsize=15, color=ACCENT, va="center")
fig.text(0.04, 0.04, "Still open: pad clock-to-output differences · DRAM read excursions (no vendor IBIS) · rail transients · vendor CAM", color=RED, fontsize=13)
dark(fig, "ROCO — simulation summary", "Full model notes: pcb/docs/si.md")
fig.savefig(out / "summary.png", dpi=300)
plt.close(fig)
print("wrote", sorted(p.name for p in out.glob("*.png")))
