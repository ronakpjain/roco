#!/usr/bin/env python3
"""Generate the initial six-layer roco_pcb floorplan from the schematic netlist.

The board is a floorplan only: all 310 footprints carry their exact reference,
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

BOARD_W = 180.0
BOARD_H = 110.0
BOARD_MARGIN = 1.0
PLACE_GAP = 0.7
LAYER_ORDER = ("F.Cu", "In1.Cu", "In2.Cu", "In3.Cu", "In4.Cu", "B.Cu")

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

    def embedded(self, ref, value, x, y, angle, node_net):
        """Emit a board footprint with reference/value updates and pad nets."""
        out = [f'  (footprint {json.dumps(self.lib + ":" + self.name)}',
               '    (layer "F.Cu")',
               f'    (uuid "{uuid.uuid5(uuid.NAMESPACE_URL, "roco-pcb:" + ref)}")',
               f'    (at {fmt(x)} {fmt(y)}' + (f" {fmt(angle)}" if int(angle) % 360 else "") + ")"]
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
            out.append("    " + raw.replace("\n", "\n    "))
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
    "U1": ((90, 55), 0),
    "U10": ((86, 25), 0),
    "U11": ((108, 24), 0),
    "U40": ((113, 43.5), 0),
    "U36": ((113, 54), 0),
    "U37": ((113, 63.5), 0),
    "Q30": ((107, 74), 0),
    # --- Left: power entry and protection ---
    "J1": ((17, 5.5), 180),
    "J2": ((35, 7.5), 0),
    "D1": ((10, 16), 0),
    "D3": ((16, 18), 0),
    "D4": ((27, 18), 0),
    "U2": ((11, 27), 0),
    "U3": ((21, 27), 0),
    "U4": ((29, 27), 0),
    "U6": ((39, 27), 0),
    "U5": ((11, 38), 0),
    "D2": ((21, 38), 0),
    "U7": ((31, 38), 0),
    "U51": ((42, 40), 0),
    "U52": ((51, 40), 0),
    "U8": ((43, 51), 0),
    "U9": ((52, 51), 0),
    "TP1": ((60, 62), 0),
    # --- Left/bottom: regulators ---
    "U53": ((16, 82), 0),
    "L1": ((25, 82), 0),
    "U54": ((16, 99), 0),
    "L2": ((25, 99), 0),
    "U55": ((42, 82), 0),
    "L3": ((51, 82), 0),
    "U56": ((42, 99), 0),
    "L4": ((51, 99), 0),
    "TP2": ((32, 73), 0),
    "TP3": ((41, 73), 0),
    "TP4": ((50, 73), 0),
    "TP5": ((59, 73), 0),
    "TP6": ((8, 90), 0),
    # --- Bottom: clock, controls, headers ---
    "Y1": ((90, 80), 0),
    "J40": ((68, 100), 0),
    "J41": ((77, 101.5), 0),
    "SW1": ((88, 101), 0),
    "SW2": ((96, 101), 0),
    "SW3": ((104, 101), 0),
    "SW4": ((112, 101), 0),
    "D20": ((88, 106), 0),
    "D21": ((96, 106), 0),
    "D22": ((104, 106), 0),
    "D23": ((112, 106), 0),
    # --- Right/top: USB hub, crystals, ESD, expansion headers ---
    "U31": ((122, 12), 0),
    "U30": ((132, 18), 0),
    "Y2": ((146, 18), 0),
    "J21": ((171, 17), 0),
    "J22": ((171, 34), 0),
    "U24": ((158, 26), 0),
    "U25": ((158, 34), 0),
    # --- Right/middle: FT2232H, FT232H, EEPROMs, crystals ---
    "U32": ((134, 47), 0),
    "U34": ((150, 44), 0),
    "Y3": ((150, 53), 0),
    "U33": ((134, 71), 0),
    "U35": ((150, 64), 0),
    "Y4": ((150, 73), 0),
    # --- Right/bottom: USB full-speed host ---
    "U20": ((143, 91), 0),
    "U21": ((151, 90), 0),
    "U22": ((141, 101), 0),
    "U23": ((148, 101), 0),
    "J20": ((166, 100), 180),
}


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

    def fits(self, ref, cx, cy, angle, ignore=(), min_gap=PLACE_GAP):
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
        if x0 < BOARD_MARGIN - eps or y0 < BOARD_MARGIN - eps or \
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

    def place_at_center(self, ref, cx, cy, angle=0, ignore=(), min_gap=PLACE_GAP):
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
    """Neat two/three-row ring of FPGA bypass caps around the CABGA381."""
    x0, y0, x1, y1 = u1_box
    gap = PLACE_GAP
    bbox = footprint_def(*cs0603[0][1].split(":", 1)).bbox
    w06 = bbox[2] - bbox[0]
    h06 = bbox[3] - bbox[1]
    bbox8 = footprint_def(*cs0805[0][1].split(":", 1)).bbox
    w08 = bbox8[2] - bbox8[0]
    h08 = bbox8[3] - bbox8[1]
    cx = (x0 + x1) / 2.0
    cy = (y0 + y1) / 2.0
    slots = []  # (ref, centre_x, centre_y, angle)

    # Top: 3 rows x 7 columns of 0603, horizontal.
    pitch_x = w06 + 0.45
    pitch_y = h06 + 0.7
    row0 = y0 - gap - h06 / 2.0
    for row in range(3):
        y = row0 - row * pitch_y
        for col in range(7):
            x = cx + (col - 3) * pitch_x
            slots.append((x, y, 0))

    # Left: 2 columns x 6 rows of 0603, vertical.
    col0 = x0 - gap - h06 / 2.0
    col_x = [col0 - i * (h06 + 0.7) for i in range(2)]
    row_span = 63.0 - 47.0
    ys = [47.0 + i * row_span / 5.0 for i in range(6)]
    left_slots = []
    for x in col_x:
        for y in ys:
            left_slots.append((x, y, 90))

    # Right: 2 columns x 6 rows of 0603, vertical.
    col0r = x1 + gap + h06 / 2.0
    col_xr = [col0r + i * (h06 + 0.7) for i in range(2)]
    right_slots = []
    for x in col_xr:
        for y in ys:
            right_slots.append((x, y, 90))

    # Bottom: 2 rows x 6 columns of 0805 (10 uF bulk), horizontal.
    pitch8 = w08 + 0.45
    bot0 = y1 + gap + h08 / 2.0
    bottom_slots = []
    for row in range(2):
        y = bot0 + row * (h08 + 0.7)
        for col in range(6):
            x = cx + (col - 2.5) * pitch8
            bottom_slots.append((x, y, 0))

    top_count = min(len(slots), len(cs0603))
    chosen = []
    for (ref, _fp), (x, y, a) in zip(cs0603[:top_count], slots):
        chosen.append((ref, x, y, a))
    rest = cs0603[top_count:]
    for (ref, _fp), (x, y, a) in zip(rest[:len(left_slots)], left_slots):
        chosen.append((ref, x, y, a))
    rest2 = rest[len(left_slots):]
    for (ref, _fp), (x, y, a) in zip(rest2[:len(right_slots)], right_slots):
        chosen.append((ref, x, y, a))
    for (ref, _fp), (x, y, a) in zip(cs0805, bottom_slots):
        chosen.append((ref, x, y, a))
    return chosen


def layout(comps, nets, node_net, positions):
    placement = Placement(comps, nets, node_net)
    major_refs = {ref for ref in comps if not is_passive(ref)}
    missing = major_refs - set(ANCHORS)
    extra = set(ANCHORS) - major_refs
    if missing or extra:
        raise SystemExit(f"anchor table mismatch: missing={sorted(missing)} extra={sorted(extra)}")

    # 1. Every anchor (ICs, connectors, crystals, switches, LEDs, inductors,
    #    test points) goes to its floorplan location first.
    for ref in sorted(ANCHORS, key=natural_key):
        (cx, cy), angle = ANCHORS[ref]
        placement.place_at_center(ref, cx, cy, angle)

    # 2. FPGA bypass capacitors in a ring around U1.
    sheet_of = {}
    for ref, entries in positions.items():
        sheets = {entry[0] for entry in entries}
        if len(sheets) == 1:
            sheet_of[ref] = next(iter(sheets))
        else:
            sheet_of[ref] = None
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
        placement.place_at_center(ref, cx, cy, angle, min_gap=0.1)

    # 3. Remaining passives: assign each to the nearest non-TP major on its
    #    schematic sheet, then flood outward from that anchor's courtyard.
    by_sheet = defaultdict(list)
    for ref, entries in positions.items():
        by_sheet[entries[0][0]].append(ref)

    assignments = {}
    for ref in comps:
        if ref in placement.placed:
            continue
        if sheet_of.get(ref) == "fpga.kicad_sch":
            # FPGA configuration straps (CFG/PROGRAMN/INITN/DONE/TCK) near U11/U1.
            assignments[ref] = "U11"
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

    # Pre-sort half-millimetre offsets by distance from the anchor centre.
    offsets = []
    for hx in range(-240, 241):
        for hy in range(-240, 241):
            offsets.append((hx * hx + hy * hy, hx * 0.5, hy * 0.5))
    offsets.sort()

    # Larger parts (1210/0805/electrolytic/inductor beads) first, so they get
    # the closest slots; then small passives.
    groups = defaultdict(list)
    for ref, anchor in assignments.items():
        groups[anchor].append(ref)
    ordered = []
    for anchor, refs in groups.items():
        refs.sort(key=lambda r: (
            -((footprint_def(*comps[r][1].split(":", 1)).bbox[2] -
               footprint_def(*comps[r][1].split(":", 1)).bbox[0]) *
              (footprint_def(*comps[r][1].split(":", 1)).bbox[3] -
               footprint_def(*comps[r][1].split(":", 1)).bbox[1])),
            natural_key(r)))
        ordered.extend((anchor, ref) for ref in refs)
    for anchor, ref in ordered:
        placement.place_passive_near(ref, anchor, offsets)

    if len(placement.placed) != len(comps):
        missing_refs = sorted(set(comps) - set(placement.placed), key=natural_key)
        raise SystemExit(f"unplaced components: {missing_refs}")

    # Sanity: no courtyard overlap and all footprints on the board.
    boxes = []
    for ref, (x, y, angle, box) in placement.placed.items():
        x0, y0, x1, y1 = box
        if x0 < BOARD_MARGIN - 1e-6 or y0 < BOARD_MARGIN - 1e-6 or \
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


def write_board(path, placement, comps, nets):
    lines = [board_header()]
    lines.append('  (net 0 "")')
    for code in sorted(nets):
        lines.append(f"  (net {code} {json.dumps(nets[code])})")
    for ref in sorted(comps, key=natural_key):
        value, fp_id = comps[ref]
        lib, name = fp_id.split(":", 1)
        x, y, angle, _box = placement.placed[ref]
        lines.append(footprint_def(lib, name).embedded(
            ref, value, x, y, angle, placement.node_net))
    lines.append(
        '  (gr_rect (start 0 0) (end 180 110) (stroke (width 0.1) (type default)) '
        '(fill none) (layer "Edge.Cuts") '
        f'(uuid "{uuid.uuid5(uuid.NAMESPACE_URL, "roco-pcb:edge-cuts")}"))')
    lines.append("  (embedded_fonts no)")
    lines.append(")")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--netlist", type=Path,
                        help="use an existing kicadsexpr netlist instead of exporting")
    parser.add_argument("--output", type=Path, default=PCB / "roco_pcb.kicad_pcb")
    args = parser.parse_args()

    netlist_path = args.netlist
    if netlist_path is None:
        netlist_path = PCB / "build" / "roco.net"
        export_netlist(netlist_path)
    comps, nets, node_net = parse_netlist(netlist_path)
    if len(comps) != 310 or len(nets) != 428:
        raise SystemExit(f"unexpected netlist size: {len(comps)} components, {len(nets)} nets")
    positions = schematic_positions()
    if set(positions) != set(comps):
        raise SystemExit(f"schematic/netlist ref mismatch: "
                         f"{sorted(set(positions) ^ set(comps))[:10]}")
    placement = layout(comps, nets, node_net, positions)
    write_board(args.output, placement, comps, nets)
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
