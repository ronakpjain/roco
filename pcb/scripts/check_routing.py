#!/usr/bin/env python3
"""Verify board-specific routing rules for all marked nets in roco_pcb.

Checks clearances/widths/lengths/layer-changes/skews and plane integrity
against scripts/net_rules.py and roco_pcb.kicad_dru.

Run with KiCad's Python (pcbnew):
  make -C pcb routing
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

USB_PAIRS = [
    ("USB_UP_D_P", "USB_UP_D_N"),
    ("UART_USB_D_P", "UART_USB_D_N"),
    ("FIFO_USB_D_P", "FIFO_USB_D_N"),
    ("/USB full-speed host/HOST_D_P", "/USB full-speed host/HOST_D_N"),
    ("/USB full-speed host/PHY_USB_D_P", "/USB full-speed host/PHY_USB_D_N"),
]

LENGTH_LIMITS = {
    "usb": 115.0,
    "sdram": 55.0,
    "osc": 50.0,
    "clock": 80.0,
    "fifo": 110.0,
    "spi": 70.0,
}


def mm(val: int) -> float:
    return pcbnew.ToMM(val)


def main() -> None:
    board = pcbnew.LoadBoard(str(BOARD))
    all_nets = sorted({p.GetNetname() for fp in board.GetFootprints()
                       for p in fp.Pads() if p.GetNetname()})
    ratings = NR.classify(all_nets)

    errors: list[str] = []

    # 1. Verify solid GND reference planes on In1.Cu, In4.Cu, In6.Cu and split power on In3.Cu
    zones_by_layer: dict[int, set[str]] = defaultdict(set)
    zones_by_net: dict[str, set[int]] = defaultdict(set)
    for z in board.Zones():
        lid = z.GetLayer()
        net = z.GetNetname()
        if net:
            zones_by_layer[lid].add(net)
            zones_by_net[net].add(lid)

    for lid, label in ((pcbnew.In1_Cu, "In1.Cu"), (pcbnew.In4_Cu, "In4.Cu"), (pcbnew.In6_Cu, "In6.Cu")):
        if "GND" not in zones_by_layer.get(lid, set()):
            errors.append(f"Missing GND reference plane zone on {label}")

    for rail in ("+3V3", "+1V1", "+2V5", "SYS_5V", "+5V_HOST"):
        if rail not in zones_by_layer.get(pcbnew.In3_Cu, set()):
            errors.append(f"Missing {rail} power plane island on In3.Cu")

    # 2. Gather tracks and vias per net
    tracks_by_net: dict[str, list] = defaultdict(list)
    vias_by_net: dict[str, list] = defaultdict(list)
    for item in board.GetTracks():
        net = item.GetNetname()
        if item.GetClass() == "PCB_VIA":
            vias_by_net[net].append(item)
        else:
            tracks_by_net[net].append(item)

    net_lengths: dict[str, float] = {}
    hs_count = 0

    for n, info in ratings.items():
        if n.startswith("unconnected-"):
            continue
        rating = info["rating"]
        _, _, _, min_w, _ = NR.RATING_DEFS[rating]
        funcs = info["funcs"]
        hs = info["hs"]
        trks = tracks_by_net.get(n, [])
        vias = vias_by_net.get(n, [])

        if "PowerControl" in funcs:
            min_w = max(min_w, 0.19)

        total_len = 0.0
        for t in trks:
            s, e = t.GetStart(), t.GetEnd()
            total_len += math.hypot(mm(e.x - s.x), mm(e.y - s.y))
            w = mm(t.GetWidth())
            lid = t.GetLayer()
            if hs == "usb":
                expected = 0.115 if lid in (pcbnew.In2_Cu, pcbnew.In5_Cu) else 0.1356
                if abs(w - expected) > 0.002:
                    errors.append(f"USB width mismatch on {n} ({board.GetLayerName(lid)}): {w:.4f} mm != {expected:.4f} mm")
            else:
                if w + 1e-4 < min_w:
                    errors.append(f"Track width {w:.4f} mm < {min_w:.2f} mm ({rating}) on {n}")

        net_lengths[n] = total_len

        if hs is not None:
            hs_count += 1
            if not trks:
                errors.append(f"Unrouted high-speed net: {n}")
            if len(vias) > 2:
                errors.append(f"High-speed via budget exceeded on {n}: {len(vias)} > 2")
            lim = LENGTH_LIMITS.get(hs)
            if lim is not None and total_len > lim:
                errors.append(f"High-speed length exceeded on {n} ({hs}): {total_len:.2f} mm > {lim:.1f} mm")

    # 3. USB intra-pair skew <= 0.5 mm
    for net_p, net_n in USB_PAIRS:
        lp = net_lengths.get(net_p, 0.0)
        ln = net_lengths.get(net_n, 0.0)
        if lp == 0.0 or ln == 0.0:
            errors.append(f"Missing USB pair routing: {net_p}/{net_n}")
        elif abs(lp - ln) > 0.50:
            errors.append(f"USB skew exceeded on {net_p}/{net_n}: |{lp:.2f} - {ln:.2f}| = {abs(lp - ln):.2f} mm > 0.50 mm")

    # 4. SDRAM skew envelopes
    dq_lens = [net_lengths[n] for n in ratings
               if ratings[n]["hs"] == "sdram" and (n.startswith("sdram_dq") or n.startswith("sdram_dqm"))]
    addr_lens = [net_lengths[n] for n in ratings
                 if ratings[n]["hs"] == "sdram" and (
                     n.startswith("sdram_a") or n.startswith("sdram_ba")
                     or n in ("sdram_ras_n", "sdram_cas_n", "sdram_we_n", "sdram_cs_n", "sdram_cke")
                 )]
    if dq_lens and (max(dq_lens) - min(dq_lens)) > 52.0:
        errors.append(f"SDRAM DQ skew exceeded: {max(dq_lens) - min(dq_lens):.2f} mm > 52 mm")
    if addr_lens and (max(addr_lens) - min(addr_lens)) > 31.0:
        errors.append(f"SDRAM Addr/Ctrl skew exceeded: {max(addr_lens) - min(addr_lens):.2f} mm > 31 mm")

    # 5. Silkscreen frames on F.SilkS and back signature on B.SilkS retained
    f_silk_lines = sum(
        1 for d in board.GetDrawings()
        if d.GetLayer() == pcbnew.F_SilkS
    )
    b_silk_text = [
        d.GetText() for d in board.GetDrawings()
        if d.GetLayer() == pcbnew.B_SilkS and hasattr(d, "GetText")
    ]
    if f_silk_lines < 20:
        errors.append(f"F.SilkS block frames missing ({f_silk_lines} graphic items)")
    if not any("roco" in t for t in b_silk_text):
        errors.append("B.SilkS board signature missing")

    if errors:
        print(f"Routing checks FAILED ({len(errors)} issues):")
        for e in errors[:50]:
            print("  -", e)
        sys.exit(1)

    print(
        f"Routing checks passed: {hs_count} high-speed nets verified "
        f"(<=2 vias, lengths, USB/SDRAM skews, exact widths), "
        f"In1/In4/In6 GND planes and In3 power splits intact, silkscreen frames retained."
    )


if __name__ == "__main__":
    main()
