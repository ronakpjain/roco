#!/usr/bin/env python3
"""Generate the electrical net-rating table, KiCad net classes and DRC rules.

Run with KiCad's Python (pcbnew):
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 pcb/scripts/net_rules.py
"""

from __future__ import annotations

import json
import re
import uuid
from pathlib import Path

import pcbnew as P

ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / "roco_pcb.kicad_pcb"
PROJECT = ROOT / "roco_pcb.kicad_pro"
DRU = ROOT / "roco_pcb.kicad_dru"
ROOT_SCH = ROOT / "roco_pcb.kicad_sch"
RATINGS_SCH = ROOT / "net_ratings.kicad_sch"
DOC = ROOT / "docs" / "net_rules.md"

# ---------------------------------------------------------------------------
# Rating tiers.  Voltage is the highest intended/fault-clamped voltage on the
# net; current is the highest source/regulator/protection-limited current.
# ---------------------------------------------------------------------------

RATING_DEFS = {
    # class:        max V, max I, clearance, min track width, schematic colour
    "V6_I4A":     (6.0, 4.0, 0.15, 2.00, "rgba(180, 70, 60, 1.000)"),
    "V6_I3A":     (6.0, 3.0, 0.15, 1.50, "rgba(180, 70, 60, 1.000)"),
    "V6_I2A":     (6.0, 2.0, 0.15, 1.00, "rgba(180, 70, 60, 1.000)"),
    "V6_I1A":     (6.0, 1.0, 0.15, 0.80, "rgba(180, 70, 60, 1.000)"),
    "V6_I0A1":    (6.0, 0.1, 0.15, 0.25, "rgba(180, 70, 60, 1.000)"),
    "V4_I2A":     (4.0, 2.0, 0.15, 1.00, "rgba(55, 110, 185, 1.000)"),
    "V4_I0A5":    (4.0, 0.5, 0.15, 0.50, "rgba(55, 110, 185, 1.000)"),
    "V4_I0A1":    (4.0, 0.1, 0.15, 0.15, "rgba(55, 110, 185, 1.000)"),
    "V2V8_I3A":   (2.8, 3.0, 0.15, 1.50, "rgba(125, 70, 165, 1.000)"),
    "V1V3_I3A":   (1.3, 3.0, 0.15, 1.50, "rgba(0, 140, 115, 1.000)"),
    "GND_0V_4A":  (0.0, 4.0, 0.15, 0.50, "rgba(90, 90, 90, 1.000)"),
    "NC_0V_0A":   (0.0, 0.0, 0.15, 0.15, "rgba(140, 140, 140, 1.000)"),
}

VOLT_LABEL = {
    "V6_I4A": "6 V", "V6_I3A": "6 V", "V6_I2A": "6 V", "V6_I1A": "6 V",
    "V6_I0A1": "6 V", "V4_I2A": "4 V", "V4_I0A5": "4 V", "V4_I0A1": "4 V",
    "V2V8_I3A": "2.8 V", "V1V3_I3A": "1.3 V", "GND_0V_4A": "0 V",
    "NC_0V_0A": "0 V",
}
CURR_LABEL = {
    "V6_I4A": "4 A", "V6_I3A": "3 A", "V6_I2A": "2 A", "V6_I1A": "1 A",
    "V6_I0A1": "0.1 A", "V4_I2A": "2 A", "V4_I0A5": "0.5 A",
    "V4_I0A1": "0.1 A", "V2V8_I3A": "3 A", "V1V3_I3A": "3 A",
    "GND_0V_4A": "4 A", "NC_0V_0A": "0 A",
}

HIGH_SPEED_COLOR = "rgba(230, 90, 20, 1.000)"
HIGH_SPEED_CLASSES = ["USB_Diff", "SDRAM", "Oscillator", "Clock", "HS_FIFO", "HS_SPI", "HighSpeed"]

# Functional classes that still exist for custom-rule membership.
FUNCTIONAL_CLASSES = ["Power", "PowerControl", "Switch", "USB_Diff", "SDRAM",
                      "Oscillator", "Clock", "HS_FIFO", "HS_SPI", "HighSpeed"]

# ---------------------------------------------------------------------------
# Net classification
# ---------------------------------------------------------------------------

def base_name(net_name: str) -> str:
    return net_name.split("/")[-1]


def classify(nets: list[str]) -> dict[str, dict]:
    """Return per-net rating, functional classes and high-speed marker."""
    info: dict[str, dict] = {}

    def add(names: str, rating: str, funcs=(), hs: str | None = None):
        for n in names.split():
            if n in info:
                raise RuntimeError(f"duplicate net rule for {n}")
            info[n] = {"rating": rating, "funcs": list(funcs), "hs": hs}

    # Ground and power paths.
    add("GND", "GND_0V_4A", ["Power"])
    add("VBUS", "V6_I3A", ["Power"])
    add("EXT_5V_IN EXT_5V_RAW EXT_5V_PROT", "V6_I4A", ["Power"])
    add("SYS_5V", "V6_I4A", ["Power"])
    add("USB_5V_PROT", "V6_I3A", ["Power"])
    add("+5V_HOST", "V6_I2A", ["Power"])
    add("HOST_VBUS", "V6_I1A", ["Power"])
    add("BUCK0_SW BUCK1_SW", "V6_I3A", ["Switch"])
    add("BB0_L1 BB0_L2 BB1_L1 BB1_L2", "V6_I4A", ["Switch"])

    # Regulated/filtered rails.
    add("+3V3", "V4_I2A", ["Power"])
    add("+2V5 +2V5_REG", "V2V8_I3A", ["Power"])
    add("+1V1", "V1V3_I3A", ["Power"])
    add("EXP_3V3", "V4_I0A5", ["Power"])
    add("UART_PHY_3V3 UART_PLL_3V3 UART_VCORE FIFO_VCCD FIFO_VCCA FIFO_VCORE "
        "FIFO_PHY_3V3 FIFO_PLL_3V3", "V4_I0A5", ["Power"])
    add("AON_3V0", "V4_I0A1", ["Power"])
    add("AON_RAW", "V6_I0A1", ["Power"])
    add("AON_FB BUCK0_FB BUCK0_SS BUCK1_FB BUCK1_SS BB0_FB BB0_PS BB0_VAUX "
        "BB1_FB BB1_PS BB1_VAUX REG_EN FPGA_RAILS_OK SUP_SENSE0 SUP_SENSE1",
        "V6_I0A1", ["PowerControl"])

    # Input/5 V domain sense and control.
    add("USB_VBUS_DET HUB_VBUS_DET USB_CC1 USB_CC2 USB_CC_OUT1 USB_CC_OUT2 "
        "USB_DVDT USB_OV USB_ILM USB_3A_EN EXT_DVDT EXT_EN EXT_IN_OK EXT_OV "
        "EXT_ILM MUX_EXT_SELECTED MUX_ILIM MUX_PR1 MUX_SS HOST_VBUS_EN "
        "HOST_VBUS_ILIM host_oc_n host_vbus_req Net-(Q32-G)",
        "V6_I0A1", ["PowerControl"])

    # High-speed classes (keyed by short net name; board names are matched by base).
    usb_pairs = {
        "USB_UP_D_P", "USB_UP_D_N", "UART_USB_D_P", "UART_USB_D_N",
        "FIFO_USB_D_P", "FIFO_USB_D_N", "HOST_D_P", "HOST_D_N",
        "PHY_USB_D_P", "PHY_USB_D_N",
    }
    for n in usb_pairs:
        add(n, "V4_I0A1", [], "usb")
    for n in ["HUB_XI", "HUB_XO", "UART_XI", "UART_XO", "FIFO_XI", "FIFO_XO", "clk_24"]:
        add(n, "V4_I0A1", [], "osc")
    for n in ["FT_FIFO_CLK", "fifo_clk_60", "CCLK"]:
        add(n, "V4_I0A1", [], "clock")
    for n in ["usb_rcv", "usb_vp", "usb_vm", "usb_vpo", "usb_vmo", "usb_oe_n"]:
        add(n, "V4_I0A1", [], "other")

    # Fill remaining real nets by category; default is a 3.3 V logic signal.
    real = [n for n in nets if not n.startswith("unconnected-")]
    for full in sorted(real):
        bn = base_name(full)
        if bn in info:
            continue
        if bn.startswith("sdram_") or bn == "SDRAM_CLK_MEM":
            info[bn] = {"rating": "V4_I0A1", "funcs": ["SDRAM"], "hs": "sdram"}
        elif (bn.startswith("FT_FIFO_D") or bn.startswith("fifo_d[")
              or bn in {"FT_FIFO_RXF_N", "FT_FIFO_TXE_N", "FT_FIFO_RD_N",
                        "FT_FIFO_WR_N", "FT_FIFO_SIWU_N", "FT_FIFO_OE_N",
                        "fifo_rxf_n", "fifo_txe_n", "fifo_rd_n", "fifo_wr_n",
                        "fifo_siwu_n", "fifo_oe_n"}):
            info[bn] = {"rating": "V4_I0A1", "funcs": ["HS_FIFO"], "hs": "fifo"}
        elif bn.startswith("flash_"):
            info[bn] = {"rating": "V4_I0A1", "funcs": ["HS_SPI"], "hs": "spi"}
        else:
            info[bn] = {"rating": "V4_I0A1", "funcs": [], "hs": None}

    result = {}
    for full in sorted(nets):
        if full.startswith("unconnected-"):
            result[full] = {
                "base": base_name(full), "rating": "NC_0V_0A",
                "funcs": [], "hs": None, "classes": ["NC_0V_0A"],
            }
            continue
        bn = base_name(full)
        if bn not in info:
            raise RuntimeError(f"unclassified net {full}")
        e = info[bn]
        funcs = list(e["funcs"])
        if e["hs"] == "usb":
            funcs += ["USB_Diff", "HighSpeed"]
        elif e["hs"] == "sdram":
            funcs += ["SDRAM", "HighSpeed"]
        elif e["hs"] == "osc":
            funcs += ["Oscillator", "HighSpeed"]
        elif e["hs"] == "clock":
            funcs += ["Clock", "HighSpeed"]
        elif e["hs"] == "fifo":
            funcs += ["HS_FIFO", "HighSpeed"]
        elif e["hs"] == "spi":
            funcs += ["HS_SPI", "HighSpeed"]
        elif e["hs"] == "other":
            funcs += ["HighSpeed"]
        classes = [e["rating"]] + funcs
        # de-dupe preserving order
        classes = list(dict.fromkeys(classes))
        result[full] = {
            "base": bn, "rating": e["rating"], "funcs": funcs,
            "hs": e["hs"], "classes": classes,
        }
    return result


# ---------------------------------------------------------------------------
# Net class and custom rules
# ---------------------------------------------------------------------------

def class_template(name, clearance, track_width, priority, schematic_color):
    return {
        "bus_width": 12,
        "clearance": clearance,
        "diff_pair_gap": 0.15,
        "diff_pair_via_gap": 0.25,
        "diff_pair_width": 0.15,
        "line_style": 0,
        "microvia_diameter": 0.3,
        "microvia_drill": 0.1,
        "name": name,
        "pcb_color": "rgba(0, 0, 0, 0.000)",
        "priority": priority,
        "schematic_color": schematic_color,
        "track_width": track_width,
        "tuning_profile": "",
        "via_diameter": 0.45,
        "via_drill": 0.2,
        "wire_width": 6,
    }


def build_classes():
    classes = []
    # Preserve the Default class exactly as already stored in the project.
    classes.append(None)  # filled by caller from existing project
    # High-speed functional classes (also carry the high-speed colour).
    for idx, name in enumerate(["USB_Diff", "SDRAM", "Oscillator", "Clock", "HS_FIFO", "HS_SPI", "HighSpeed"]):
        c = class_template(name, 0.15, 0.15, idx, HIGH_SPEED_COLOR)
        if name == "USB_Diff":
            c["diff_pair_gap"] = 0.15
            c["diff_pair_width"] = 0.15
            c["track_width"] = 0.1356
        elif name == "SDRAM":
            c["diff_pair_gap"] = 0.25
            c["diff_pair_width"] = 0.20
        classes.append(c)
    # Rating classes.
    for name, (vmax, imax, clearance, width, color) in RATING_DEFS.items():
        classes.append(class_template(name, clearance, width, 10, color))
    # Existing functional classes kept for rule membership but lower priority
    # than the rating classes so the latter control geometry.
    for prio, name, width, color in [
        (20, "Power", 1.0, "rgba(0, 0, 0, 0.000)"),
        (21, "PowerControl", 0.25, "rgba(0, 0, 0, 0.000)"),
        (22, "Switch", 0.65, "rgba(0, 0, 0, 0.000)"),
    ]:
        classes.append(class_template(name, 0.15, width, prio, color))
    return classes


def or_class(names):
    return " || ".join(f"A.NetClass == '{n}'" for n in names)


def build_dru(ratings: dict[str, dict]):
    # Group rating classes by clearance and track width.
    by_clear = {}
    by_width = {}
    for cls, (_, _, clearance, width, _) in RATING_DEFS.items():
        if cls == "NC_0V_0A":
            continue
        by_clear.setdefault(clearance, []).append(cls)
        by_width.setdefault(width, []).append(cls)

    lines = [
        "(version 1)",
        "",
        "# Generated by scripts/net_rules.py.  Edit the generator, not this file.",
        "# Rating classes encode maximum intended/clamped voltage and maximum",
        "# source/regulator/protection-limited current from docs/net_rules.md.",
        "# Custom rules are evaluated last-match-first, so general rating rules are",
        "# listed first and the high-speed / power-control overrides last.",
        "",
    ]

    # Voltage clearance rules by rating tier.
    for clearance in sorted(by_clear, reverse=True):
        names = sorted(by_clear[clearance])
        lines += [
            f"# Minimum electrical clearance for {clearance:.2f} mm voltage tier.",
            f"(rule \"Rating voltage clearance {clearance:.2f} mm\"",
            f"  (condition \"{or_class(names)}\")",
            f"  (constraint clearance (min {clearance:.2f}mm)))",
            "",
        ]

    # Track-width rules by current tier.
    for width in sorted(by_width, reverse=True):
        names = sorted(by_width[width])
        lines += [
            f"# Minimum track width for the {width:.2f} mm current tier.",
            f"(rule \"Rating current track width {width:.2f} mm\"",
            f"  (condition \"A.Type == 'Track' && ({or_class(names)})\")",
            f"  (constraint track_width (min {width:.2f}mm)))",
            "",
        ]

    lines += [
        "# High-speed rules.  Every high-speed net carries the HighSpeed class in",
        "# addition to its functional class (USB_Diff, SDRAM, Oscillator, Clock,",
        "# HS_FIFO or HS_SPI), so these rules cover all marked high-speed signals.",
        "(rule \"High-speed 3W track clearance\"",
        "  (constraint clearance (min 0.30mm))",
        "  (condition \"A.Type == 'Track' && B.Type == 'Track' && !AB.isCoupledDiffPair() && (A.NetClass == 'HighSpeed' || B.NetClass == 'HighSpeed')\"))",
        "",
        "(rule \"High-speed 3W track-to-via clearance\"",
        "  (constraint clearance (min 0.30mm))",
        "  (condition \"!AB.isCoupledDiffPair() && ((A.Type == 'Track' && B.Type == 'Via' && A.NetClass == 'HighSpeed') || (B.Type == 'Track' && A.Type == 'Via' && B.NetClass == 'HighSpeed'))\"))",
        "",
        "# High-speed layers use the solid GND reference planes built into the",
        "# stackup: F.Cu/In2.Cu reference In1.Cu; In5.Cu/B.Cu reference In6.Cu.",
        "# (The return_path constraint is not available in KiCad 10.0's DRC engine.)",
        "",
        "# USB impedance geometry preserved from the verified stackup rules.",
        "(rule \"USB inner pairs\"",
        "  (condition \"A.Type == 'Track' && (A.Layer == 'In2.Cu' || A.Layer == 'In5.Cu') && A.NetClass == 'USB_Diff'\")",
        "  (constraint track_width (min 0.115mm) (opt 0.115mm) (max 0.115mm)))",
        "",
        "(rule \"USB outer pairs\"",
        "  (condition \"A.Type == 'Track' && (A.Layer == 'F.Cu' || A.Layer == 'B.Cu') && A.NetClass == 'USB_Diff'\")",
        "  (constraint track_width (min 0.1356mm) (opt 0.1356mm) (max 0.1356mm)))",
        "",
        "# USB intra-pair skew and uncoupled fanout limits.",
        "(rule \"USB intra-pair skew\"",
        "  (condition \"A.NetClass == 'USB_Diff'\")",
        "  (constraint skew (within_diff_pairs) (max 0.5mm)))",
        "(rule \"USB uncoupled fanout limit\"",
        "  (condition \"A.NetClass == 'USB_Diff'\")",
        "  (constraint diff_pair_uncoupled (max 5mm)))",
        "",
        "# SDR SDRAM length-matching envelopes.",
        "(rule \"SDRAM DQ skew\"",
        "  (condition \"A.NetClass == 'SDRAM' && (A.NetName == 'sdram_dq*' || A.NetName == 'sdram_dqm*')\")",
        "  (constraint skew (max 52mm)))",
        "(rule \"SDRAM address/control skew\"",
        "  (condition \"A.NetClass == 'SDRAM' && A.NetName == 'sdram_a*' || A.NetClass == 'SDRAM' && A.NetName == 'sdram_ba*' || A.NetClass == 'SDRAM' && (A.NetName == 'sdram_ras_n' || A.NetName == 'sdram_cas_n' || A.NetName == 'sdram_we_n' || A.NetName == 'sdram_cs_n' || A.NetName == 'sdram_cke')\")",
        "  (constraint skew (max 31mm)))",
        "",
        "# Minimal layer changes: at most two vias per high-speed net (one layer",
        "# excursion; endpoint vias only).",
        "(rule \"High-speed via budget\"",
        "  (condition \"A.NetClass == 'HighSpeed'\")",
        "  (constraint via_count (max 2)))",
        "",
        "# Short-route ceilings (board is 75 x 75 mm; limits are chosen above the",
        "# placement's minimum Manhattan path and well below a meandering route).",
        "(rule \"USB maximum route length\"",
        "  (condition \"A.NetClass == 'USB_Diff'\")",
        "  (constraint length (max 115mm)))",
        "(rule \"SDRAM maximum route length\"",
        "  (condition \"A.NetClass == 'SDRAM'\")",
        "  (constraint length (max 55mm)))",
        "(rule \"Oscillator maximum route length\"",
        "  (condition \"A.NetClass == 'Oscillator'\")",
        "  (constraint length (max 50mm)))",
        "(rule \"Clock maximum route length\"",
        "  (condition \"A.NetClass == 'Clock'\")",
        "  (constraint length (max 80mm)))",
        "(rule \"FIFO maximum route length\"",
        "  (condition \"A.NetClass == 'HS_FIFO'\")",
        "  (constraint length (max 110mm)))",
        "(rule \"SPI maximum route length\"",
        "  (condition \"A.NetClass == 'HS_SPI'\")",
        "  (constraint length (max 70mm)))",
        "",
        "# Power-control nets keep the original 0.19 mm floor where their",
        "# 0.1 A rating class would otherwise allow 0.15 mm.",
        "(rule \"Minimum power-control track width\"",
        "  (condition \"A.Type == 'Track' && A.NetClass == 'PowerControl'\")",
        "  (constraint track_width (min 0.19mm)))",
        "",
    ]
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Documentation and schematic net-ratings sheet
# ---------------------------------------------------------------------------

def rating_reason(full: str, entry: dict) -> str:
    bn = entry["base"]
    r = entry["rating"]
    if bn.startswith("unconnected-"):
        return "unconnected single-pad net"
    if r == "GND_0V_4A":
        return "solid GND reference return; worst-case 4 A input-path return"
    if bn == "VBUS":
        return "USB-C 5 V/3 A source; 6 V TVS standoff ceiling"
    if bn in {"EXT_5V_IN", "EXT_5V_RAW", "EXT_5V_PROT"}:
        return "external 5 V input path; 4 A adapter/eFuse ceiling, 6 V TVS clamp"
    if bn == "SYS_5V":
        return "source mux output; 4 A input-path ceiling, 6 V clamp"
    if bn == "USB_5V_PROT":
        return "USB eFuse output; 3 A current limit upper tolerance"
    if bn == "+5V_HOST":
        return "TPS63070 4.98 V rail; 2 A regulator ceiling"
    if bn == "HOST_VBUS":
        return "switched USB-A VBUS; 1 A switch ceiling"
    if bn in {"BUCK0_SW", "BUCK1_SW"}:
        return "TPS62130 3 A switching node"
    if bn in {"BB0_L1", "BB0_L2", "BB1_L1", "BB1_L2"}:
        return "TPS63070 3.6 A switch node (rounded to 4 A)"
    if bn == "+3V3":
        return "TPS63070 3.3 V rail; 2 A output ceiling"
    if bn in {"+2V5", "+2V5_REG"}:
        return "TPS62130 2.5 V rail; 3 A output rating"
    if bn == "+1V1":
        return "TPS62130 1.1 V core rail; 3 A output rating"
    if bn == "EXP_3V3":
        return "switched expansion 3.3 V; 250 mA load, 0.5 A limit class"
    if bn in {"UART_PHY_3V3", "UART_PLL_3V3", "UART_VCORE", "FIFO_VCCD",
              "FIFO_VCCA", "FIFO_VCORE", "FIFO_PHY_3V3", "FIFO_PLL_3V3"}:
        return "filtered/local 3.3 V bridge rail; 0.5 A local ceiling"
    if bn == "AON_3V0":
        return "TPS7A1601 always-on 2.98 V rail; 100 mA LDO ceiling"
    if bn == "AON_RAW":
        return "control-branch input from external 5 V; 6 V clamp, 0.1 A"
    if entry["hs"] == "usb":
        return "USB differential pair; 3.3 V signal domain"
    if entry["hs"] == "sdram":
        return "SDR SDRAM bus; 3.3 V signal domain"
    if entry["hs"] == "osc":
        return "crystal/oscillator clock; 3.3 V signal domain"
    if entry["hs"] == "clock":
        return "generated/config clock; 3.3 V signal domain"
    if entry["hs"] == "fifo":
        return "FT232H FIFO parallel bus; 3.3 V signal domain"
    if entry["hs"] == "spi":
        return "SPI configuration/application bus; 3.3 V signal domain"
    if entry["hs"] == "other":
        return "USB single-ended PHY interface; 3.3 V signal domain"
    if r == "V6_I0A1":
        return "5 V input/control or 5 V-domain logic; 0.1 A signal ceiling"
    if r == "GND_0V_4A":
        return "ground reference"
    return "3.3 V logic/control signal; 0.1 A signal ceiling"


def build_doc(ratings: dict[str, dict]):
    real = sorted((n for n in ratings if not n.startswith("unconnected-")),
                  key=lambda s: s.lower())
    lines = [
        "# Net ratings, net classes and routing rules",
        "",
        "Generated by [`scripts/net_rules.py`](../scripts/net_rules.py). Every",
        "board net is assigned a **rating class** from its highest intended or",
        "fault-clamped voltage and its highest source/regulator/protection-limited",
        "current. The same values are shown on the [`net_ratings.kicad_sch`]",
        "schematic reference sheet (sheet *Net ratings and routing rules*) and are",
        "encoded in the project net classes and `roco_pcb.kicad_dru`; `check.py`",
        "verifies every board net has a rating pattern and the rule set loads.",
        "",
        "## Rating basis",
        "",
        "- **6 V** is the 5 V rail tolerance plus the 6.0 V standoff of the input",
        "  TVS clamps (`D3`, `D4`). The board is USB-C 5 V / 3 A and external",
        "  5 V / 4 A only; a 20 V USB-PD source is outside the designed input",
        "  envelope. The input path is protected by `D3`/`D4` and the eFuses.",
        "  The 0.15 mm process clearance floor is sufficient for this maximum 6 V",
        "  envelope and is already met by the QFN/0603 land patterns.",
        "- **4 V, 2.8 V, 1.3 V** are the 3.3 V, 2.5 V and 1.1 V rail ceilings",
        "  (including regulator tolerance/headroom), and 0 V for ground.",
        "- **Currents** are the highest source or protection limits: USB-C 3 A,",
        "  external 5 V 4 A (`U6` upper current-limit tolerance), `SYS_5V` 4 A,",
        "  `+5V_HOST` 2 A (`TPS63070` 2 A output ceiling), `HOST_VBUS` 1 A",
        "  (`TPS2553` ceiling), `+3V3` 2 A (`TPS63070` output ceiling), `+1V1` and",
        "  `+2V5` 3 A (`TPS62130` rating), buck-boost switch nodes 4 A",
        "  (`TPS63070` 3.6 A switch current rounded up). Local/filtered 3.3 V",
        "  rails use 0.5 A; 5 V/3.3 V control and signal nets use 0.1 A.",
        "- Ground is marked 0 V / 4 A and is implemented by the solid",
        "  In1/In4/In6 reference planes and via arrays; the 0.5 mm track floor is a",
        "  fallback for any non-plane ground connection.",
        "- Single-pin `unconnected-*` nets are assigned `NC_0V_0A` by the",
        "  `unconnected-*` pattern; they carry no routing current.",
        "",
        "## Classes and rules",
        "",
        "Each real net gets its rating class plus any functional class",
        "(`Power`, `PowerControl`, `Switch`, `USB_Diff`, `SDRAM`, `Oscillator`,",
        "`Clock`, `HS_FIFO`, `HS_SPI`) and, when marked high-speed, the",
        "`HighSpeed` umbrella class. High-speed nets are drawn in orange on the",
        "schematic; rating-tier colours mark the remaining nets.",
        "",
        "| Rating class | Max V | Max I | Clearance min | Track width min |",
        "| --- | ---: | ---: | ---: | ---: |",
    ]
    for cls, (v, i, clearance, width, _) in RATING_DEFS.items():
        if cls == "NC_0V_0A":
            continue
        lines.append(f"| `{cls}` | {v:g} V | {i:g} A | {clearance:.2f} mm | {width:.2f} mm |")
    lines += [
        "",
        "The project net classes carry the same clearance and optimal track",
        "width; `roco_pcb.kicad_dru` enforces them as DRC minimums. High-speed",
        "rules override the rating floor with:",
        "",
        "- 0.30 mm 3W clearance between high-speed tracks/vias (coupled pairs",
        "  excluded from the 3W check);",
        "- solid `In1.Cu`/`In6.Cu` GND reference under `F.Cu`/`In2.Cu` and",
        "  `In5.Cu`/`B.Cu` (stackup placement requirement; KiCad 10.0 does not",
        "  implement the newer `return_path` custom constraint);",
        "- at most **2 vias per high-speed net** (endpoint layer changes only;",
        "  `via_count` DRC rule);",
        "- maximum routed length by high-speed class: `USB_Diff` 115 mm, `SDRAM`",
        "  55 mm, `Oscillator` 50 mm, `Clock` 80 mm, `HS_FIFO` 110 mm, `HS_SPI`",
        "  70 mm; USB pairs also have 0.5 mm intra-pair skew and 5 mm maximum",
        "  uncoupled fanout; SDRAM keeps its 52 mm DQ / 31 mm address-control",
        "  skew envelopes.",
        "",
        "These ceilings are deliberately above the placement's minimum Manhattan",
        "paths (for example `UART_USB_D` ~97 mm, `FT_FIFO_CLK` ~54 mm,",
        "`clk_24` ~35 mm, `FT_FIFO_D0` ~76 mm) but prevent meandering routes.",
        "",
        "## Every real net",
        "",
        "| Net | Max V | Max I | Rating | Functional | High speed | Basis |",
        "| --- | ---: | ---: | --- | --- | --- | --- |",
    ]
    for full in real:
        e = ratings[full]
        funcs = ", ".join(c for c in e["funcs"]
                         if c not in HIGH_SPEED_CLASSES or c == "HighSpeed")
        funcs = ", ".join(c for c in e["classes"]
                         if c not in RATING_DEFS and c != "HighSpeed") or "—"
        hs = "yes (`HighSpeed`)" if e["hs"] else "—"
        lines.append(
            f"| `{full}` | {VOLT_LABEL[e['rating']]} | {CURR_LABEL[e['rating']]} | "
            f"`{e['rating']}` | {funcs} | {hs} | {rating_reason(full, e)} |"
        )
    lines += [
        "",
        f"Plus {sum(n.startswith('unconnected-') for n in ratings)} single-pin "
        "`unconnected-*` nets in `NC_0V_0A` (0 V, 0 A, no routing current).",
        "",
    ]
    return "\n".join(lines)


def kicad_escape(s: str) -> str:
    return s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")


def build_ratings_sheet(ratings: dict[str, dict]):
    real = sorted((n for n in ratings if not n.startswith("unconnected-")),
                  key=lambda s: s.lower())
    half = (len(real) + 1) // 2
    columns = [real[:half], real[half:]]
    header = [
        "NET | MAX V | MAX I | RATING CLASS | FUNCTIONS / HIGH SPEED",
        "-" * 92,
    ]

    def row(n):
        e = ratings[n]
        funcs = ", ".join(c for c in e["classes"]
                          if c not in RATING_DEFS and c != "HighSpeed")
        hn = "HIGH-SPEED" if e["hs"] else ""
        tail = ", ".join(x for x in (funcs, hn) if x)
        return f"{n} | {VOLT_LABEL[e['rating']]} | {CURR_LABEL[e['rating']]} | {e['rating']} | {tail or '-'}"

    sheet_uuid = str(uuid.uuid5(uuid.NAMESPACE_URL, "roco:net_ratings:sheet"))
    items = []
    def text(txt, x, y, size=1.0, bold=False, color=None):
        uid = str(uuid.uuid5(uuid.NAMESPACE_URL, f"roco:net_ratings:{len(items)}:{txt[:40]}"))
        font = f"(size {size} {size})"
        if bold:
            font = f"(size {size} {size}) (bold yes)"
        if color:
            font += f" (color {color})"
        items.append(
            f'\t(text "{kicad_escape(txt)}"\n'
            f'\t\t(exclude_from_sim no)\n'
            f'\t\t(at {x} {y} 0)\n'
            f'\t\t(effects (font {font}) (justify left top))\n'
            f'\t\t(uuid "{uid}")\n'
            f'\t)'
        )

    text("ROCO net ratings & routing rules", 18, 18, size=5.0, bold=True, color="0 51 160 255")
    note = (
        "Every connection is marked with its highest intended/clamped voltage and "
        "source/protection-limited current. 6 V = 5 V rail + TVS standoff; "
        "4 V = 3.3 V rail ceiling; 2.8 V = 2.5 V rail; 1.3 V = 1.1 V core; "
        "0 V = ground/NC. Orange net-class wires are HighSpeed (USB/SDRAM/clocks/FIFO/SPI/USB PHY).\n"
        "DRC: rating clearance = 0.15 mm minimum for the 6 V envelope; min track width by current tier "
        "(4 A 2.00, 3 A 1.50, 2 A 1.00, 1 A 0.80, 0.5 A 0.50, 0.1 A 0.15/0.25 mm); "
        "high-speed max 2 vias, 0.30 mm 3W spacing, solid GND reference, and route-length ceilings "
        "USB 115 / SDRAM 55 / Oscillator 50 / Clock 80 / FIFO 110 / SPI 70 mm.\n"
        "Unconnected single-pin nets: 188 x NC_0V_0A (0 V, 0 A). Details: docs/net_rules.md."
    )
    text(note, 18, 31, size=1.9, color="70 90 110 255")
    for ci, col in enumerate(columns):
        x = 18 if ci == 0 else 430
        y = 76
        block = "\n".join(header + [row(n) for n in col])
        text(block, x, y, size=2.2, color="20 30 40 255")
    return (
        "(kicad_sch\n"
        "\t(version 20260306)\n"
        '\t(generator "eeschema")\n'
        '\t(generator_version "10.0")\n'
        f'\t(uuid "{sheet_uuid}")\n'
        '\t(paper "A1")\n'
        '\t(title_block\n'
        '\t\t(title "ROCO net ratings and routing rules")\n'
        '\t\t(company "Ronak Jain")\n'
        '\t)\n'
        '\t(lib_symbols)\n'
        + "\n".join(items) + "\n"
        ")\n"
    )


def update_root_sheet():
    """Add one reference sheet symbol if not already present."""
    text = ROOT_SCH.read_text()
    if 'Sheetfile" "net_ratings.kicad_sch"' in text:
        return
    root_uuid = re.search(r'^\t\(uuid "([^"]+)"\)', text, re.M).group(1)
    sheet_uuid = str(uuid.uuid5(uuid.NAMESPACE_URL, "roco:net_ratings:sheet-symbol"))
    symbol = f'''\t(sheet
\t\t(at 20 310)
\t\t(size 100 25)
\t\t(exclude_from_sim no)
\t\t(in_bom yes)
\t\t(on_board yes)
\t\t(dnp no)
\t\t(stroke
\t\t\t(width 0.1524)
\t\t\t(type solid)
\t\t)
\t\t(fill
\t\t\t(color 0 0 0 0)
\t\t)
\t\t(uuid "{sheet_uuid}")
\t\t(property "Sheetname" "Net ratings and routing rules"
\t\t\t(at 20 308.73 0)
\t\t\t(show_name no)
\t\t\t(do_not_autoplace no)
\t\t\t(effects
\t\t\t\t(font
\t\t\t\t\t(size 1.27 1.27)
\t\t\t\t)
\t\t\t\t(justify left bottom)
\t\t\t)
\t\t)
\t\t(property "Sheetfile" "net_ratings.kicad_sch"
\t\t\t(at 20 335.27 0)
\t\t\t(show_name no)
\t\t\t(do_not_autoplace no)
\t\t\t(effects
\t\t\t\t(font
\t\t\t\t\t(size 1.27 1.27)
\t\t\t\t)
\t\t\t\t(justify left top)
\t\t\t)
\t\t)
\t\t(instances
\t\t\t(project "roco_pcb"
\t\t\t\t(path "/{root_uuid}"
\t\t\t\t\t(page "18")
\t\t\t\t)
\t\t\t)
\t\t)
\t)
'''
    # Insert the new sheet before sheet_instances.
    marker = "\t(sheet_instances\n"
    idx = text.index(marker)
    text = text[:idx] + symbol + text[idx:]
    # Add a small explanatory note next to the reference sheet symbol.
    note_uuid = str(uuid.uuid5(uuid.NAMESPACE_URL, "roco:net_ratings:root-note"))
    note = (
        f'\t(text "Net ratings, voltage/current classes and high-speed limits: see the reference sheet and docs/net_rules.md."\n'
        f'\t\t(at 128 324 0)\n'
        f'\t\t(effects (font (size 1.1 1.1) (color 70 90 110 255)) (justify left))\n'
        f'\t\t(uuid "{note_uuid}")\n'
        f'\t)\n'
    )
    idx = text.index(marker)
    text = text[:idx] + note + text[idx:]
    ROOT_SCH.write_text(text)


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def main():
    board = P.LoadBoard(str(BOARD))
    nets = sorted({q.GetNetname() for f in board.GetFootprints() for q in f.Pads() if q.GetNetname()})
    ratings = classify(nets)

    project = json.loads(PROJECT.read_text())
    existing_classes = {c["name"]: c for c in project["net_settings"]["classes"]}
    default_cls = existing_classes["Default"]
    classes = build_classes()
    classes[0] = default_cls
    # Verify all classes referenced exist.
    by_name = {c["name"]: c for c in classes}
    missing = set()
    patterns = []
    seen = set()
    for full in sorted(nets):
        e = ratings[full]
        if full.startswith("unconnected-"):
            key = ("unconnected-*", "NC_0V_0A")
            if key not in seen:
                seen.add(key)
                patterns.append({"netclass": key[1], "pattern": key[0]})
            if "NC_0V_0A" not in by_name:
                missing.add("NC_0V_0A")
            continue
        for cls in e["classes"]:
            if cls not in by_name:
                missing.add(cls)
            key = (full, cls)
            if key not in seen:
                seen.add(key)
                patterns.append({"netclass": cls, "pattern": full})
    if missing:
        raise RuntimeError(f"missing net classes: {sorted(missing)}")
    project["net_settings"]["classes"] = classes
    project["net_settings"]["netclass_patterns"] = patterns
    project["net_settings"]["netclass_assignments"] = {}
    PROJECT.write_text(json.dumps(project, indent=2) + "\n")
    DRU.write_text(build_dru(ratings))
    DOC.write_text(build_doc(ratings))
    RATINGS_SCH.write_text(build_ratings_sheet(ratings))
    update_root_sheet()
    print(f"nets: {len(nets)} ({sum(n.startswith('unconnected-') for n in nets)} NC, "
          f"{sum(not n.startswith('unconnected-') for n in nets)} real)")
    print(f"classes: {len(classes)}, patterns: {len(patterns)}")
    for c in sorted({r['rating'] for r in ratings.values()}):
        print(f"  {c}: {sum(1 for r in ratings.values() if r['rating'] == c)}")
    print(f"high-speed nets: {sum(1 for r in ratings.values() if r['hs'])}")


if __name__ == "__main__":
    main()
