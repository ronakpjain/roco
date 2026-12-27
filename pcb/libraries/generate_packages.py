"""Generate local packages. Dimensions in mm, board viewed from above."""

from pathlib import Path

import cadquery as cq

ROOT = Path(__file__).resolve().parent
BLACK = cq.Color(0.16, 0.16, 0.18)
METAL = cq.Color(0.77, 0.78, 0.80)
WHITE = cq.Color(0.94, 0.92, 0.84)

# Retrieved vendor/library STEP files live under 3dmodels/ (see sources/3dmodels.csv).
# These transforms align two retrieved models to their custom pad origins.
MODEL_TRANSFORMS = {
    "B2P-VH": ("0 -4.05 3.05", "0 0 0"),
    "SOT-9X3": ("0 0 0", "0 0 90"),
}



def strip_silkscreen(text):
    """Return a copy of a footprint with silk graphics and fields removed."""
    class Node:
        __slots__ = ("start", "end", "parts")
        def __init__(self, start):
            self.start = start
            self.end = start
            self.parts = []
    root = Node(0)
    stack = [root]
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "(":
            node = Node(i)
            stack[-1].parts.append(("node", node))
            stack.append(node)
            i += 1
        elif c == ")":
            node = stack.pop()
            node.end = i + 1
            i += 1
        elif c == '"':
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == '"':
                    j += 1
                    break
                j += 1
            stack[-1].parts.append(("str", i, j, text[i:j]))
            i = j
        elif c.isspace():
            i += 1
        else:
            j = i
            while j < n and not text[j].isspace() and text[j] not in "()":
                j += 1
            stack[-1].parts.append(("atom", i, j, text[i:j]))
            i = j
    top = next(part[1] for part in root.parts if part[0] == "node")
    edits = []
    for child in [part[1] for part in top.parts if part[0] == "node"]:
        name = next((p[3] for p in child.parts if p[0] == "atom"), None)
        layer = None
        for sub in [p[1] for p in child.parts if p[0] == "node"]:
            if next((p[3] for p in sub.parts if p[0] == "atom"), None) != "layer":
                continue
            vals = [p for p in sub.parts if p[0] in ("str", "atom")]
            if len(vals) >= 2:
                layer = vals[1]
            break
        if layer is None or layer[3].strip('"') not in ("F.SilkS", "B.SilkS"):
            continue
        newval = "F.Fab" if layer[3].strip('"') == "F.SilkS" else "B.Fab"
        newraw = ('"' + newval + '"') if layer[0] == "str" else newval
        subtype = ([p[3] for p in child.parts if p[0] == "atom"] + [None, None])[1]
        if name == "property" or (name == "fp_text" and subtype in ("reference", "value")):
            edits.append((layer[1], layer[2], newraw))
        else:
            a = child.start
            b = child.end
            ls = text.rfind("\n", 0, a) + 1
            if text[ls:a].strip(" \t") == "":
                a = ls
            j = b
            while j < n and text[j] in " \t":
                j += 1
            if j < n and text[j] == "\n":
                b = j + 1
            edits.append((a, b, ""))
    edits.sort()
    out = []
    last = 0
    for a, b, rep in edits:
        out.append(text[last:a])
        out.append(rep)
        last = b
    out.append(text[last:])
    return "".join(out)


class Package:
    def __init__(self, name, description, bounds, through=False):
        self.name = name
        self.model = cq.Assembly(name=name)
        kind = "through_hole" if through else "smd"
        self.lines = [f'(footprint "{name}" (version 20241229) (generator "roco")',
                      f' (layer "F.Cu") (descr "{description}") (attr {kind})']
        x1, y1, x2, y2 = bounds
        self.lines.append(f' (fp_rect (start {x1} {y1}) (end {x2} {y2}) '
                          '(stroke (width 0.05) (type default)) (fill none) (layer "F.CrtYd"))')
        for key, text, y, layer in [("Reference", "REF**", y1-0.9, "SilkS"),
                                    ("Value", name, y2+0.9, "Fab")]:
            self.lines.append(f' (property "{key}" "{text}" (at {(x1+x2)/2:g} {y:g}) '
                              f'(layer "F.{layer}") (effects (font (size 1 1) (thickness 0.15))))')

    def outline(self, points, layer="Fab", close=True):
        for (x, y), (u, v) in zip(points, points[1:] + (points[:1] if close else [])):
            self.lines.append(f' (fp_line (start {x:g} {y:g}) (end {u:g} {v:g}) '
                              f'(stroke (width 0.12) (type default)) (layer "F.{layer}"))')

    def smd(self, number, x, y, w, h, layers="Cu Mask Paste", margin=0):
        layers = " ".join(f'"F.{i}"' for i in layers.split())
        radius = min(0.05 / min(w, h), 0.25)
        extra = f" (solder_mask_margin {margin})" if margin else ""
        self.lines.append(f' (pad "{number}" smd roundrect (at {x:g} {y:g}) '
                          f'(size {w:g} {h:g}) (layers {layers}) '
                          f'(roundrect_rratio {radius:g}){extra})')

    def hole(self, number, x, y, diameter, drill):
        shape = "rect" if number == 1 else "circle"
        self.lines.append(f' (pad "{number}" thru_hole {shape} (at {x} {y}) '
                          f'(size {diameter} {diameter}) (drill {drill}) (layers "*.Cu" "*.Mask"))')

    def box(self, x, y, z, w, d, h, color=METAL, radius=0):
        obj = cq.Workplane("XY").box(w, d, h)
        if radius:
            obj = obj.edges("|Z").fillet(radius)
        self.model.add(obj.translate((x, -y, z+h/2)),
                       name=f"feature-{len(self.model.children)+1}", color=color)

    def save(self):
        offset, rotate = MODEL_TRANSFORMS.get(self.name, ("0 0 0", "0 0 0"))
        self.lines.append(f' (model "${{KIPRJMOD}}/libraries/3dmodels/{self.name}.step" '
                          f'(offset (xyz {offset})) (scale (xyz 1 1 1)) (rotate (xyz {rotate})))\n)')
        text = "\n".join(self.lines) + "\n"
        (ROOT / "roco.pretty" / f"{self.name}.kicad_mod").write_text(text)
        silkless = ROOT / "silkless" / "roco.pretty"
        silkless.mkdir(parents=True, exist_ok=True)
        (silkless / f"{self.name}.kicad_mod").write_text(strip_silkscreen(text))


def qfn(name, width, depth, lands):
    x, y = width/2, depth/2
    p = Package(name, f"TI {name}, see package drawing and stencil example",
                (-x-.5, -y-.5, x+.5, y+.5))
    p.outline([(-x, -y+.35), (-x+.35, -y), (x, -y), (x, y), (-x, y)])
    p.outline([(-x-.35, -y+.25), (-x-.35, -y-.35), (-x+.15, -y-.35)], "SilkS", False)
    p.outline([(x+.32, y-.12), (x+.32, y+.32), (x-.12, y+.32)], "SilkS", False)
    body = cq.Workplane("XY").box(width, depth, .85).edges("|Z").fillet(.045)
    body = body.faces(">Z").workplane().center(-x+.34, y-.34).hole(.28, .06)
    p.model.add(body.translate((0, 0, .525)), name="body", color=BLACK)
    for n, (cx, cy, w, h) in enumerate(lands, 1):
        # Model the exposed termination, excluding the PCB toe extension.
        a, b = max(-x, cx-w/2), min(x, cx+w/2)
        c, d = max(-y, cy-h/2), min(y, cy+h/2)
        p.box((a+b)/2, (c+d)/2, 0, b-a, d-c, .10, radius=.04)
        if name == "RNM0015A" and 7 <= n <= 13:
            # Solder-mask-defined power lands. Keep both pin numbers on each
            # fork; the VIN and VOUT pairs must each share a net.
            p.smd(n, cx, cy, w+.10, h+.10, "Cu Mask", -.05)
            if n in (9, 10, 11):
                length = .72 if n == 10 else .575
                for sign in (-1, 1):
                    p.smd("", cx+sign*(length+.20)/2, cy, length, h, "Paste")
            else:
                p.smd("", cx, cy, w, h, "Paste")
        elif n == 17:
            p.smd(n, cx, cy, w, h, "Cu Mask")
            p.smd("", cx, cy, 1.55, 1.55, "Paste")
        else:
            p.smd(n, cx, cy, w, h)
    return p


def regulators():
    # RUX0012A, TI 4224010/A.
    qfn("RUX0012A", 2, 2.5, [
        (-.675, -.35, 1.05, .4), (-.675, .35, 1.05, .4),
        *((i, 1.15, .2, .6) for i in (-.75, -.25, .25, .75)),
        (.675, .35, 1.05, .4), (.675, -.35, 1.05, .4),
        *((i, -1.15, .2, .6) for i in (.75, .25, -.25, -.75))]).save()
    # RGT0016C, no thermal vias imposed by the library.
    edge = (-.75, -.25, .25, .75)
    qfn("RGT0016C", 3, 3, [
        *((-1.4, i, .6, .24) for i in edge),
        *((i, 1.4, .24, .6) for i in edge),
        *((1.4, -i, .6, .24) for i in edge),
        *((-i, -1.4, .24, .6) for i in edge), (0, 0, 1.68, 1.68)]).save()
    # RNM0015A, TI 4222000/B. Pin 10 is offset from the package centre.
    p = qfn("RNM0015A", 2.5, 3, [
        *((-1.15, i, .6, .25) for i in edge),
        (-.725, 1.4, .25, .6), (-.225, 1.4, .25, .6),
        (.275, 1.4, .25, .6), (.775, 1.4, .25, .6),
        (.775, .5, 1.35, .25), (.60, 0, 1.70, .25), (.775, -.5, 1.35, .25),
        (.775, -1.4, .25, .6), (.275, -1.4, .25, .6),
        (-.225, -1.4, .25, .6), (-.725, -1.4, .25, .6)])
    for sign, n in [(1, 7), (-1, 13)]:
        p.smd(n, .525, sign*1.225, .6, .35, "Cu")
        p.smd("", .525, sign*1.225, .35, .25, "Mask Paste")
    p.save()


def passives():
    p = Package("SRP4020TA", "Bourns SRP4020TA shielded inductor", (-2.9, -2.45, 2.9, 2.45))
    p.outline([(-2.225, -2.03), (2.225, -2.03), (2.225, 2.03), (-2.225, 2.03)])
    p.box(0, 0, .1, 4.45, 4.06, 1.9, BLACK, .28)
    for n, sign in enumerate((-1, 1), 1):
        p.smd(n, sign*1.85, 0, 1.5, 2.4)
        p.box(sign*1.855, 0, 0, .76, 1.8, .1)
        p.box(sign*2.235, 0, .1, .02, 1.8, 1.25)
        p.outline([(-2.32, sign*1.5), (-2.32, sign*2.15),
                   (2.32, sign*2.15), (2.32, sign*1.5)], "SilkS", False)
    p.save()

    p = Package("Keystone_5019", "Keystone 5019 compact SMT test point, 3.81 x 2.03 mm land",
                (-2.205, -1.315, 2.205, 1.315))
    p.smd(1, 0, 0, 3.81, 2.03)
    p.outline([(-1.905, -.7), (1.905, -.7), (1.905, .7), (-1.905, .7)])
    loop = (cq.Workplane("XZ").polyline([(-1.905, 0), (1.905, 0), (1.905, 1.25),
                                         (1.2, 2.29), (-1.2, 2.29), (-1.905, 1.25)])
            .close().polyline([(-1.5, .35), (1.5, .35), (1.5, 1.2),
                               (.95, 1.9), (-.95, 1.9), (-1.5, 1.2)])
            .close().extrude(.51, both=True))
    p.model.add(loop, name="loop", color=METAL)
    p.save()


def timing():
    # HCI 0153M4 5.0 x 3.2 mm 4-pad crystal; datasheet land pattern 1.6 x 1.3,
    # 2.2 mm horizontal gap and 1.0 mm vertical gap.
    p = Package("HCI_0153M4", "HCI 0153M4 SMD 5032-4P crystal, 5.0 x 3.2 mm",
                (-2.75, -1.9, 2.75, 1.9))
    p.outline([(-2.5, -1.6), (2.5, -1.6), (2.5, 1.6), (-2.5, 1.6)])
    for n, (x, y) in ((1, (-1.9, 1.15)), (2, (1.9, 1.15)),
                      (3, (1.9, -1.15)), (4, (-1.9, -1.15))):
        p.smd(n, x, y, 1.6, 1.3)
    p.box(0, 0, 0, 5.0, 3.2, 0.65, BLACK, 0.12)
    p.box(0, 0, 0.65, 4.2, 2.5, 0.12, METAL, 0.04)
    p.save()

    # JYJE 5TJ4 SMD 5032-4P; datasheet suggested layout 2.0 x 1.2 pads,
    # 1.7 mm horizontal gap and 1.0 mm vertical gap.
    p = Package("JYJE_5TJ4", "JYJE 5TJ4 SMD 5032-4P crystal, 5.0 x 3.2 mm",
                (-2.95, -1.8, 2.95, 1.8))
    p.outline([(-2.5, -1.6), (2.5, -1.6), (2.5, 1.6), (-2.5, 1.6)])
    for n, (x, y) in ((1, (-1.85, 1.1)), (2, (1.85, 1.1)),
                      (3, (1.85, -1.1)), (4, (-1.85, -1.1))):
        p.smd(n, x, y, 2.0, 1.2)
    p.box(0, 0, 0, 5.0, 3.2, 0.8, BLACK, 0.12)
    p.box(0, 0, 0.8, 4.2, 2.5, 0.12, METAL, 0.04)
    p.save()

    # SCTF 7CM (SX7M) 7.0 x 5.0 mm oscillator; datasheet solder pad layout
    # 2.0 x 1.8, 5.08 mm horizontal and 4.2 mm vertical centre spacing.
    p = Package("SCTF_SX7M", "SCTF 7CM series SMD 7050-4P oscillator, 7.0 x 5.0 mm",
                (-3.8, -2.8, 3.8, 2.8))
    p.outline([(-3.5, -2.5), (3.5, -2.5), (3.5, 2.5), (-3.5, 2.5)])
    for n, (x, y) in ((1, (-2.54, 2.1)), (2, (2.54, 2.1)),
                      (3, (2.54, -2.1)), (4, (-2.54, -2.1))):
        p.smd(n, x, y, 2.0, 1.8)
    p.box(0, 0, 0, 7.0, 5.0, 0.95, BLACK, 0.18)
    p.box(0, 0, 0.95, 5.7, 3.7, 0.25, METAL, 0.06)
    p.save()


def protection():
    # SOT-9X3 (0.8 mm pitch, 1.15 mm lead span), datasheet top view:
    # pin 1 D+ bottom-left, pin 2 D- bottom-right, pin 3 GND top-centre.
    p = Package("SOT-9X3", "SOT-9X3 0.8 mm pitch 3-lead ESD protection package",
                (-0.85, -0.9, 0.85, 0.9))
    p.outline([(-0.4, -0.6), (0.4, -0.6), (0.4, 0.6), (-0.4, 0.6)])
    p.smd(1, -0.4, 0.575, 0.4, 0.45)
    p.smd(2, 0.4, 0.575, 0.4, 0.45)
    p.smd(3, 0.0, -0.575, 0.4, 0.45)
    for x, y in ((-0.4, 0.575), (0.4, 0.575), (0.0, -0.575)):
        p.box(x, y, 0, 0.34, 0.38, 0.05)
    p.box(0, 0, 0.05, 0.8, 1.2, 0.42, BLACK, 0.04)
    p.save()


def connectors():
    p = Package("B2P-VH", "JST VH vertical locking header", (-2.5, -4.25, 6.5, 5.3), True)
    outline = [(-1.95, -2), (-.75, -2), (-.75, -3.7), (4.71, -3.7),
               (4.71, -2), (5.91, -2), (5.91, 4.8), (-1.95, 4.8)]
    p.outline(outline)
    p.outline(outline, "SilkS")
    p.outline([(-2.35, -.3), (-2.05, 0), (-2.35, .3)], "SilkS")
    p.box(1.98, 1.4, 0, 7.86, 6.8, 2, WHITE)
    p.box(1.98, -2.85, 0, 5.46, 1.7, 8.5, WHITE)
    p.box(1.98, -1.7, 7, 5.46, .6, 1, WHITE)
    for n, x in enumerate((0, 3.96), 1):
        p.hole(n, x, 0, 3, 1.7)
        p.box(x, 0, -3.2, 1.14, 1.14, 12.6)
    p.save()

    # TE drawing 292303 E12 sheet 1, T/H. Shield row to front = 10.28.
    p = Package("TE_292303-1", "TE 292303-1 USB-A right angle through hole",
                (-8.65, -1.95, 8.65, 13.95), True)
    p.outline([(-6.9, -1.01), (6.9, -1.01), (6.9, 12.99), (-6.9, 12.99)])
    p.outline([(-7, .75), (-7, -1.18), (7, -1.18), (7, .75)], "SilkS", False)
    p.outline([(-3.8, -1.78), (-3.5, -1.4), (-3.2, -1.78)], "SilkS")
    shell = (cq.Workplane("XY").box(13.8, 14, 7.01).edges("|Y").fillet(.4)
             .faces("<Y").workplane().rect(13.8, 6.3).cutBlind(-12))
    p.model.add(shell.translate((0, -5.99, 3.505)), name="shell", color=METAL)
    p.box(0, 5.7, 4.05, 11.8, 12.3, 1.8, BLACK)
    for n, x in enumerate((-3.5, -1, 1, 3.5), 1):
        p.hole(n, x, 0, 1.55, .92)
        p.box(x, 0, -2.84, .6, .35, 2.84)
        p.box(x, 6, 3.9, .85, 10, .15, cq.Color(.89, .72, .27))
    for x in (-6.57, 6.57):
        p.hole("SH", x, 2.71, 3.1, 2.3)
        p.box(x, 2.71, -3.61, .35, 1.8, 3.61)
        # Side silk lines are omitted: the closed USB HOST frame occupies
        # the same bottom-edge corridor and owns that outline.
    p.save()


if __name__ == "__main__":
    regulators()
    passives()
    timing()
    protection()
    connectors()
