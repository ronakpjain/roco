"""Offline checks for the PCB project, pin plan and reference archive."""

import csv
import hashlib
import json
import os
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parent
DOCS = ROOT / "docs"
LIB = ROOT / "libraries"
SUPPORT = Path("/Applications/KiCad/KiCad.app/Contents/SharedSupport")
if not SUPPORT.is_dir():
    SUPPORT = Path("/usr/share/kicad")
FOOTPRINTS = Path(os.getenv("KICAD10_FOOTPRINT_DIR", SUPPORT / "footprints"))
MODELS = Path(os.getenv("KICAD10_3DMODEL_DIR", SUPPORT / "3dmodels"))


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def check_project():
    project = json.loads((ROOT / "roco_pcb.kicad_pro").read_text())
    top, = project["schematic"]["top_level_sheets"]
    pending = [ROOT / top["filename"]]
    seen = set()
    while pending:
        path = pending.pop()
        if path in seen:
            continue
        seen.add(path)
        text = path.read_text()
        if len(seen) == 1:
            require(f'(uuid "{top["uuid"]}")' in text, "Root UUID mismatch")
        for child in re.findall(r'\(property "Sheetfile" "([^"]+)"', text):
            pending.append(path.parent / child)
    require(seen == set(ROOT.glob("*.kicad_sch")), "Check for detached sheets")
    for table in ("sym-lib-table", "fp-lib-table"):
        for uri in re.findall(r'\(uri "([^"]+)"', (ROOT / table).read_text()):
            require(Path(uri.replace("${KIPRJMOD}", str(ROOT))).exists(), uri)
    print(f"{len(seen)} sheets")


def check_catalog():
    libraries = {p.stem: p.read_text() for p in LIB.glob("*.kicad_sym")}
    models = set()
    packages = set()
    parts = set()
    with (LIB / "parts.csv").open() as source:
        rows = list(csv.DictReader(source))
    for row in rows:
        name = row["part"]
        require(name not in parts, f"Duplicate part: {name}")
        parts.add(name)
        if row["datasheet"]:
            require((DOCS / "datasheets" / (row["datasheet"] + ".pdf")).is_file(), name)
        library = {"roco": "roco", "roco_power": "power"}.get(
            row["symbol"].split(":")[0], "parts")
        # Extract one top-level symbol, including all its units.
        text = libraries[library]
        start = text.find(f'(symbol "{name}"')
        require(start >= 0, f"Missing symbol: {name}")
        depth = 0
        for token in re.finditer(r'"(?:\\.|[^"\\])*"|[()]', text[start:]):
            depth += (token[0] == "(") - (token[0] == ")")
            if depth == 0:
                break
        block = text[start:start + token.end()]
        fp = row["footprint"]
        require(f'(property "Footprint" "{fp}"' in block, f"Wrong footprint: {name}")
        lib, package = fp.split(":")
        folder = LIB / "roco.pretty" if lib == "roco" else FOOTPRINTS / (lib + ".pretty")
        path = folder / (package + ".kicad_mod")
        require(path.is_file(), f"Missing footprint: {path} (check KICAD10_FOOTPRINT_DIR)")
        mod = path.read_text()
        pins = set(re.findall(r'\(number "([^"]+)"', block))
        pads = set(re.findall(r'\(pad "?([^"\s]+)"? ', mod))
        require(pins and pins == pads, f"{name} pin/pad mismatch: {pins ^ pads}")
        packages.add(fp)
        refs = re.findall(r'\(model "([^"]+)"', mod)
        require(refs, f"Missing model reference: {fp}")
        for ref in refs:
            model = Path(ref.replace("${KIPRJMOD}", str(ROOT))
                         .replace("${KICAD10_3DMODEL_DIR}", str(MODELS)))
            require(model.is_file(), f"Missing model: {model} (check KICAD10_3DMODEL_DIR)")
            with model.open("rb") as step:
                require(step.read(12) == b"ISO-10303-21", f"Invalid STEP: {model}")
            models.add(model)
    print(f"{len(parts)} catalog entries, {len(packages)} footprints, {len(models)} STEP models")


def check_pins():
    with (LIB / "sources/ECP5U-85-pinout.csv").open() as source:
        rows = csv.reader(source)
        header = next(row for row in rows if row[0] == "PAD")
        column = header.index("CABGA381")
        pins = {row[column]: row[1:4] for row in rows if len(row) > column}
    with (DOCS / "pin_plan.csv").open() as source:
        plan = list(csv.DictReader(source))
    for key in ("signal", "ball"):
        require(len({r[key] for r in plan}) == len(plan), f"Duplicate {key}")
    for row in plan:
        ball = row["ball"]
        expected = [row[k] for k in ("pin_function", "bank", "dual_function")]
        require(pins.get(ball) == expected, f"Pinout mismatch: {ball}")

    lpf = (ROOT.parent / "soc/constraints/roco.lpf").read_text()
    locations = re.findall(r'^\s*LOCATE\s+COMP\s+"([^"]+)"\s+SITE\s+"([^"]+)"\s*;',
                           lpf, re.MULTILINE)
    active = {}
    reserved = []
    for row in plan:
        signal = row["signal"]
        if row["direction"] == "dedicated":
            continue
        if (signal.startswith(("fifo_", "usb_", "host_", "exp_", "pmod[", "gpio["))
                or signal == "full_power_valid"):
            reserved.append(signal)
        else:
            active[signal] = row["ball"]
    require(sorted(locations) == sorted(active.items()),
            f"Check duplicate or changed LPF locations: {set(locations) ^ set(active.items())}")
    print(f"{len(plan)} pins: {len(active)} constrained, {len(reserved)} reserved, "
          f"{len(plan) - len(active) - len(reserved)} dedicated")


def check_net_rules():
    project = json.loads((ROOT / "roco_pcb.kicad_pro").read_text())
    classes = {c["name"] for c in project["net_settings"]["classes"]}
    patterns = project["net_settings"]["netclass_patterns"]
    for p in patterns:
        require(p["netclass"] in classes, f"Unknown netclass: {p}")
    board_text = (ROOT / "roco_pcb.kicad_pcb").read_text()
    board_nets = sorted(set(re.findall(r'\(net "([^"]+)"\)', board_text)))
    exact = {}
    for p in patterns:
        exact.setdefault(p["pattern"], set()).add(p["netclass"])
    rating = re.compile(r'^(?:V[0-9]|GND_|NC_)')
    high_speed = 0
    for net in board_nets:
        if net.startswith("unconnected-"):
            require("NC_0V_0A" in exact.get("unconnected-*", set()),
                    "Missing unconnected netclass pattern")
            continue
        assigned = exact.get(net, set())
        require(any(rating.match(c) for c in assigned),
                f"Missing voltage/current rating class for {net}")
        if "HighSpeed" in assigned:
            high_speed += 1
    for pattern, assigned in exact.items():
        if "*" in pattern or "?" in pattern:
            continue
        require(pattern in board_nets, f"Stale netclass pattern: {pattern}")
    dru = (ROOT / "roco_pcb.kicad_dru").read_text()
    require("(constraint return_path" not in dru,
            "KiCad 10.0 does not support the return_path custom constraint")
    for rule in ("High-speed via budget", "USB maximum route length",
                 "SDRAM maximum route length", "Oscillator maximum route length",
                 "Clock maximum route length", "FIFO maximum route length",
                 "SPI maximum route length", "Rating current track width",
                 "USB inner pairs", "USB outer pairs"):
        require(rule in dru, f"Missing custom DRC rule: {rule}")
    require((ROOT / "net_ratings.kicad_sch").is_file(),
            "Missing net ratings schematic sheet")
    root = (ROOT / "roco_pcb.kicad_sch").read_text()
    require('(property "Sheetfile" "net_ratings.kicad_sch"' in root,
            "Net ratings sheet is not linked from root schematic")
    print(f"{len(board_nets)} nets rated, {high_speed} high-speed")


def check_silkscreen():
    board = (ROOT / "roco_pcb.kicad_pcb").read_text()
    library_fps = sorted((LIB / "roco.pretty").glob("*.kicad_mod"))
    require(library_fps, "Missing local footprints")
    for fp in library_fps:
        require("Silk" in fp.read_text(),
                f"Local footprint lost its silkscreen: {fp}")
    # Split board into direct children of (kicad_pcb ...) and reject any
    # board-level drawing/text on a silk layer; footprint silk is preserved.
    children = []
    stack = []
    i = 0
    n = len(board)
    while i < n:
        c = board[i]
        if c == '"':
            j = i + 1
            while j < n:
                if board[j] == "\\":
                    j += 2
                    continue
                if board[j] == '"':
                    j += 1
                    break
                j += 1
            i = j
        elif c == "(":
            stack.append(i)
            i += 1
        elif c == ")":
            a = stack.pop()
            if len(stack) == 1:
                children.append(board[a:i + 1])
            i += 1
        else:
            i += 1
    silk_drawing = re.compile(r'\(layer[ \t]+"(?:F|B)\.SilkS"[ \t]*\)')
    top_silk = 0
    footprint_silk = 0
    for child in children:
        name = child[1:].lstrip().split(None, 1)[0]
        if name == "footprint":
            if silk_drawing.search(child):
                footprint_silk += 1
        elif silk_drawing.search(child):
            top_silk += 1
    require(top_silk == 0, f"Board-level silkscreen objects remain: {top_silk}")
    require(footprint_silk >= len(library_fps),
            "Footprint silkscreen missing on the board")
    print(f"Board frames/labels silk-free; footprint silkscreen retained "
          f"({footprint_silk} footprint blocks, {len(library_fps)} local footprints)")


def check_models():
    manifest = LIB / "sources/3dmodels.csv"
    with manifest.open() as source:
        rows = list(csv.DictReader(source))
    by_model = {}
    for row in rows:
        model = LIB / "3dmodels" / row["model"]
        require(model.is_file(), f"Missing local STEP model: {model}")
        data = model.read_bytes()
        require(data[:12] == b"ISO-10303-21", f"Invalid STEP: {model}")
        require(hashlib.sha256(data).hexdigest() == row["sha256"],
                f"STEP hash mismatch: {model}")
        require(row["model"] not in by_model, f"Duplicate model manifest row: {row['model']}")
        by_model[row["model"]] = row
    files = {p.name for p in (LIB / "3dmodels").glob("*.step")}
    require(files == set(by_model),
            f"Models missing from sources/3dmodels.csv: {files ^ set(by_model)}")
    transform = re.compile(
        r'\(model "\$\{KIPRJMOD\}/libraries/3dmodels/([^"]+)"\s*'
        r'\(offset\s*\(xyz\s*([^)]*)\)\s*\)\s*'
        r'\(scale\s*\(xyz\s*([^)]*)\)\s*\)\s*'
        r'\(rotate\s*\(xyz\s*([^)]*)\)\s*\)\s*\)')
    seen = set()
    for fp in sorted((LIB / "roco.pretty").glob("*.kicad_mod")):
        for model, offset, scale, rotate in transform.findall(fp.read_text()):
            require(model in by_model, f"Unlisted local model {model} in {fp.name}")
            row = by_model[model]
            require(" ".join(scale.split()) == "1 1 1", f"Unexpected scale in {fp.name}")
            require(" ".join(offset.split()) == row["offset_xyz"],
                    f"Model offset differs from manifest for {fp.name}")
            require(" ".join(rotate.split()) == row["rotate_xyz"],
                    f"Model rotation differs from manifest for {fp.name}")
            seen.add(model)
    require(seen == set(by_model),
            f"Manifest rows not referenced by a local footprint: {set(by_model) ^ seen}")
    print(f"3D model manifest verified: {len(rows)} local STEP models")


def check_sources():
    files = set(DOCS.rglob("*.pdf"))
    with (DOCS / "datasheet_sources.csv").open() as source:
        for row in csv.DictReader(source):
            path = DOCS / row["file"]
            require(path in files, f"Missing or duplicate PDF: {path}")
            files.remove(path)
            require(hashlib.sha256(path.read_bytes()).hexdigest() == row["sha256"],
                    f"Digest mismatch: {path}")
    require(not files, f"Unindexed PDFs: {files}")
    print("All datasheet hashes match")


if __name__ == "__main__":
    check_project()
    check_catalog()
    check_silkscreen()
    check_models()
    check_pins()
    check_sources()
    check_net_rules()
