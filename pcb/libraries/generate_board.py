#!/usr/bin/env python3
"""Generate the initial six-layer roco_pcb floorplan from the schematic netlist.

The board is a floorplan only: all 316 footprints carry their exact reference,
value, footprint and pad net assignments, but no copper routing is added yet.
Connectivity for placement comes from the schematic leaf-sheet membership and
symbol coordinates, so passives start near the IC or connector they belong to.

Stackup intent (Lattice guidance for the 0.8 mm CABGA381):
  L1  F.Cu     signal / components
  L2  In1.Cu   solid GND reference for top-side high-speed USB and SDRAM
  L3  In2.Cu   routing / stripline
  L4  In3.Cu   solid GND reference
  L5  In4.Cu   split power rails
  L6  B.Cu     signal / components
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import uuid
from collections import defaultdict, Counter
from pathlib import Path

PCB = Path(__file__).resolve().parent.parent
REPO = PCB.parent
STOCK = Path(os.getenv(
    "KICAD10_FOOTPRINT_DIR",
    "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints",
))
if not STOCK.is_dir():
    STOCK = Path("/usr/share/kicad/footprints")

BOARD_W = 102.0
BOARD_H = 66.0
BOARD_MARGIN = 0.5
PLACE_GAP = 0.32
BOARD_RADIUS = 3.5
OVERHANG_REFS = {"J1", "J2", "J20", "J21", "J22"}
EDGE_CLEARANCE = 0.30
LAYER_ORDER = ("F.Cu", "In1.Cu", "In2.Cu", "In3.Cu", "In4.Cu", "B.Cu")
PASSIVE_GRID = 0.25
PASSIVE_ORIGIN = (2.5, 1.5)
SMALL_PITCH = (3.5, 2.0)
MEDIUM_PITCH = (4.0, 2.5)
LARGE_PITCH = (5.0, 3.5)

# ---------------------------------------------------------------------------
# Minimal S-expression parser preserving source spans, so footprint blocks can
# be re-emitted verbatim with only the reference/value/pad-net edits applied.
# ---------------------------------------------------------------------------


class Block:
    def __init__(self, text, start=0):
        self.text = text
        self.start = start
        self.end = start
        self.children = []
        self.args = []

    def all(self, name):
        return [child for child in self.children if child.args and child.args[0] == name]

    def one(self, name):
        return next(iter(self.all(name)))

    def raw(self):
        return self.text[self.start:self.end]


def parse(text):
    stack = []
    block = None
    for token in re.finditer(r'"(?:\\.|[^"\\])*"|[()]|[^\s()"]+', text):
        value = token[0]
        if value == "(":
            block = Block(text, token.start())
            if stack:
                stack[-1].children.append(block)
            stack.append(block)
        elif value == ")":
            block = stack.pop()
            block.end = token.end()
        else:
            stack[-1].args.append(value.strip('"'))
    return block


def fmt(value):
    text = f"{value:.4f}".rstrip("0").rstrip(".")
    return "0" if text in ("", "-0") else text


def natural_key(ref):
    match = re.fullmatch(r"([A-Za-z]+)(\d+)", ref)
    return (match.group(1), int(match.group(2))) if match else (ref, 0)


# ---------------------------------------------------------------------------
# Footprint geometry
# ---------------------------------------------------------------------------


def rotate_bbox(box, angle):
    """Rotate a local bbox using KiCad's footprint rotation convention."""
    x0, y0, x1, y1 = box
    angle = int(angle) % 360
    if angle == 0:
        return (x0, y0, x1, y1)
    if angle == 90:      # (x, y) -> (y, -x)
        return (y0, -x1, y1, -x0)
    if angle == 180:
        return (-x1, -y1, -x0, -y0)
    if angle == 270:     # (x, y) -> (-y, x)
        return (-y1, x0, -y0, x1)
    raise ValueError(f"unsupported footprint angle {angle}")


def bbox_union(boxes):
    xs0, ys0, xs1, ys1 = zip(*boxes)
    return (min(xs0), min(ys0), max(xs1), max(ys1))


def shape_points(shape):
    name = shape.args[0]
    if name in ("fp_rect", "fp_line"):
        start = shape.one("start").args[1:3]
        end = shape.one("end").args[1:3]
        x0, y0 = float(start[0]), float(start[1])
        x1, y1 = float(end[0]), float(end[1])
        return [(x0, y0), (x1, y1)]
    if name == "fp_circle":
        center = shape.one("center").args[1:3]
        end = shape.one("end").args[1:3]
        cx, cy = float(center[0]), float(center[1])
        ex, ey = float(end[0]), float(end[1])
        r = ((ex - cx) ** 2 + (ey - cy) ** 2) ** 0.5
        return [(cx - r, cy - r), (cx + r, cy + r)]
    if name == "fp_arc":
        pts = []
        for key in ("start", "mid", "end"):
            if shape.all(key):
                a = shape.one(key).args[1:3]
                pts.append((float(a[0]), float(a[1])))
        return pts
    if name == "fp_poly":
        return [(float(xy.args[1]), float(xy.args[2]))
                for xy in shape.one("pts").all("xy")]
    return []


def shape_layer(shape):
    return shape.one("layer").args[1] if shape.all("layer") else ""


def shape_half_stroke(shape):
    if shape.all("stroke"):
        st = shape.one("stroke")
        if st.all("width"):
            return abs(float(st.one("width").args[1])) / 2.0
    if shape.all("width"):
        return abs(float(shape.one("width").args[1])) / 2.0
    return 0.0


class FootprintDef:
    def __init__(self, lib, name):
        self.lib = lib
        self.name = name
        self.path = footprint_path(lib, name)
        self.text = self.path.read_text()
        self.root = parse(self.text)
        self.pads = self._extract_pads()
        self.bbox = self._bbox()

    def _extract_pads(self):
        pads = []
        for pad in self.root.all("pad"):
            number = pad.args[1]
            at = pad.one("at").args[1:]
            x, y = float(at[0]), float(at[1])
            pad_angle = float(at[2]) if len(at) > 2 else 0.0
            size = pad.one("size").args[1:3]  # skip the literal 'size' token
            w, h = float(size[0]), float(size[1])
            if int(pad_angle) % 180:
                w, h = h, w
            pads.append((number, x, y, w, h))
        return pads

    def _bbox(self):
        # Prefer the F.CrtYd polygon: it is what DRC uses for overlap checks.
        crtyd = []
        for child in self.root.children:
            if child.args and child.args[0].startswith("fp_") and \
                    shape_layer(child) == "F.CrtYd":
                pts = shape_points(child)
                if pts:
                    half = shape_half_stroke(child)
                    xs = [p[0] for p in pts]
                    ys = [p[1] for p in pts]
                    crtyd.append((min(xs) - half, min(ys) - half,
                                  max(xs) + half, max(ys) + half))
        if crtyd:
            return bbox_union(crtyd)

        # A few vendor footprints have no courtyard. Use the union of pads,
        # silkscreen and fab outlines with a small clearance.
        boxes = []
        for number, x, y, w, h in self.pads:
            boxes.append((x - w / 2, y - h / 2, x + w / 2, y + h / 2))
        for child in self.root.children:
            if child.args and child.args[0].startswith("fp_") and \
                    shape_layer(child) in ("F.SilkS", "F.Fab"):
                pts = shape_points(child)
                if pts:
                    half = shape_half_stroke(child)
                    xs = [p[0] for p in pts]
                    ys = [p[1] for p in pts]
                    boxes.append((min(xs) - half, min(ys) - half,
                                  max(xs) + half, max(ys) + half))
        if not boxes:
            raise ValueError(f"no geometry for {self.lib}:{self.name}")
        x0, y0, x1, y1 = bbox_union(boxes)
        return (x0 - 0.3, y0 - 0.3, x1 + 0.3, y1 + 0.3)

    def embedded(self, ref, value, x, y, angle, node_net, text_overrides=None):
        """Emit a board footprint with reference/value updates and pad nets."""
        text_overrides = text_overrides or {}
        body = []
        trimmed = False
        skip = {"version", "generator", "generator_version", "layer",
                "at", "uuid", "tstamp", "tedit"}
        for child in self.root.children:
            if not child.args:
                continue
            kind = child.args[0]
            if kind in skip:
                continue
            raw = child.raw()
            if kind == "property" and len(child.args) > 1:
                prop = child.args[1]
                new_value = ref if prop == "Reference" else value if prop == "Value" else None
                if new_value is not None:
                    match = re.match(
                        r'\(property\s+"[^"]*"\s+("(?:\\.|[^"\\])*"|[^\s()]+)', raw)
                    if not match:
                        raise ValueError(f"cannot rewrite property {prop} in {self.path}")
                    raw = raw[:match.start(1)] + json.dumps(new_value) + raw[match.end(1):]
            elif kind == "fp_text" and len(child.args) > 1:
                text_kind = child.args[1]
                if text_kind == "user" and 'F.SilkS' in raw:
                    # Drop stale library decoration text (e.g. Designator9);
                    # references are laid out separately on silkscreen.
                    continue
                new_value = ref if text_kind == "reference" else \
                    value if text_kind == "value" else None
                if new_value is not None:
                    match = re.match(
                        r'\(fp_text\s+(?:reference|value)\s+("(?:\\.|[^"\\])*"|[^\s()]+)', raw)
                    if not match:
                        raise ValueError(f"cannot rewrite fp_text {text_kind} in {self.path}")
                    raw = raw[:match.start(1)] + json.dumps(new_value) + raw[match.end(1):]
            elif kind == "pad":
                number = child.args[1]
                net = node_net.get((ref, number))
                if net and "(net " not in raw:
                    code, name = net
                    assert raw.endswith(")")
                    raw = raw[:-1] + f' (net {code} {json.dumps(name)})' + ")"
            elif kind == "fp_line" and shape_layer(child) == "F.SilkS":
                # Edge connectors can push their shell outline past
                # Edge.Cuts; trim the inside part so DRC stays clean.
                clipped = clip_silk_line(raw, child, x, y, angle)
                if clipped is None:
                    trimmed = True
                    continue
                if clipped != raw:
                    trimmed = True
                raw = clipped
            if kind in ("property", "fp_text", "pad") and int(angle) % 360:
                # KiCad stores text and pad angles as board-absolute values;
                # rotate them with the footprint so the embedded copy matches
                # its library footprint and pads have the right orientation.
                match = re.search(r"\(at\s+([^)]*)\)", raw)
                if match:
                    parts = match.group(1).split()
                    if len(parts) >= 3 and re.fullmatch(r"-?\d+(?:\.\d+)?", parts[2]):
                        parts[2] = fmt((float(parts[2]) + angle) % 360)
                    elif len(parts) == 2:
                        parts.append(fmt(angle % 360))
                    else:
                        parts = [parts[0], parts[1], fmt(angle % 360)]
                    at_new = "(at " + " ".join(parts) + ")"
                    raw = raw[:match.start()] + at_new + raw[match.end():]
            if kind == "property" and len(child.args) > 2:
                prop = child.args[1]
            elif kind == "fp_text" and len(child.args) > 1:
                prop = {"reference": "Reference", "value": "Value"}.get(
                    child.args[1])
            else:
                prop = None
            if prop in text_overrides:
                ov = text_overrides[prop]
                lx, ly = ov["at"]
                ta = ov.get("angle", 0)
                ts = ov.get("size")
                tt = ov.get("thickness")
                layer = ov.get("layer")
                raw = re.sub(r"\(at\s+[^)]*\)",
                             f"(at {fmt(lx)} {fmt(ly)} {fmt(ta)})", raw,
                             count=1)
                if layer is not None:
                    raw = re.sub(r'\(layer\s+"?[^")\s]+"?\)',
                                 f'(layer "{layer}")', raw, count=1)
                if ts is not None:
                    raw = re.sub(r"\(size\s+[-\d.]+\s+[-\d.]+\)",
                                 f"(size {fmt(ts)} {fmt(ts)})", raw, count=1)
                if tt is not None:
                    raw = re.sub(r"\(thickness\s+[-\d.]+\)",
                                 f"(thickness {fmt(tt)})", raw, count=1)
                if ov.get("hide") and "(hide yes)" not in raw:
                    raw = raw.replace('(layer "F.Fab")',
                                      '(layer "F.Fab")\n\t\t(hide yes)', 1)
                    if "(hide yes)" not in raw:
                        raw = raw.replace('(layer "F.SilkS")',
                                          '(layer "F.SilkS")\n\t\t(hide yes)', 1)
            body.append("    " + raw.replace("\n", "\n    "))
        # A trimmed footprint no longer matches its library copy; drop the
        # library link so the board stays self-consistent under DRC.
        fp_id = self.name if trimmed else self.lib + ":" + self.name
        out = [f'  (footprint {json.dumps(fp_id)}',
               '    (layer "F.Cu")',
               f'    (uuid "{uuid.uuid5(uuid.NAMESPACE_URL, "roco-pcb:" + ref)}")',
               f'    (at {fmt(x)} {fmt(y)}' + (f" {fmt(angle)}" if int(angle) % 360 else "") + ")"]
        out.extend(body)
        out.append("  )")
        return "\n".join(out)


_DEFS = {}


def footprint_path(lib, name):
    if lib == "roco":
        return PCB / "libraries" / "roco.pretty" / (name + ".kicad_mod")
    return STOCK / (lib + ".pretty") / (name + ".kicad_mod")


def footprint_def(lib, name):
    key = (lib, name)
    if key not in _DEFS:
        _DEFS[key] = FootprintDef(lib, name)
    return _DEFS[key]


# ---------------------------------------------------------------------------
# Netlist and schematic metadata
# ---------------------------------------------------------------------------


def export_netlist(path):
    cli = os.getenv("KICAD_CLI")
    if not cli:
        cli = shutil.which("kicad-cli")
    if not cli:
        default = Path("/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli")
        if default.is_file():
            cli = str(default)
    if not cli:
        raise SystemExit("kicad-cli not found; pass --netlist to reuse an exported netlist")
    path.parent.mkdir(parents=True, exist_ok=True)
    cmd = [cli, "sch", "export", "netlist", "--format", "kicadsexpr",
           "-o", str(path), str(PCB / "roco_pcb.kicad_sch")]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0 or not path.is_file():
        raise SystemExit(f"netlist export failed:\n{result.stdout}\n{result.stderr}")


def parse_netlist(path):
    root = parse(path.read_text())
    comps = {}
    for comp in root.one("components").all("comp"):
        ref = comp.one("ref").args[1]
        comps[ref] = (comp.one("value").args[1], comp.one("footprint").args[1])
    nets = {}
    node_net = {}
    for net in root.one("nets").all("net"):
        code = int(net.one("code").args[1])
        name = net.one("name").args[1]
        nets[code] = name
        for node in net.all("node"):
            ref = node.one("ref").args[1]
            pin = node.one("pin").args[1]
            if (ref, pin) in node_net:
                raise ValueError(f"duplicate netlist node {ref}.{pin}")
            node_net[(ref, pin)] = (code, name)
    return comps, nets, node_net


def netlist_sheets(path):
    """Return {ref: sheet_file} from a KiCad netlist export."""
    root = parse(path.read_text())
    sheets = {}
    for comp in root.one("components").all("comp"):
        ref = comp.one("ref").args[1]
        for prop in comp.all("property"):
            if prop.all("name") and prop.one("name").args[1] == "Sheetfile":
                sheets[ref] = prop.one("value").args[1]
    return sheets


def schematic_positions():
    """Return {ref: [(sheet_file, x, y), ...]} from the leaf schematics."""
    positions = defaultdict(list)
    for path in sorted(PCB.glob("*.kicad_sch")):
        if path.name == "roco_pcb.kicad_sch":
            continue
        root = parse(path.read_text())
        for sym in root.all("symbol"):
            if not sym.all("lib_id") or not sym.all("at"):
                continue
            props = {p.args[1]: p.args[2] for p in sym.all("property")
                     if len(p.args) >= 3}
            ref = props.get("Reference", "")
            if not ref or ref.startswith("#") or len(ref) < 2 or ref.endswith("?"):
                continue
            at = sym.one("at").args[1:3]
            positions[ref].append((path.name, float(at[0]), float(at[1])))
    return positions


def is_passive(ref):
    return re.match(r"[A-Za-z]+", ref).group(0) in ("C", "R", "FB")


# Non-passive anchor: (courtyard bbox centre x, y), rotation angle.
# Left: USB-C / external 5 V input, protection, source mux, supervisors and
# regulators. Centre: FPGA, SDRAM, flash, bypass ring. Right: hub, FTDI, FIFO
# isolation, expansion headers and USB host. Bottom: controls and headers.
ANCHORS = {
    # --- Centre: FPGA, memory, isolation ---
    "U1": ((51, 33.2464), 0),
    "U10": ((51, 7.31), 90),
    "U11": ((32.03, 4.94), 0),
    "U40": ((69.02, 17.48), 0),
    "U36": ((69.02, 29.2), 0),
    "U37": ((69.02, 37.02), 0),
    "Q30": ((72.2, 22.46), 0),
    # --- Left: power entry and protection ---
    "J1": ((8.2, 2.58), 180),
    "J2": ((18.41, 5.84), 0),
    "U31": ((11.75, 8.2), 0),
    "D1": ((4.47, 13.93), 0),
    "D3": ((11.18, 13.93), 0),
    "D4": ((19.09, 13.93), 0),
    "U2": ((5, 22.73), 0),
    "U3": ((11, 22.73), 0),
    "U4": ((17, 22.73), 0),
    "U6": ((23, 22.73), 0),
    "U51": ((29, 22.73), 0),
    "U52": ((35, 22.73), 0),
    "U5": ((5, 29.92), 0),
    "D2": ((11, 29.92), 0),
    "U7": ((17, 29.92), 0),
    "U8": ((23, 29.92), 0),
    "U9": ((29, 29.92), 0),
    "TP1": ((34.4, 37.6), 0),
    # --- Left/bottom: regulators ---
    "U53": ((4.2, 41), 180),
    "L1": ((9.5, 41), 0),
    "U55": ((19.45, 41), 0),
    "L3": ((24.75, 41), 0),
    "U54": ((4.2, 54.3), 180),
    "L2": ((9.5, 54.3), 0),
    "U56": ((19.45, 54.3), 0),
    "L4": ((24.75, 54.3), 0),
    "TP2": ((3.65, 63.55), 0),
    "TP3": ((8.18, 63.55), 0),
    "TP4": ((12.71, 63.55), 0),
    "TP5": ((17.24, 63.55), 0),
    "TP6": ((21.77, 63.55), 0),
    # --- Bottom: clock, controls, headers ---
    "Y1": ((42.6, 52.8), 0),
    "J40": ((45.81, 61.6), 90),
    "J41": ((60, 62.875), 90),
    "SW1": ((49.7, 51.25), 0),
    "SW2": ((54.9, 51.25), 0),
    "SW3": ((60.1, 51.25), 0),
    "SW4": ((65.3, 51.25), 0),
    "D20": ((49.7, 55), 0),
    "D21": ((54.9, 55), 0),
    "D22": ((60.1, 55), 0),
    "D23": ((65.3, 55), 0),
    "D24": ((34.4, 39.95), 0),
    "D25": ((34.4, 46.25), 0),
    "D26": ((34.4, 52.55), 0),
    # --- Right/top: USB hub, crystals, expansion headers ---
    "U30": ((69.02, 5.04), 0),
    "Y2": ((82.76, 4.49), 0),
    "J21": ((97.97, 8.81), 0),
    "J22": ((97.97, 24.15), 0),
    "U24": ((75.16, 10.78), 0),
    "U25": ((82.32, 10.78), 0),
    # --- Right/middle: FT2232H, FT232H, EEPROMs, crystals ---
    "U32": ((81.25, 25.61), 0),
    "U34": ((90.55, 15.71), 0),
    "Y3": ((92.49, 33.57), 0),
    "U33": ((81.25, 39.36), 0),
    "U35": ((90.55, 39.09), 0),
    "Y4": ((98.22, 38.17), 0),
    # --- Right/bottom: USB full-speed host ---
    "U20": ((71.1, 60.2), 0),
    "U21": ((85.4, 51.4), 0),
    "U22": ((79.43, 53.7), 0),
    "U23": ((74.9, 52.5), 0),
    "J20": ((91.5, 62), 0),
}

# Passive neighbourhood boxes (clusters of related parts share a zone).
ZONES = {
    "controls": (39.01, 46.28, 67.11, 65.5),
    "entry": (0.8947, 0.8986, 25.95, 17.34),
    "ftdi": (74.62, 0.8986, 101.1, 46.28),
    "host": (67.28, 46.28, 85, 65.5),
    "isolation": (63.08, 19.32, 74.62, 46.28),
    "leftpower": (1.05, 19.15, 37.20, 34.05),
    "buck-core": (1.25, 35.75, 14.10, 48.65),
    "buck-aux": (1.25, 49.35, 14.10, 61.85),
    "boost-io": (14.55, 35.75, 29.05, 48.65),
    "boost-host": (14.55, 49.35, 29.05, 61.85),
    "status": (32.21, 38.64, 39.91, 57.06),
    "topright": (62.81, 0.8986, 101.1, 19.32),
    "u10": (38.83, 0.8986, 62.63, 19.59),
    "u11": (26.13, 0.8986, 38.65, 19.05),
}

ANCHOR_ZONE = {}
for _zone, _refs in {
    "entry": ("J1", "J2", "U31", "D1", "D3", "D4"),
    "u11": ("U11",),
    "u10": ("U10",),
    "leftpower": ("U2", "U3", "U4", "U5", "U6", "U7", "D2",
                  "U51", "U52", "U8", "U9", "TP1"),
    "topright": ("U30", "Y2", "U24", "U25", "J21", "J22"),
    "isolation": ("U40", "U36", "U37", "Q30"),
    "ftdi": ("U32", "U34", "Y3", "U33", "U35", "Y4"),
    "buck-core": ("U53", "L1"),
    "buck-aux": ("U54", "L2"),
    "boost-io": ("U55", "L3"),
    "boost-host": ("U56", "L4"),
    "controls": ("Y1", "J40", "J41", "SW1", "SW2", "SW3", "SW4",
                 "D20", "D21", "D22", "D23"),
    "host": ("U20", "U21", "U22", "U23", "J20"),
    "status": ("D24", "D25", "D26"),
}.items():
    for _ref in _refs:
        ANCHOR_ZONE[_ref] = _zone

SPECIAL_PASSIVES = {
    # Keep the power capacitors in matching input/output rows.
    "C50": ((3.5, 46.2), 90),
    "C53": ((7.1, 46.2), 90),
    "C54": ((10.7, 46.2), 90),
    "C60": ((3.5, 59.5), 90),
    "C63": ((7.1, 59.5), 90),
    "C64": ((10.7, 59.5), 90),
    "C70": ((15.9, 40.25), 90),
    "C71": ((15.9, 44.05), 90),
    "C73": ((18.9, 46.2), 90),
    "C74": ((22.5, 46.2), 90),
    "C75": ((26.1, 46.2), 90),
    "C80": ((15.9, 53.55), 90),
    "C81": ((15.9, 57.35), 90),
    "C83": ((18.9, 59.5), 90),
    "C84": ((22.5, 59.5), 90),
    "C85": ((26.1, 59.5), 90),
    "C202": ((78.94, 61.2), 0),
    "R128": ((31.25, 39.95), 90),
    "R129": ((31.25, 46.25), 90),
    "R130": ((31.25, 52.55), 90),
}

# Matching small-part rows, with the auxiliary rail's ferrite next to its
# output bank.
REGULATOR_SMALL_PARTS = {
    "C51": ((2.7, 37.55), 0),
    "C52": ((6, 37.55), 0),
    "R50": ((9.3, 37.55), 0),
    "R51": ((12.6, 37.55), 0),
    "C61": ((2.7, 50.85), 0),
    "C62": ((6, 50.85), 0),
    "R60": ((9.3, 50.85), 0),
    "R61": ((12.6, 50.85), 0),
    "FB1": ((13.4, 55.9), 90),
    "C72": ((17.45, 37.55), 0),
    "R70": ((20.75, 37.55), 0),
    "R71": ((24.05, 37.55), 0),
    "R72": ((27.35, 37.55), 0),
    "C82": ((17.45, 50.85), 0),
    "R80": ((20.75, 50.85), 0),
    "R81": ((24.05, 50.85), 0),
    "R82": ((27.35, 50.85), 0),
}


def pad_rects_inside_ref(fpdef, ox, oy, angle):
    """True when every copper pad stays >= EDGE_CLEARANCE inside Edge.Cuts."""
    for _num, px, py, pw, ph in fpdef.pads:
        local = (px - pw / 2.0, py - ph / 2.0,
                 px + pw / 2.0, py + ph / 2.0)
        rb = rotate_bbox(local, angle)
        x0, y0, x1, y1 = ox + rb[0], oy + rb[1], ox + rb[2], oy + rb[3]
        if not inside_rounded(x0, y0, x1, y1, BOARD_W, BOARD_H,
                              BOARD_RADIUS, EDGE_CLEARANCE + 0.01):
            return False
    return True


class Placement:
    def __init__(self, comps, nets, node_net):
        self.comps = comps
        self.nets = nets
        self.node_net = node_net
        self.defs = {}
        self.placed = {}   # ref -> (x, y, angle, world_bbox)
        self._check_netlist_pins()

    def fpdef(self, ref):
        if ref not in self.defs:
            _value, fp = self.comps[ref]
            lib, name = fp.split(":", 1)
            self.defs[ref] = footprint_def(lib, name)
        return self.defs[ref]

    def _check_netlist_pins(self):
        # Every netlist node must map to a real pad number (including duplicate
        # pad numbers for thermal/merged lands); unnumbered pads stay netless.
        for ref, (value, fp) in self.comps.items():
            lib, name = fp.split(":", 1)
            fpdef = footprint_def(lib, name)
            pad_numbers = {pad[0] for pad in fpdef.pads if pad[0]}
            for (node_ref, pin) in self.node_net:
                if node_ref == ref and pin not in pad_numbers:
                    raise ValueError(
                        f"{ref} ({fp}): netlist pin {pin!r} has no footprint pad "
                        f"(pad numbers include {sorted(pad_numbers)[:8]})")

    def fits(self, ref, cx, cy, angle, ignore=(), min_gap=None):
        min_gap = PLACE_GAP if min_gap is None else min_gap
        fpdef = self.fpdef(ref)
        box = rotate_bbox(fpdef.bbox, angle)
        bx0, by0, bx1, by1 = box
        centre_x = (bx0 + bx1) / 2.0
        centre_y = (by0 + by1) / 2.0
        ox = cx - centre_x
        oy = cy - centre_y
        world = (ox + bx0, oy + by0, ox + bx1, oy + by1)
        x0, y0, x1, y1 = world
        eps = 1e-6
        if ref in OVERHANG_REFS:
            if not pad_rects_inside_ref(fpdef, ox, oy, angle):
                return None
        elif x0 < BOARD_MARGIN - eps or y0 < BOARD_MARGIN - eps or \
                x1 > BOARD_W - BOARD_MARGIN + eps or \
                y1 > BOARD_H - BOARD_MARGIN + eps:
            return None
        gap = min_gap - eps
        for other, (_px, _py, _pa, obox) in self.placed.items():
            if other in ignore:
                continue
            ox0, oy0, ox1, oy1 = obox
            if not (x1 + gap <= ox0 or x0 - gap >= ox1 or
                    y1 + gap <= oy0 or y0 - gap >= oy1):
                return None
        return (ox, oy, world)

    def place_at_center(self, ref, cx, cy, angle=0, ignore=(), min_gap=None):
        result = self.fits(ref, cx, cy, angle, ignore, min_gap)
        if result is None:
            raise RuntimeError(
                f"cannot place {ref} at courtyard centre ({cx:.2f}, {cy:.2f}) "
                f"angle {angle}")
        ox, oy, world = result
        self.placed[ref] = (ox, oy, angle, world)
        return world

    def place_passive_near(self, ref, anchor_ref, offsets):
        anchor_box = self.placed[anchor_ref][3]
        ax = (anchor_box[0] + anchor_box[2]) / 2.0
        ay = (anchor_box[1] + anchor_box[3]) / 2.0
        for _d2, dx, dy in offsets:
            cx = ax + dx
            cy = ay + dy
            result = self.fits(ref, cx, cy, 0)
            if result is not None:
                ox, oy, world = result
                self.placed[ref] = (ox, oy, 0, world)
                return world
        raise RuntimeError(f"no free space for {ref} near {anchor_ref}")


def bypass_ring_slots(u1_box, cs0603, cs0805):
    """Neat compact ring of FPGA bypass caps around the CABGA381."""
    x0, y0, x1, y1 = u1_box
    g = 0.35
    p = PLACE_GAP
    bbox = footprint_def(*cs0603[0][1].split(":", 1)).bbox
    w06 = bbox[2] - bbox[0]
    h06 = bbox[3] - bbox[1]
    bbox8 = footprint_def(*cs0805[0][1].split(":", 1)).bbox
    w08 = bbox8[2] - bbox8[0]
    h08 = bbox8[3] - bbox8[1]
    cx = (x0 + x1) / 2.0
    cy = (y0 + y1) / 2.0
    chosen = []

    # Top: 3 rows x 7 columns of 0603, horizontal.
    pitch_x = w06 + p
    pitch_y = h06 + p
    row0 = y0 - g - h06 / 2.0
    top_slots = []
    for row in range(3):
        y = row0 - row * pitch_y
        for col in range(7):
            top_slots.append((cx + (col - 3) * pitch_x, y, 0))
    for (ref, _fp), (x, y, a) in zip(cs0603[:21], top_slots):
        chosen.append((ref, x, y, a))

    # Left and right: 2 columns x 5 rows of 0603, vertical.
    col0 = x0 - g - h06 / 2.0
    col_x = [col0 - i * (h06 + p) for i in range(2)]
    col0r = x1 + g + h06 / 2.0
    col_xr = [col0r + i * (h06 + p) for i in range(2)]
    ys = [cy + (i - 2) * (w06 + p) for i in range(5)]
    left_slots = [(x, y, 90) for x in col_x for y in ys]
    right_slots = [(x, y, 90) for x in col_xr for y in ys]
    for (ref, _fp), (x, y, a) in zip(cs0603[21:31], left_slots):
        chosen.append((ref, x, y, a))
    for (ref, _fp), (x, y, a) in zip(cs0603[31:41], right_slots):
        chosen.append((ref, x, y, a))

    # Bottom: 2 rows x 6 columns of 0805 (10 uF bulk), horizontal, with the
    # last 0603 filling the final slot.
    pitch8 = w08 + p
    bot0 = y1 + g + h08 / 2.0
    bottom_slots = []
    for row in range(2):
        y = bot0 + row * (h08 + p)
        for col in range(6):
            bottom_slots.append((cx + (col - 2.5) * pitch8, y, 0))
    for (ref, _fp), (x, y, a) in zip(cs0805[:11], bottom_slots[:11]):
        chosen.append((ref, x, y, a))
    (ref, _fp) = cs0603[41]
    x, y, a = bottom_slots[11]
    chosen.append((ref, x, y, a))
    return chosen


def lattice_points(pitch, base, bounds):
    """Return all lattice points on a base-origin pitch grid inside bounds."""
    px, py = pitch
    x0, y0, x1, y1 = bounds
    pts = []
    i = 0
    while base[0] + i * px <= x1 + 1e-6:
        x = base[0] + i * px
        if x >= x0 - 1e-6:
            j = 0
            while base[1] + j * py <= y1 + 1e-6:
                y = base[1] + j * py
                if y >= y0 - 1e-6:
                    pts.append((x, y))
                j += 1
        i += 1
    return pts


def lattice_candidates(pitch, base, bounds):
    """Union of half-pitch-shifted lattices, letting parts nest into gaps."""
    px, py = pitch
    seen = set()
    pts = []
    for ox in (0.0, px / 2.0):
        for oy in (0.0, py / 2.0):
            shifted = (base[0] + ox, base[1] + oy)
            for x, y in lattice_points(pitch, shifted, bounds):
                key = (round(x, 4), round(y, 4))
                if key in seen:
                    continue
                seen.add(key)
                pts.append((x, y))
    return pts


def layout(comps, nets, node_net, positions):
    placement = Placement(comps, nets, node_net)
    caption_space = RectIndex()
    captions = FRONT_LEGEND | FRAME_CAPTIONS
    for ref in ALIGNED_CAPTIONS:
        caption_space.add(front_caption_box(*captions[ref]), 0.12)
    for start, end in circuit_lines():
        caption_space.add((*start, *end), 0.18)
    regulator_cells = RectIndex()
    for name in ("buck-core", "buck-aux", "boost-io", "boost-host"):
        regulator_cells.add(ZONES[name])
    major_refs = {ref for ref in comps if not is_passive(ref)}
    missing = major_refs - set(ANCHORS)
    extra = set(ANCHORS) - major_refs
    if missing or extra:
        raise SystemExit(f"anchor table mismatch: missing={sorted(missing)} extra={sorted(extra)}")

    # 1. The FPGA goes down first, then its bypass ring claims the space
    #    around it, and every other anchor is placed around that.
    (cx, cy), angle = ANCHORS["U1"]
    placement.place_at_center("U1", cx, cy, angle)
    sheet_of = {}
    for ref, entries in positions.items():
        sheets = {entry[0] for entry in entries}
        sheet_of[ref] = next(iter(sheets)) if len(sheets) == 1 else None
    bypass_refs = sorted(
        (ref for ref in comps if sheet_of.get(ref) == "fpga_bypass.kicad_sch"),
        key=natural_key)
    if len(bypass_refs) != 53:
        raise SystemExit(f"expected 53 FPGA bypass caps, got {len(bypass_refs)}")
    cs0603 = []
    cs0805 = []
    for ref in bypass_refs:
        fp = comps[ref][1]
        bbox = footprint_def(*fp.split(":", 1)).bbox
        (cs0805 if (bbox[2] - bbox[0]) > 3.2 else cs0603).append((ref, fp))
    if len(cs0603) != 42 or len(cs0805) != 11:
        raise SystemExit(f"unexpected bypass mix: 0603={len(cs0603)} 0805={len(cs0805)}")
    u1_box = placement.placed["U1"][3]
    for ref, cx, cy, angle in bypass_ring_slots(u1_box, cs0603, cs0805):
        placement.place_at_center(ref, cx, cy, angle)

    # 2. Every other anchor (ICs, connectors, crystals, switches, LEDs,
    #    inductors, test points) goes to its floorplan location.
    for ref in sorted(set(ANCHORS) - {"U1"}, key=natural_key):
        (cx, cy), angle = ANCHORS[ref]
        placement.place_at_center(ref, cx, cy, angle)

    # A few deliberately placed larger passives (the radial bulk capacitor).
    for ref, ((cx, cy), angle) in SPECIAL_PASSIVES.items():
        placement.place_at_center(ref, cx, cy, angle)
    for ref, ((cx, cy), angle) in REGULATOR_SMALL_PARTS.items():
        placement.place_at_center(ref, cx, cy, angle, min_gap=0.20)

    # 3. Remaining passives: assign each to the nearest non-TP major on its
    #    schematic sheet, keeping the existing schematic-driven grouping.
    by_sheet = defaultdict(list)
    for ref, entries in positions.items():
        by_sheet[entries[0][0]].append(ref)

    assignments = {}
    for ref in comps:
        if ref in placement.placed:
            continue
        if sheet_of.get(ref) == "fpga.kicad_sch":
            assignments[ref] = "U11"
            continue
        if sheet_of.get(ref) == "power_regulators.kicad_sch":
            # Each regulator occupies one quadrant of the schematic sheet.
            _, x, y = positions[ref][0]
            if y < 180:
                assignments[ref] = "U53" if x < 300 else "U54"
            else:
                assignments[ref] = "U55" if x < 300 else "U56"
            continue
        sheets = {entry[0] for entry in positions.get(ref, [])}
        if not sheets:
            raise SystemExit(f"no schematic position for {ref}")
        sheet = next(iter(sheets))
        ref_entries = positions[ref]
        x, y = ref_entries[0][1], ref_entries[0][2]
        candidates = [m for m in by_sheet[sheet]
                      if m in ANCHORS and not m.startswith("TP") and m != ref]
        if not candidates:
            raise SystemExit(f"no schematic anchor for {ref} on {sheet}")
        best = None
        for m in candidates:
            for _fn, mx, my in positions[m]:
                if _fn != sheet:
                    continue
                d2 = (mx - x) ** 2 + (my - y) ** 2
                if best is None or d2 < best[0]:
                    best = (d2, m)
        assignments[ref] = best[1]

    groups = defaultdict(list)
    for ref, anchor in assignments.items():
        if anchor not in ANCHOR_ZONE:
            raise SystemExit(f"no zone for anchor {anchor} ({ref})")
        groups[anchor].append(ref)

    def anchor_center(anchor):
        box = placement.placed[anchor][3]
        return ((box[0] + box[2]) / 2.0, (box[1] + box[3]) / 2.0)

    def passive_space(ref, result):
        if result is None or caption_space.hits(result[2]):
            return False
        return (sheet_of.get(ref) == "power_regulators.kicad_sch"
                or not regulator_cells.hits(result[2]))

    def place_on_lattice(ref, zone, slots):
        fpdef = placement.fpdef(ref)
        b = fpdef.bbox
        hw = (b[2] - b[0]) / 2.0
        hh = (b[3] - b[1]) / 2.0
        for cx, cy in slots:
            if cx - hw < zone[0] - 1e-6 or cy - hh < zone[1] - 1e-6 or \
                    cx + hw > zone[2] + 1e-6 or cy + hh > zone[3] + 1e-6:
                continue
            result = placement.fits(ref, cx, cy, 0, min_gap=PLACE_GAP)
            if not passive_space(ref, result):
                continue
            ox, oy, world = result
            placement.placed[ref] = (ox, oy, 0, world)
            return True
        return False

    # Dense fallback offsets for when the coarse lattice has no free slot.
    dense_offsets = []
    _n = int(22.0 / PASSIVE_GRID)
    for _i in range(-_n, _n + 1):
        for _j in range(-_n, _n + 1):
            _dx, _dy = _i * PASSIVE_GRID, _j * PASSIVE_GRID
            _d2 = _dx * _dx + _dy * _dy
            if _d2 <= 22.0 * 22.0:
                dense_offsets.append((_d2, _dx, _dy))
    dense_offsets.sort()

    def place_dense(ref, zone, near, min_gap=PLACE_GAP):
        """Fine-grid fallback: spiral out from the anchor, either orientation."""
        nx, ny = (round(coord / PASSIVE_GRID) * PASSIVE_GRID for coord in near)
        for angle in (0, 90):
            fpdef = placement.fpdef(ref)
            box = rotate_bbox(fpdef.bbox, angle)
            hw = (box[2] - box[0]) / 2.0
            hh = (box[3] - box[1]) / 2.0
            for _d2, dx, dy in dense_offsets:
                cx, cy = nx + dx, ny + dy
                if cx - hw < zone[0] - 1e-6 or cy - hh < zone[1] - 1e-6 or \
                        cx + hw > zone[2] + 1e-6 or cy + hh > zone[3] + 1e-6:
                    continue
                result = placement.fits(ref, cx, cy, angle, min_gap=min_gap)
                if not passive_space(ref, result):
                    continue
                ox, oy, world = result
                placement.placed[ref] = (ox, oy, angle, world)
                return True
        return False

    # 4a. Bucket passives by courtyard size onto separate dense grids:
    #     small 0603, medium 0805 and large 1210/bulk parts.
    size_buckets = {"large": [], "medium": [], "small": []}
    for anchor, refs in groups.items():
        for ref in refs:
            fp = comps[ref][1]
            b = footprint_def(*fp.split(":", 1)).bbox
            w = b[2] - b[0]
            h = b[3] - b[1]
            if w > 4.0 or h > 2.6:
                size_buckets["large"].append((anchor, ref))
            elif w > 3.2 or h > 1.8:
                size_buckets["medium"].append((anchor, ref))
            else:
                size_buckets["small"].append((anchor, ref))

    grids = {
        "large": LARGE_PITCH,
        "medium": MEDIUM_PITCH,
        "small": SMALL_PITCH,
    }
    for bucket in ("large", "medium", "small"):
        by_anchor = defaultdict(list)
        for anchor, ref in size_buckets[bucket]:
            by_anchor[anchor].append(ref)
        pitch = grids[bucket]
        for anchor in sorted(by_anchor,
                             key=lambda a: (-len(by_anchor[a]), natural_key(a))):
            zone_name = ANCHOR_ZONE[anchor]
            zone = ZONES[zone_name]
            ax, ay = anchor_center(anchor)
            if bucket == "small" and zone_name == "leftpower":
                # Common rows above, between and below the two IC rows.
                pts = [(2.5 + pitch[0] * column, y) for column in range(11)
                       for y in (20.25, 25.75, 27.5, 32.75)]
            else:
                pts = lattice_candidates(pitch, PASSIVE_ORIGIN, zone)
            regular = set(lattice_points(pitch, PASSIVE_ORIGIN, zone))
            # Favor the full-pitch rows over staggered half-pitch slots,
            # without sending a component to a distant area just to align it.
            pts.sort(key=lambda p: ((p[0] - ax) ** 2 + (p[1] - ay) ** 2
                                    + (0 if p in regular else 5), p[1], p[0]))
            refs = sorted(
                by_anchor[anchor],
                key=lambda r: (
                    -((footprint_def(*comps[r][1].split(":", 1)).bbox[2] -
                       footprint_def(*comps[r][1].split(":", 1)).bbox[0]) *
                      (footprint_def(*comps[r][1].split(":", 1)).bbox[3] -
                       footprint_def(*comps[r][1].split(":", 1)).bbox[1])),
                    natural_key(r)))
            for ref in refs:
                if place_on_lattice(ref, zone, pts) or \
                        place_dense(ref, zone, (ax, ay)) or \
                        place_dense(ref, zone, (ax, ay), min_gap=0.20):
                    continue
                if sheet_of.get(ref) != "power_regulators.kicad_sch" and \
                        place_dense(ref, (BOARD_MARGIN, BOARD_MARGIN,
                                          BOARD_W - BOARD_MARGIN,
                                          BOARD_H - BOARD_MARGIN),
                                    (ax, ay), min_gap=0.20):
                    continue
                raise SystemExit(f"no {bucket}-passive slot for {ref} near {anchor} in {zone}")

    if len(placement.placed) != len(comps):
        missing_refs = sorted(set(comps) - set(placement.placed), key=natural_key)
        raise SystemExit(f"unplaced components: {missing_refs}")

    # Sanity: no courtyard overlap and all footprints on the board.
    boxes = []
    for ref, (x, y, angle, box) in placement.placed.items():
        x0, y0, x1, y1 = box
        if ref in OVERHANG_REFS:
            if not pad_rects_inside_ref(placement.fpdef(ref), x, y, angle):
                raise SystemExit(f"{ref} pads outside board edge clearance")
        elif x0 < BOARD_MARGIN - 1e-6 or y0 < BOARD_MARGIN - 1e-6 or \
                x1 > BOARD_W - BOARD_MARGIN + 1e-6 or \
                y1 > BOARD_H - BOARD_MARGIN + 1e-6:
            raise SystemExit(f"{ref} bbox outside board: {box}")
        boxes.append((ref, box))
    for i in range(len(boxes)):
        r1, (a0, b0, a1, b1) = boxes[i]
        for j in range(i + 1, len(boxes)):
            r2, (c0, d0, c1, d1) = boxes[j]
            if not (a1 <= c0 or a0 >= c1 or b1 <= d0 or b0 >= d1):
                raise SystemExit(f"courtyard overlap: {r1} {r2}")
    return placement


# ---------------------------------------------------------------------------
# Board file output
# ---------------------------------------------------------------------------


def board_header():
    layers = [
        (0, "F.Cu", "signal"),
        (4, "In1.Cu", "power"),
        (6, "In2.Cu", "signal"),
        (8, "In3.Cu", "power"),
        (10, "In4.Cu", "power"),
        (2, "B.Cu", "signal"),
        (9, "F.Adhes", "user", "F.Adhesive"),
        (11, "B.Adhes", "user", "B.Adhesive"),
        (13, "F.Paste", "user"),
        (15, "B.Paste", "user"),
        (5, "F.SilkS", "user", "F.Silkscreen"),
        (7, "B.SilkS", "user", "B.Silkscreen"),
        (1, "F.Mask", "user"),
        (3, "B.Mask", "user"),
        (17, "Dwgs.User", "user", "User.Drawings"),
        (19, "Cmts.User", "user", "User.Comments"),
        (21, "Eco1.User", "user", "User.Eco1"),
        (23, "Eco2.User", "user", "User.Eco2"),
        (25, "Edge.Cuts", "user"),
        (27, "Margin", "user"),
        (31, "F.CrtYd", "user", "F.Courtyard"),
        (29, "B.CrtYd", "user", "B.Courtyard"),
        (35, "F.Fab", "user"),
        (33, "B.Fab", "user"),
    ]
    lines = [
        "(kicad_pcb",
        "  (version 20260206)",
        '  (generator "pcbnew")',
        '  (generator_version "10.0")',
        "  (general",
        "    (thickness 1.6)",
        "    (legacy_teardrops no)",
        "  )",
        '  (paper "A4")',
        "  (layers",
    ]
    for item in layers:
        extra = " ".join(json.dumps(x) for x in item[3:])
        lines.append(f"    ({item[0]} {json.dumps(item[1])} {item[2]}"
                     + (f" {extra}" if extra else "") + ")")
    lines += [
        "  )",
        "  (setup",
        "    (stackup",
        '      (layer "F.SilkS" (type "Top Silk Screen"))',
        '      (layer "F.Paste" (type "Top Solder Paste"))',
        '      (layer "F.Mask" (type "Top Solder Mask") (thickness 0.01))',
        '      (layer "F.Cu" (type "copper") (thickness 0.035))',
        '      (layer "dielectric 1" (type "prepreg") (thickness 0.1) (material "FR4") (epsilon_r 4.2) (loss_tangent 0.02))',
        '      (layer "In1.Cu" (type "copper") (thickness 0.035))',
        '      (layer "dielectric 2" (type "core") (thickness 0.5) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))',
        '      (layer "In2.Cu" (type "copper") (thickness 0.035))',
        '      (layer "dielectric 3" (type "prepreg") (thickness 0.17) (material "FR4") (epsilon_r 4.2) (loss_tangent 0.02))',
        '      (layer "In3.Cu" (type "copper") (thickness 0.035))',
        '      (layer "dielectric 4" (type "core") (thickness 0.5) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))',
        '      (layer "In4.Cu" (type "copper") (thickness 0.035))',
        '      (layer "dielectric 5" (type "prepreg") (thickness 0.1) (material "FR4") (epsilon_r 4.2) (loss_tangent 0.02))',
        '      (layer "B.Cu" (type "copper") (thickness 0.035))',
        '      (layer "B.Mask" (type "Bottom Solder Mask") (thickness 0.01))',
        '      (layer "B.Paste" (type "Bottom Solder Paste"))',
        '      (layer "B.SilkS" (type "Bottom Silk Screen"))',
        '      (copper_finish "None")',
        "      (dielectric_constraints no)",
        "    )",
        "    (pad_to_mask_clearance 0)",
        "    (allow_soldermask_bridges_in_footprints no)",
        "  )",
    ]
    return "\n".join(lines)


def rotate_xy(x, y, angle):
    angle = int(angle) % 360
    if angle == 0:
        return (x, y)
    if angle == 90:
        return (y, -x)
    if angle == 180:
        return (-x, -y)
    if angle == 270:
        return (-y, x)
    raise ValueError(f"unsupported rotation {angle}")


def text_extent(text, size, thickness):
    """Conservative KiCad stroke-text bounding box width/height."""
    width = len(text) * size * 1.02 + thickness
    height = size * 1.55 + thickness * 0.95
    return (width, height)


def inside_rounded(x0, y0, x1, y1, width, height, radius, margin):
    """True when an axis-aligned box lies inside the inset rounded outline."""
    if x0 < margin or y0 < margin or x1 > width - margin or \
            y1 > height - margin:
        return False
    r = radius - margin
    if r <= 0:
        return True
    for x, y in ((x0, y0), (x1, y0), (x0, y1), (x1, y1)):
        if x < radius and y < radius:
            if (x - radius) ** 2 + (y - radius) ** 2 > r * r:
                return False
        elif x > width - radius and y < radius:
            if (x - (width - radius)) ** 2 + (y - radius) ** 2 > r * r:
                return False
        elif x < radius and y > height - radius:
            if (x - radius) ** 2 + (y - (height - radius)) ** 2 > r * r:
                return False
        elif x > width - radius and y > height - radius:
            if (x - (width - radius)) ** 2 + \
                    (y - (height - radius)) ** 2 > r * r:
                return False
    return True


def clip_silk_line(raw, child, ox, oy, angle, margin=0.12):
    """Trim a footprint silk line to the board outline (local coords in/out)."""
    if not (child.all("start") and child.all("end")):
        return raw
    start = child.one("start").args[1:3]
    end = child.one("end").args[1:3]
    p0 = rotate_xy(float(start[0]), float(start[1]), angle)
    p1 = rotate_xy(float(end[0]), float(end[1]), angle)
    p0 = (ox + p0[0], oy + p0[1])
    p1 = (ox + p1[0], oy + p1[1])

    def inside(point):
        return inside_rounded(point[0], point[1], point[0], point[1],
                              BOARD_W, BOARD_H, BOARD_RADIUS, margin)

    if inside(p0) and inside(p1):
        return raw
    for a, b in ((p0, p1), (p1, p0)):
        if not inside(a):
            continue
        lo, hi = 0.0, 1.0
        for _ in range(30):
            mid = (lo + hi) / 2.0
            q = (a[0] + (b[0] - a[0]) * mid, a[1] + (b[1] - a[1]) * mid)
            if inside(q):
                lo = mid
            else:
                hi = mid
        cut = (a[0] + (b[0] - a[0]) * lo, a[1] + (b[1] - a[1]) * lo)
        if a == p0:
            p1 = cut
        else:
            p0 = cut
    if not inside(p0) and not inside(p1):
        return None
    l0 = rotate_xy(p0[0] - ox, p0[1] - oy, -angle)
    l1 = rotate_xy(p1[0] - ox, p1[1] - oy, -angle)
    raw = re.sub(r"\(start\s+[^)]*\)",
                 f"(start {fmt(l0[0])} {fmt(l0[1])})", raw, count=1)
    raw = re.sub(r"\(end\s+[^)]*\)",
                 f"(end {fmt(l1[0])} {fmt(l1[1])})", raw, count=1)
    return raw


class RectIndex:
    def __init__(self, cell=6.0):
        self.cell = cell
        self.buckets = defaultdict(list)
        self.items = []

    def add(self, rect, clearance=0.0):
        idx = len(self.items)
        self.items.append((rect, clearance))
        x0, y0, x1, y1 = rect
        pad = clearance + 0.2
        i0 = int((x0 - pad) // self.cell)
        i1 = int((x1 + pad) // self.cell)
        j0 = int((y0 - pad) // self.cell)
        j1 = int((y1 + pad) // self.cell)
        for i in range(i0, i1 + 1):
            for j in range(j0, j1 + 1):
                self.buckets[(i, j)].append(idx)

    def hits(self, rect):
        x0, y0, x1, y1 = rect
        pad = 0.2
        i0 = int((x0 - pad) // self.cell)
        i1 = int((x1 + pad) // self.cell)
        j0 = int((y0 - pad) // self.cell)
        j1 = int((y1 + pad) // self.cell)
        seen = set()
        for i in range(i0, i1 + 1):
            for j in range(j0, j1 + 1):
                for idx in self.buckets.get((i, j), ()):
                    if idx in seen:
                        continue
                    seen.add(idx)
                    (ox0, oy0, ox1, oy1), clear = self.items[idx]
                    if not (x1 + clear <= ox0 or x0 - clear >= ox1 or
                            y1 + clear <= oy0 or y0 - clear >= oy1):
                        return True
        return False


FRONT_LEGEND = {
    # Captions replace the silkscreen references; the refs remain in CAD.
    # Coordinates are the preferred text centres in board space.
    "J1": ("USB-C", 8.2, 8.15, 0),
    "J2": ("EXT 5V", 24.1, 5.8, 90),
    "J20": ("USB HOST", 100.25, 58.5, 90),
    "J21": ("PMOD", 94.45, 8.81, 90),
    "J22": ("GPIO", 94.45, 24.15, 90),
    "J40": ("JTAG", 45.81, 58.15, 0),
    "J41": ("UART", 60, 60.25, 0),
    "SW1": ("PROG", 49.7, 48.9, 0),
    "SW2": ("RESET", 54.9, 48.9, 0),
    "SW3": ("BTN0", 60.1, 48.9, 0),
    "SW4": ("BTN1", 65.3, 48.9, 0),
    "D20": ("L0", 49.7, 56.65, 0),
    "D21": ("L1", 54.9, 56.65, 0),
    "D22": ("L2", 60.1, 56.65, 0),
    "D23": ("L3", 65.3, 56.65, 0),
    "D24": ("3V3", 34.4, 41.65, 0),
    "D25": ("SYS", 34.4, 47.95, 0),
    "D26": ("DONE", 34.4, 54.25, 0),
    "TP1": ("SYS5V", 34.4, 35.85, 0),
    "TP2": ("1V1", 3.65, 65.08, 0),
    "TP3": ("2V5", 8.18, 65.08, 0),
    "TP4": ("3V3", 12.71, 65.08, 0),
    "TP5": ("5V", 17.24, 65.08, 0),
    "TP6": ("GND", 21.77, 65.08, 0),
    "U53": ("1V1 BUCK", 7.68, 36.2, 0),
    "U55": ("3V3 BUCK-BOOST", 21.78, 36.2, 0),
    "U54": ("2V5 BUCK", 7.68, 49.5, 0),
    "U56": ("5V BUCK-BOOST", 21.78, 49.5, 0),
    "U11": ("BOOT FLASH", 32.03, 17.55, 0),
    "U10": ("SDRAM", 51, 15.3, 0),
    "U1": ("ECP5 FPGA", 50.95, 22.95, 0),
    "U30": ("USB HUB", 76.7, 1.8, 0),
    "U24": ("EXP PWR", 83, 7.55, 0),
    "U40": ("JTAG BUF", 63.6, 14.3, 90),
    "U36": ("FIFO BUS", 69.02, 23.9, 0),
    "U32": ("JTAG / UART", 81.25, 32.9, 0),
    "U33": ("USB FIFO", 81.25, 45.5, 0),
    "Y1": ("24M", 44.5, 56.65, 0),
}
FRAME_CAPTIONS = {
    "input-frame": ("POWER INPUT", 16.5, 18.15, 0),
    "power-path-frame": ("POWER PATH", 15, 19.75, 0),
    "status-frame": ("STATUS", 33.4, 56.2, 0),
    "test-frame": ("RAIL TEST", 26.3, 63.4, 0),
}
ALIGNED_CAPTIONS = (
    "J1", "J21", "J22", "J40", "J41",
    "SW1", "SW2", "SW3", "SW4", "D20", "D21", "D22", "D23",
    "D24", "D25", "D26", "TP2", "TP3", "TP4", "TP5", "TP6",
    "U53", "U54", "U55", "U56", "U10", "U11", "U32", "U33",
    "input-frame", "power-path-frame",
)
CAPTION_SIZE = 0.8
CAPTION_STROKE = 0.12
FRAME_STROKE = 0.15

# Draw shared walls once. Dimensions are board-space mm; regulators, buttons,
# user LEDs, and status indicators have separate cells.
CIRCUIT_GRIDS = (
    ((1.05, 14.3, 29.25), (35.35, 48.8, 61.96)),
    ((47.13, 67.95), (48.05, 53.45, 57.4)),
    ((29.9, 36.85), (34.8, 55.35)),
    ((26.15, 38), (0.7, 18.4)),
    ((38.85, 62.7), (0.45, 14.5)),
    ((0.8, 37.45), (18.9, 34.3)),
)

# These outlines follow the usable space around the dense groups. Clip
# their strokes after placing parts and captions rather than moving parts
# just to make a continuous outline.
CLIPPED_FRAMES = {
    "input": ((0.65, 0.65), (25.65, 0.65), (25.65, 18.4), (0.65, 18.4)),
    "fpga": ((37.85, 16.2), (63.65, 16.2), (63.65, 24.4), (65.65, 24.4),
             (65.65, 45.05), (63.65, 45.05), (63.65, 48.0), (37.85, 48.0)),
    "hub": ((63.9, 0.7), (86.35, 0.7), (86.35, 7.7), (74.1, 7.7),
            (74.1, 9.65), (63.9, 9.65)),
    "exp-power": ((74.4, 8.1), (93.55, 8.1), (93.55, 12.65), (74.4, 12.65)),
    "jtag-buffer": ((63.3, 10.7), (74.05, 10.7), (74.05, 22.65), (65.55, 22.65),
                    (65.55, 17.45), (63.3, 17.45)),
    "fifo-bus": ((65.95, 23.1), (74.35, 23.1), (74.35, 45.7), (65.95, 45.7)),
    "usb-jtag": ((74.7, 13.1), (94.0, 13.1), (94.0, 30.85), (96.25, 30.85),
                 (96.25, 35.9), (88.9, 35.9), (88.9, 33.25), (74.7, 33.25)),
    "usb-fifo": ((74.7, 33.75), (88.5, 33.75), (88.5, 36.25), (101.35, 36.25),
                 (101.35, 46.05), (74.7, 46.05)),
    "pmod": ((93.65, 0.75), (101.45, 0.75), (101.45, 16.92), (93.65, 16.92)),
    "gpio": ((93.65, 17.28), (101.45, 17.28), (101.45, 31.2), (93.65, 31.2)),
    "usb-host": ((68.35, 46.55), (101.45, 46.55), (101.45, 65.35), (68.35, 65.35)),
    "clock": ((37.65, 48.35), (46.85, 48.35), (46.85, 57.2), (37.65, 57.2)),
    "jtag": ((37.0, 57.65), (54.1, 57.65), (54.1, 65.35), (37.0, 65.35)),
    "uart": ((54.45, 59.5), (66.4, 59.5), (66.4, 65.35), (54.45, 65.35)),
    "test": ((1.0, 62.28), (29.25, 62.28), (29.25, 65.55), (1.0, 65.55)),
}


def circuit_lines():
    for xs, ys in CIRCUIT_GRIDS:
        for x in xs:
            yield (x, ys[0]), (x, ys[-1])
        for y in ys:
            yield (xs[0], y), (xs[-1], y)


def frame_stroke(key, start, end):
    ident = uuid.uuid5(uuid.NAMESPACE_URL, f"roco-pcb:silk:circuit-frame:{key}")
    return (f'  (gr_line (start {fmt(start[0])} {fmt(start[1])}) '
            f'(end {fmt(end[0])} {fmt(end[1])}) (stroke (width {FRAME_STROKE}) '
            f'(type default)) (layer "F.SilkS") (uuid "{ident}"))')


def visible_strokes(start, end, obstacles):
    """Keep axis-aligned frame segments clear of pads, bodies, and text."""
    axis = 0 if start[1] == end[1] else 1
    cross = 1 - axis
    lo, hi = sorted((start[axis], end[axis]))
    fixed = start[cross]
    margin = FRAME_STROKE / 2 + 0.14

    def point(offset):
        return (offset, fixed) if axis == 0 else (fixed, offset)

    blocked = []
    for rect, clearance in obstacles.items:
        gap = clearance + margin
        if rect[cross] - gap <= fixed <= rect[cross + 2] + gap:
            blocked.append((rect[axis] - gap, rect[axis + 2] + gap))
    def inside(offset):
        x, y = point(offset)
        return inside_rounded(x, y, x, y, BOARD_W, BOARD_H, BOARD_RADIUS, 0.35)

    # Sample the rounded edge only; keep interior distances exact.
    while lo < hi and not inside(lo):
        lo += 0.05
    while hi > lo and not inside(hi):
        hi -= 0.05
    blocked.append((hi, hi))
    for first, last in sorted(blocked):
        if first > hi:
            break
        if first - lo >= 0.8:
            yield point(lo), point(first)
        lo = max(lo, last)


def front_caption_box(text, x, y, angle):
    w = len(text) * CAPTION_SIZE * 0.9 + CAPTION_STROKE
    h = 0.9
    if angle == 90:
        w, h = h, w
    return (x - w / 2, y - h / 2, x + w / 2, y + h / 2)


def plan_silkscreen(placement, comps):
    """Place operator captions and major references clear of assembly geometry."""
    obstacles = RectIndex()
    for ref in comps:
        ox, oy, angle, box = placement.placed[ref]
        fpdef = placement.fpdef(ref)
        for _num, px, py, pw, ph in fpdef.pads:
            local = (px - pw / 2.0, py - ph / 2.0,
                     px + pw / 2.0, py + ph / 2.0)
            rb = rotate_bbox(local, angle)
            rect = (ox + rb[0], oy + rb[1], ox + rb[2], oy + rb[3])
            obstacles.add(rect, 0.07)
        for child in fpdef.root.children:
            if not child.args or not child.args[0].startswith("fp_"):
                continue
            if child.args[0] == "fp_text":
                continue
            layer = shape_layer(child)
            if layer not in ("F.SilkS", "F.Fab"):
                continue
            pts = shape_points(child)
            if not pts:
                continue
            half = shape_half_stroke(child)
            xs = []
            ys = []
            for lx, ly in pts:
                rx, ry = rotate_xy(lx, ly, angle)
                xs.append(ox + rx)
                ys.append(oy + ry)
            pad = half + (0.08 if layer == "F.SilkS" else 0.02)
            if child.args[0] == "fp_arc":
                pad += 0.15
            rect = (min(xs) - pad, min(ys) - pad,
                    max(xs) + pad, max(ys) + pad)
            obstacles.add(rect, 0.06 if layer == "F.SilkS" else 0.0)

    placed_text = RectIndex()
    layout = {}
    ref_size = 0.8
    ref_thick = 0.10
    text_clear = 0.10
    legend = []
    for index, (start, end) in enumerate(circuit_lines()):
        obstacles.add((*start, *end), FRAME_STROKE / 2 + 0.10)
        legend.append(frame_stroke(index, start, end))

    # Give the operator-facing captions first choice of space.
    nearby = sorted((dx * dx + dy * dy, dx / 4, dy / 4)
                    for dx in range(-16, 17) for dy in range(-16, 17))
    captions = FRONT_LEGEND | FRAME_CAPTIONS
    for ref in sorted(captions, key=lambda ref: ref not in ALIGNED_CAPTIONS):
        text, x, y, angle = captions[ref]
        offsets = [(0, 0, angle)] if ref in ALIGNED_CAPTIONS else [
            (dx, dy, direction)
            for _, dx, dy in nearby for direction in (angle, 90 - angle)
        ]
        for dx, dy, direction in offsets:
            tx, ty = x + dx, y + dy
            rect = front_caption_box(text, tx, ty, direction)
            if not inside_rounded(*rect, BOARD_W, BOARD_H, BOARD_RADIUS, 0.30):
                continue
            if obstacles.hits(rect) or placed_text.hits(rect):
                continue
            placed_text.add(rect, text_clear)
            legend.append(silk_text(ref, text, tx, ty, CAPTION_SIZE, CAPTION_STROKE, direction))
            break
        else:
            raise ValueError(f"no silkscreen space for {ref} {text!r}")

    for rect, clearance in placed_text.items:
        obstacles.add(rect, clearance)
    for name, corners in CLIPPED_FRAMES.items():
        strokes = []
        for start, end in zip(corners, (*corners[1:], corners[0])):
            strokes.extend(visible_strokes(start, end, obstacles))
        for index, (start, end) in enumerate(strokes):
            legend.append(frame_stroke(f"{name}:{index}", start, end))
            obstacles.add((min(start[0], end[0]), min(start[1], end[1]),
                           max(start[0], end[0]), max(start[1], end[1])),
                          FRAME_STROKE / 2 + 0.10)

    def hidden_reference(ref):
        if ref in FRONT_LEGEND:
            return True
        if is_passive(ref):
            return True
        if ref.startswith("TP"):
            return True
        if ref in ("D1", "D3", "D4"):
            return True
        return False

    def order_key(ref):
        _ox, _oy, angle, _box = placement.placed[ref]
        vertical = int(angle) % 180 == 90
        if is_passive(ref) and vertical:
            return (0, natural_key(ref))
        if is_passive(ref):
            return (1, natural_key(ref))
        return (2, natural_key(ref))

    def place_reference(ref):
        ox, oy, angle, box = placement.placed[ref]
        cx = (box[0] + box[2]) / 2.0
        cy = (box[1] + box[3]) / 2.0
        w, h = text_extent(ref, ref_size, ref_thick)
        pref = 90 if (is_passive(ref) and int(angle) % 180 == 90) else 0
        for radius in (2.5, 4.0, 6.0, 9.0, 13.0):
            candidates = []
            n = int(round(radius / 0.25))
            for text_angle in (pref, 0 if pref == 90 else 90):
                hw, hh = (h / 2.0, w / 2.0) if text_angle == 90 \
                    else (w / 2.0, h / 2.0)
                for i in range(-n, n + 1):
                    dx = i * 0.25
                    for j in range(-n, n + 1):
                        dy = j * 0.25
                        if dx * dx + dy * dy > radius * radius + 1e-6:
                            continue
                        score = dx * dx * 1.3 + dy * dy + \
                            1e-4 * (abs(dx) + abs(dy))
                        if text_angle == 0:
                            if dy > 0:
                                score += 0.35 * dy
                        else:
                            score += 0.18 * abs(dy)
                            if dx > 0:
                                score += 0.05 * dx
                        if text_angle != pref:
                            score += 0.5
                        candidates.append((score, dx, dy, text_angle, hw, hh))
            candidates.sort(key=lambda c: (c[0], c[4], c[1], c[2]))
            for _score, dx, dy, ta, hw, hh in candidates:
                tx = cx + dx
                ty = cy + dy
                rect = (tx - hw, ty - hh, tx + hw, ty + hh)
                if not inside_rounded(rect[0], rect[1], rect[2], rect[3],
                                      BOARD_W, BOARD_H, BOARD_RADIUS, 0.45):
                    continue
                if obstacles.hits(rect):
                    continue
                if placed_text.items:
                    x0, y0, x1, y1 = rect
                    hit = False
                    for (p0, q0, p1, q1), _c in placed_text.items:
                        if not (x1 + text_clear <= p0 or
                                x0 - text_clear >= p1 or
                                y1 + text_clear <= q0 or
                                y0 - text_clear >= q1):
                            hit = True
                            break
                    if hit:
                        continue
                lx, ly = rotate_xy(tx - ox, ty - oy, -angle)
                ov = layout.setdefault(ref, {})
                ov["Reference"] = {"at": (lx, ly), "angle": ta,
                                   "size": ref_size, "thickness": ref_thick}
                placed_text.add(rect, text_clear)
                return True
        return False

    hidden_reference_set = set()
    for ref in sorted(comps, key=order_key):
        if hidden_reference(ref):
            continue
        if not place_reference(ref):
            # Major refs stay on F.Fab only if the dense top side has no
            # clear silkscreen slot.
            ov = layout.setdefault(ref, {})
            ov["Reference"] = {"at": (0, 0), "angle": 0, "size": 0.8,
                               "thickness": 0.1, "layer": "F.Fab",
                               "hide": True}
            # Mark hidden so the final pass does not overwrite it.
            hidden_reference_set.add(ref)

    # Hidden references (passives, TPs, small discretes) live on F.Fab only.
    for ref in sorted(comps, key=natural_key):
        if not hidden_reference(ref) or ref in hidden_reference_set:
            continue
        ov = layout.setdefault(ref, {})
        ov["Reference"] = {"at": (0, 0), "angle": 0, "size": 0.8,
                           "thickness": 0.1, "layer": "F.Fab", "hide": True}

    # Value labels stay on F.Fab, centred on each footprint and fitted inside
    # both the footprint courtyard and the rounded board outline.
    for ref in sorted(comps, key=natural_key):
        ox, oy, angle, box = placement.placed[ref]
        cx = (box[0] + box[2]) / 2.0
        cy = (box[1] + box[3]) / 2.0
        value = comps[ref][0]
        size = 0.5
        thick = min(0.08, max(0.03, size * 0.14))
        while size > 0.18:
            vw, vh = text_extent(value, size, thick)
            rect = (cx - vw / 2.0, cy - vh / 2.0,
                    cx + vw / 2.0, cy + vh / 2.0)
            if inside_rounded(rect[0], rect[1], rect[2], rect[3],
                              BOARD_W, BOARD_H, BOARD_RADIUS, 0.35):
                break
            size *= 0.9
            thick = min(0.08, max(0.03, size * 0.14))
        lx, ly = rotate_xy(cx - ox, cy - oy, -angle)
        ov = layout.setdefault(ref, {})
        ov["Value"] = {"at": (lx, ly), "angle": 0,
                       "size": max(size, 0.10), "thickness": thick}
    return layout, legend


def silk_text(key, text, x, y, size, thickness, angle=0, back=False):
    layer = "B.SilkS" if back else "F.SilkS"
    mirror = " (justify mirror)" if back else ""
    ident = uuid.uuid5(uuid.NAMESPACE_URL, "roco-pcb:silk:" + key)
    return (f'  (gr_text {json.dumps(text, ensure_ascii=False)} '
            f'(at {fmt(x)} {fmt(y)} {angle}) (layer "{layer}") (uuid "{ident}") '
            f'(effects (font (size {size} {size}) (thickness {thickness})){mirror}))')


def back_silkscreen():
    for key, text, x, y, size, thickness in (
        ("wordmark", "roco", 51, 16.5, 7, 0.85),
        ("subtitle", "DUAL-HART RISC-V  /  LATTICE ECP5", 51, 23.5, 1.2, 0.19),
        ("jtag-title", "J40  /  JTAG", 29, 34, 1.5, 0.22),
        ("jtag-clock-data", "1 TCK  /  3 TMS  /  5 TDI  /  7 TDO", 29, 37.5, 0.95, 0.15),
        ("jtag-config", "9 PROGRAM  /  10 INIT  /  12 3V3", 29, 40, 0.95, 0.15),
        ("jtag-ground", "GND: 2, 4, 6, 8", 29, 42.5, 0.95, 0.15),
        ("jtag-disable", "SHORT 11-12 FOR EXTERNAL PROBE", 29, 45, 0.95, 0.15),
        ("uart-title", "J41  /  UART", 73, 34, 1.5, 0.22),
        ("uart-pins", "1 GND  /  2 TX  /  3 RX  /  4 FTDI TX", 73, 37.5, 0.95, 0.15),
        ("uart-shunt", "SHORT 3-4 FOR ONBOARD UART", 73, 40, 0.95, 0.15),
        ("power-note", "USB-C: 5V / 3A SOURCE   |   USB HOST + EXP POWER: EXT 5V REQUIRED", 51, 50, 1.05, 0.16),
    ):
        yield silk_text(key, text, x, y, size, thickness, back=True)
    for key, x0, x1, y in (
        ("title-rule", 32, 70, 27),
        ("legend-rule", 11, 91, 47),
    ):
        ident = uuid.uuid5(uuid.NAMESPACE_URL, "roco-pcb:silk:" + key)
        yield (f'  (gr_line (start {x0} {y}) (end {x1} {y}) '
               f'(stroke (width 0.20) (type default)) (layer "B.SilkS") (uuid "{ident}"))')


def write_board(path, placement, comps, nets, text_layout, fields, legend):
    lines = [board_header()]
    lines.append('  (net 0 "")')
    for code in sorted(nets):
        lines.append(f"  (net {code} {json.dumps(nets[code])})")
    for ref in sorted(comps, key=natural_key):
        value, fp_id = comps[ref]
        lib, name = fp_id.split(":", 1)
        x, y, angle, _box = placement.placed[ref]
        footprint = footprint_def(lib, name).embedded(
            ref, value, x, y, angle, placement.node_net,
            text_layout.get(ref))
        lines.append(footprint.removesuffix("  )"))
        for name, value in fields[ref].items():
            lines.append(
                f'    (property {json.dumps(name)} {json.dumps(value, ensure_ascii=False)} '
                '(at 0 0 0) (layer "F.Fab") (hide yes) '
                '(effects (font (size 1 1) (thickness 0.15))))')
        lines.append("  )")
    lines.extend(legend)
    lines.extend(back_silkscreen())
    lines.extend(edge_cuts(BOARD_W, BOARD_H, BOARD_RADIUS))
    lines.append("  (embedded_fonts no)")
    lines.append(")")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n")


def edge_cuts(width, height, radius):
    """Closed stadium-corner rectangle: 4 straight lines + 4 quarter arcs."""
    r = radius
    k = r / (2.0 ** 0.5)
    stroke = "(stroke (width 0.1) (type default)) (fill none) (layer \"Edge.Cuts\")"
    out = []
    segments = [
        ("line-top", "gr_line", (r, 0.0), None, (width - r, 0.0)),
        ("arc-tr", "gr_arc", (width - r, 0.0), (width - r + k, r - k),
         (width, r)),
        ("line-right", "gr_line", (width, r), None, (width, height - r)),
        ("arc-br", "gr_arc", (width, height - r),
         (width - r + k, height - r + k), (width - r, height)),
        ("line-bottom", "gr_line", (width - r, height), None, (r, height)),
        ("arc-bl", "gr_arc", (r, height), (r - k, height - r + k),
         (0.0, height - r)),
        ("line-left", "gr_line", (0.0, height - r), None, (0.0, r)),
        ("arc-tl", "gr_arc", (0.0, r), (r - k, r - k), (r, 0.0)),
    ]
    for name, kind, start, mid, end in segments:
        u = uuid.uuid5(uuid.NAMESPACE_URL, "roco-pcb:edge-cuts:" + name)
        if kind == "gr_line":
            body = f"(start {fmt(start[0])} {fmt(start[1])}) (end {fmt(end[0])} {fmt(end[1])})"
        else:
            body = (f"(start {fmt(start[0])} {fmt(start[1])}) "
                    f"(mid {fmt(mid[0])} {fmt(mid[1])}) "
                    f"(end {fmt(end[0])} {fmt(end[1])})")
        out.append(f'  ({kind} {body} {stroke} (uuid "{u}"))')
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--netlist", type=Path,
                        help="use an existing kicadsexpr netlist instead of exporting")
    parser.add_argument("--output", type=Path, default=PCB / "build" / "floorplan.kicad_pcb",
                        help="write a fresh floorplan (default: build/floorplan.kicad_pcb)")
    args = parser.parse_args()

    if args.output.resolve() == PCB / "roco_pcb.kicad_pcb":
        parser.error("the project board contains routing; choose a separate output file")

    netlist_path = args.netlist
    if netlist_path is None:
        netlist_path = PCB / "build" / "roco.net"
        export_netlist(netlist_path)
    comps, nets, node_net = parse_netlist(netlist_path)
    fields = {
        comp.one("ref").args[1]: {
            field.one("name").args[1]: field.args[1]
            for field in comp.one("fields").all("field")
            if len(field.args) > 1
            and field.one("name").args[1] not in ("Reference", "Value", "Footprint")
        }
        for comp in parse(netlist_path.read_text()).one("components").all("comp")
    }
    if len(comps) != 316 or len(nets) != 431:
        raise SystemExit(f"unexpected netlist size: {len(comps)} components, {len(nets)} nets")
    positions = schematic_positions()
    if netlist_path.is_file():
        sheetmap = netlist_sheets(netlist_path)
        for ref in comps:
            if ref not in positions and ref in sheetmap:
                positions[ref] = [(sheetmap[ref], 0.0, 0.0)]
    if set(positions) != set(comps):
        raise SystemExit(f"schematic/netlist ref mismatch: "
                         f"{sorted(set(positions) ^ set(comps))[:10]}")
    placement = layout(comps, nets, node_net, positions)
    text_layout, legend = plan_silkscreen(placement, comps)
    write_board(args.output, placement, comps, nets, text_layout, fields, legend)
    print(f"Placed {len(placement.placed)} / {len(comps)} footprints on "
          f"{BOARD_W:g} x {BOARD_H:g} mm, six copper layers "
          f"({', '.join(LAYER_ORDER)})")
    # Pad-net coverage check.
    assigned = 0
    total = 0
    for ref in comps:
        fpdef = placement.fpdef(ref)
        for pad in fpdef.pads:
            if pad[0]:
                total += 1
                if (ref, pad[0]) in node_net:
                    assigned += 1
    print(f"Assigned nets to {assigned} / {total} numbered pads "
          f"({len(node_net)} netlist nodes)")


if __name__ == "__main__":
    main()
