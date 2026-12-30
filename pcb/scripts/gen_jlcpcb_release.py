#!/usr/bin/env python3
"""Generate the tracked JLCPCB fabrication and assembly release package.

Run with KiCad's Python (pcbnew is required), normally through:

    make -C pcb release

The script writes everything into pcb/build/jlcpcb/ and never modifies the
schematic or board. EasyEDA pad geometry is read from the versioned snapshot
`jlc_easyeda_pad_data.json`, so the CPL export is reproducible offline.
"""

from __future__ import annotations

import argparse
import csv
import datetime as dt
import hashlib
import json
import math
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

try:
    import pcbnew
except ImportError:
    sys.exit("gen_jlcpcb_release.py needs KiCad's Python with pcbnew; use `make -C pcb release`")

ROOT = Path(__file__).resolve().parent.parent
REPO = ROOT.parent
DEFAULT_OUT = ROOT / "build" / "jlcpcb"
EASYEDA_DATA = Path(__file__).resolve().parent / "jlc_easyeda_pad_data.json"
STOCK_NOTES = ROOT / "docs" / "lcsc_stock_notes.csv"
BOARD = ROOT / "roco_pcb.kicad_pcb"
KICAD_CLI = "kicad-cli"
STACKUP = "JLC08161H-3313"
NONPOLAR = ("R", "C", "L", "FB", "F")
WARN_MM = 0.35


def natural(value: str):
    return [int(t) if t.isdigit() else t for t in re.split(r"(\d+)", value)]


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def normalize_footprint(name: str) -> str:
    match = re.fullmatch(r"(?:C|R|L|LED)_(\d{4})_\d+Metric", name)
    return match.group(1) if match else name


def field_text(fp, name: str) -> str:
    return fp.GetFieldText(name).strip() if fp.HasField(name) else ""


def write_csv(path: Path, header: list[str], rows: list[list]):
    with path.open("w", newline="", encoding="utf-8") as handle:
        writer = csv.writer(handle)
        writer.writerow(header)
        writer.writerows(rows)


def board_metrics(board):
    footprints = list(board.GetFootprints())
    tracks = [t for t in board.GetTracks() if t.GetClass() != "PCB_VIA"]
    vias = [t for t in board.GetTracks() if t.GetClass() == "PCB_VIA"]
    bbox = board.GetBoardEdgesBoundingBox()
    top = sum(1 for fp in footprints if not fp.IsFlipped())
    bottom = len(footprints) - top
    via_sizes = {}
    for via in vias:
        key = (round(pcbnew.ToMM(via.GetDrillValue()), 2),
               round(pcbnew.ToMM(via.GetWidth(pcbnew.F_Cu)), 2))
        via_sizes[key] = via_sizes.get(key, 0) + 1
    return {
        "footprints": len(footprints),
        "top": top,
        "bottom": bottom,
        "tracks": len(tracks),
        "vias": len(vias),
        "via_sizes": sorted(via_sizes.items()),
        "min_width": min(pcbnew.ToMM(t.GetWidth()) for t in tracks),
        "min_via_drill": min(pcbnew.ToMM(v.GetDrillValue()) for v in vias),
        "min_via_pad": min(pcbnew.ToMM(v.GetWidth(pcbnew.F_Cu)) for v in vias),
        "layers": board.GetCopperLayerCount(),
        "copper_names": [board.GetLayerName(layer) for layer in board.GetEnabledLayers().CuStack()],
        "thickness": pcbnew.ToMM(board.GetDesignSettings().GetBoardThickness()),
        "width": round(pcbnew.ToMM(bbox.GetWidth())),
        "height": round(pcbnew.ToMM(bbox.GetHeight())),
    }


def generate_bom(board, outdir: Path):
    groups = {}
    skipped = []
    for fp in sorted(board.GetFootprints(), key=lambda f: natural(f.GetReference())):
        ref = fp.GetReference()
        if fp.IsDNP() or fp.IsExcludedFromBOM():
            skipped.append(ref)
            continue
        mpn = field_text(fp, "MPN")
        lcsc = field_text(fp, "LCSC Part #")
        if not mpn or not lcsc:
            raise SystemExit(f"{ref}: missing MPN or LCSC Part #")
        footprint = normalize_footprint(fp.GetFPIDAsString().split(":")[-1])
        value = fp.GetValue()
        key = (footprint, value, lcsc, mpn)
        groups.setdefault(key, []).append(ref)
    rows = []
    for (footprint, value, lcsc, mpn), refs in groups.items():
        rows.append([", ".join(refs), footprint, len(refs), value, lcsc, mpn])
    header = ["Designator", "Footprint", "Quantity", "Value", "LCSC Part #", "MPN"]
    write_csv(outdir / "roco_pcb_bom.csv", header, rows)
    # Same die, package and temperature range; separate BOM for consignment.
    alternate = [row.copy() for row in rows]
    u1 = next(row for row in alternate if row[0] == "U1")
    if u1[3:] != ["LFE5U-85F-6BG381C", "C1551697", "LFE5U-85F-6BG381C"]:
        raise SystemExit("Requalify the U1 alternate after an FPGA change")
    # C1552002 is grade 7. Require an exact consigned MPN for grade 8.
    u1[3:] = ["LFE5U-85F-8BG381C", "", "LFE5U-85F-8BG381C"]
    write_csv(outdir / "roco_pcb_bom_grade8.csv", header, alternate)
    total = sum(row[2] for row in rows)
    print(f"BOM: {len(rows)} lines, {total} designators" + (f", skipped {skipped}" if skipped else ""))
    return rows


def load_easyeda():
    data = json.loads(EASYEDA_DATA.read_text())
    parts = data["parts"]
    fallbacks = data.get("template_fallbacks", {})
    return parts, fallbacks


def easyeda_pads(lcsc: str, footprint: str, parts, fallbacks):
    entry = parts.get(lcsc)
    if entry is None and footprint in fallbacks:
        entry = parts.get(fallbacks[footprint])
    if entry is None:
        return None
    return entry


def rot(point, degrees):
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    return (point[0] * c + point[1] * s, -point[0] * s + point[1] * c)


def norm_pad_num(number: str) -> str:
    return number[1:] if re.fullmatch(r"P\d+", number) else number


def centroids(pads):
    grouped = {}
    for number, x, y in pads:
        grouped.setdefault(number, []).append((x, y))
    return {n: (sum(p[0] for p in pts) / len(pts), sum(p[1] for p in pts) / len(pts))
            for n, pts in grouped.items()}


def nn_err(a, b):
    return max(min(math.dist(p, q) for q in b) for p in a)


def match_pads(kpads, epads, nonpolar):
    kc = centroids(kpads)
    best = None
    for numfix in (False, True):
        ec = centroids([((norm_pad_num(n) if numfix else n), x, y) for n, x, y in epads])
        common = [n for n in kc if n and n in ec]
        if len(common) < 2:
            continue
        for theta in (0, 90, 180, 270):
            er = {n: rot(ec[n], theta) for n in common}
            shift = tuple(
                (max(kc[n][i] for n in common) + min(kc[n][i] for n in common)
                 - max(er[n][i] for n in common) - min(er[n][i] for n in common)) / 2
                for i in (0, 1)
            )
            err = max(math.dist(kc[n], (er[n][0] + shift[0], er[n][1] + shift[1])) for n in common)
            candidate = (len(common), -round(err, 2), theta, shift, err)
            if best is None or candidate[:2] > best[:2]:
                best = candidate
    if best and best[4] < 0.5:
        _, _, theta, shift, err = best
        method = "pad numbers"
    else:
        kp = [(x, y) for _, x, y in kpads]
        best = None
        for theta in (0, 90, 180, 270):
            ep = [rot((x, y), theta) for _, x, y in epads]
            for q in ep[:1]:
                for p in kp:
                    shift = (p[0] - q[0], p[1] - q[1])
                    err = nn_err([(x + shift[0], y + shift[1]) for x, y in ep], kp)
                    if best is None or err < best[2] - 1e-6:
                        best = (theta, shift, err)
        theta, shift, err = best
        method = "geometry"
    if nonpolar and theta in (180, 270):
        theta -= 180
        kx = sum(p[1] for p in kpads) / len(kpads)
        ky = sum(p[2] for p in kpads) / len(kpads)
        ec = rot((sum(p[1] for p in epads) / len(epads), sum(p[2] for p in epads) / len(epads)), theta)
        shift = (kx - ec[0], ky - ec[1])
    return theta, shift, err, method


def verify_placements(board, rows, parts):
    """Project package coordinates from the exported CPL back onto board copper."""
    origin = board.GetDesignSettings().GetAuxOrigin()
    by_ref = {row[0]: row for row in rows}
    with (ROOT / "libraries/sources/ECP5U-85-pinout.csv").open() as source:
        reader = csv.reader(source)
        header = next(row for row in reader if row and row[0] == "PAD")
        col = header.index("CABGA381")
        balls = [row[col] for row in reader if len(row) > col and row[col] not in ("", "-")]
    grid = "ABCDEFGHJKLMNPRTUVWY"
    bga = [(n, (int(n[1:]) - 10.5) * 0.8, (grid.index(n[0]) - 9.5) * 0.8)
           for n in balls]
    if len(set(balls)) != 381:
        raise SystemExit("Incomplete Lattice CABGA381 ball map")
    for ref in ("U1", "Q32", "D3", "D4"):
        fp = board.FindFootprintByReference(ref)
        _, x, y, side, angle = by_ref[ref]
        bottom = side == "Bottom"
        if bottom != fp.IsFlipped() or bottom != (ref == "Q32"):
            raise SystemExit(f"{ref}: wrong placement side")
        cx = pcbnew.ToMM(origin.x) + float(x.removesuffix("mm"))
        cy = pcbnew.ToMM(origin.y) - float(y.removesuffix("mm"))
        pads = {p.GetNumber(): p for p in fp.Pads()}
        code = field_text(fp, "LCSC Part #")
        package = bga if ref == "U1" else parts[code]["pads"]
        if set(pads) != {p[0] for p in package} or len(pads) != len(package):
            raise SystemExit(f"{ref}: package pad numbers differ")
        for number, px, py in package:
            dx, dy = rot((px, py), float(angle))
            pad = pads[number]
            pos = pad.GetPosition()
            ex = abs(cx + (-dx if bottom else dx) - pcbnew.ToMM(pos.x))
            ey = abs(cy + dy - pcbnew.ToMM(pos.y))
            if code == "C83659":
                # EasyEDA SMB lands: 2.0475 x 2.241 mm. Different pad lengths
                # shift both centres outward; check actual overlap on each end.
                box = pad.GetBoundingBox()
                if float(angle) % 180 or fp.GetOrientationDegrees() % 180:
                    raise SystemExit(f"{ref}: expected horizontal SMB lands")
                for size, target, delta, minimum in (
                    (box.GetWidth(), 2.0475, ex, 1.8), (box.GetHeight(), 2.241, ey, 2.2)
                ):
                    width = pcbnew.ToMM(size)
                    if min(width, target, (width + target) / 2 - delta) < minimum:
                        raise SystemExit(f"{ref}.{number}: insufficient SMB land overlap")
            elif math.hypot(ex, ey) > (0.001 if ref == "U1" else 0.05):
                raise SystemExit(f"{ref}.{number}: CPL misses copper by {ex:g}, {ey:g} mm")
    print("CPL verified: U1 Lattice ball map, Q32 mirrored pins, D3/D4 SMB land overlap")


def generate_cpl(board, outdir: Path):
    parts, fallbacks = load_easyeda()
    origin = board.GetDesignSettings().GetAuxOrigin()
    ox, oy = pcbnew.ToMM(origin.x), pcbnew.ToMM(origin.y)
    rows, table, skipped = [], [], []
    flags = 0
    for fp in sorted(board.GetFootprints(), key=lambda f: natural(f.GetReference())):
        ref = fp.GetReference()
        lcsc = field_text(fp, "LCSC Part #")
        if not lcsc or fp.IsDNP() or fp.IsExcludedFromBOM():
            skipped.append(ref)
            continue
        footprint = fp.GetFPIDAsString().split(":")[-1]
        bottom = fp.IsFlipped()
        side = "Bottom" if bottom else "Top"
        mirror_x = -1 if bottom else 1
        px, py = pcbnew.ToMM(fp.GetPosition().x), pcbnew.ToMM(fp.GetPosition().y)
        angle_k = fp.GetOrientationDegrees()
        angle_v = (180 - angle_k) % 360 if bottom else angle_k
        kpads = []
        for pad in fp.Pads():
            if pad.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH:
                continue
            pos = pad.GetPosition()
            kpads.append((pad.GetNumber(),
                          *rot((mirror_x * (pcbnew.ToMM(pos.x) - px), pcbnew.ToMM(pos.y) - py), -angle_v)))
        entry = easyeda_pads(lcsc, footprint, parts, fallbacks)
        if entry is None:
            flags += 1
            rows.append((ref, f"{px - ox:.4f}mm", f"{oy - py:.4f}mm", side,
                         f"{round(angle_v % 360, 2):g}"))
            table.append((ref, footprint, lcsc, "(none)", 0, 0.0, 0.0, float("nan"),
                          "no EasyEDA footprint, KiCad position"))
            continue
        prefix = re.match(r"[A-Z]+", ref).group(0)
        nonpolar = prefix in NONPOLAR and len({n for n, _, _ in kpads}) == 2
        theta, shift, err, method = match_pads(kpads, [tuple(p) for p in entry["pads"]], nonpolar)
        delta = rot(shift, angle_v)
        delta = (mirror_x * delta[0], delta[1])
        jx, jy = px + delta[0], py + delta[1]
        rows.append((ref, f"{jx - ox:.4f}mm", f"{oy - jy:.4f}mm", side,
                     f"{round((angle_v + theta) % 360, 2):g}"))
        table.append((ref, footprint, lcsc, entry["package"], theta, delta[0], -delta[1], err, method))
        if not err <= WARN_MM:
            flags += 1
    verify_placements(board, rows, parts)
    write_csv(outdir / "roco_pcb_cpl.csv",
              ["Designator", "Mid X", "Mid Y", "Layer", "Rotation"], rows)

    groups = {}
    for ref, kfp, lcsc, efp, theta, dx, dy, err, method in table:
        key = (kfp, lcsc, efp, theta, round(dx, 2) + 0.0, round(dy, 2) + 0.0, method)
        group = groups.setdefault(key, [[], 0.0])
        group[0].append(ref)
        group[1] = max(group[1], err) if err == err else err
    order = sorted(groups.items(), key=lambda kv: (
        kv[0][3] == 0 and kv[0][4] == 0 and kv[0][5] == 0
        and kv[0][6] != "no EasyEDA footprint, KiCad position",
        natural(kv[1][0][0])))
    with (outdir / "cpl_corrections.md").open("w", encoding="utf-8") as handle:
        handle.write("| Parts | KiCad footprint | LCSC | EasyEDA footprint | Turn (deg) "
                     "| Move X (mm) | Move Y (mm) | Match error (mm) | Matched by |\n")
        handle.write("|---|---|---|---|---:|---:|---:|---:|---|\n")
        for (kfp, lcsc, efp, theta, dx, dy, method), (refs, err) in order:
            flag = " **check**" if not err <= WARN_MM else ""
            handle.write(f"| {', '.join(refs)} | {kfp} | {lcsc} | {efp} | {theta} | {dx:+.2f} | {dy:+.2f} "
                         f"| {err:.2f}{flag} | {method} |\n")
    print(f"CPL: {len(rows)} placements, {flags} flagged for preview")
    return rows, table, flags, skipped


def generate_through_hole(board, outdir: Path):
    rows = []
    order = ["PTH", "NPTH", "SMD"]
    attrs = {pcbnew.PAD_ATTRIB_PTH: "PTH", pcbnew.PAD_ATTRIB_NPTH: "NPTH",
             pcbnew.PAD_ATTRIB_SMD: "SMD", pcbnew.PAD_ATTRIB_CONN: "CONN"}
    for fp in sorted(board.GetFootprints(), key=lambda f: natural(f.GetReference())):
        kinds = {attrs.get(pad.GetAttribute(), "OTHER") for pad in fp.Pads()}
        if kinds & {"PTH", "NPTH"}:
            ordered = [kind for kind in order if kind in kinds]
            ordered += sorted(kinds - set(order))
            footprint = normalize_footprint(fp.GetFPIDAsString().split(":")[-1])
            rows.append([fp.GetReference(), fp.GetValue(), footprint, "+".join(ordered)])
    write_csv(outdir / "roco_pcb_through_hole.csv",
              ["Designator", "Value", "Footprint", "PadTypes"], rows)
    print(f"through-hole: {len(rows)} footprints")
    return rows


def copy_stock_notes(board, outdir: Path):
    by_ref = {fp.GetReference(): fp for fp in board.GetFootprints()}
    with STOCK_NOTES.open(newline="", encoding="utf-8") as handle:
        rows = list(csv.DictReader(handle))
    for row in rows:
        for ref in (r.strip() for r in row["Designators"].split(",")):
            if ref not in by_ref:
                raise SystemExit(f"stock notes reference unknown designator {ref}")
            fp = by_ref[ref]
            if field_text(fp, "MPN") != row["MPN"] or field_text(fp, "LCSC Part #") != row["LCSC Part #"]:
                raise SystemExit(f"stock notes mismatch for {ref}: board has "
                                 f"{field_text(fp, 'MPN')} / {field_text(fp, 'LCSC Part #')}")
    shutil.copyfile(STOCK_NOTES, outdir / "roco_pcb_lcsc_stock_notes.csv")
    print(f"stock notes: {len(rows)} tracked exceptions")
    return rows


def run(cmd, cwd=None):
    result = subprocess.run(cmd, cwd=cwd, text=True, capture_output=True)
    if result.returncode != 0:
        sys.stderr.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(f"command failed: {' '.join(cmd)}")
    return result


def generate_gerbers(board, metrics, outdir: Path):
    gerber_dir = outdir / "gerbers"
    if gerber_dir.exists():
        shutil.rmtree(gerber_dir)
    gerber_dir.mkdir(parents=True)
    layers = metrics["copper_names"] + [
        "F.Paste", "B.Paste", "F.Silkscreen", "B.Silkscreen",
        "F.Mask", "B.Mask", "Edge.Cuts",
    ]
    run([KICAD_CLI, "pcb", "export", "gerbers", "--output", str(gerber_dir),
         "--layers", ",".join(layers), "--check-zones", str(BOARD)])
    run([KICAD_CLI, "pcb", "export", "drill", "--output", str(gerber_dir),
         "--format", "excellon", "--drill-origin", "absolute",
         "--excellon-units", "mm", "--excellon-separate-th", str(BOARD)])
    with zipfile.ZipFile(outdir / "roco_pcb_jlcpcb_gerbers.zip", "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(gerber_dir.iterdir()):
            if path.is_file():
                archive.write(path, path.name)
    print(f"Gerbers: {metrics['layers']} copper layers + masks/silk/paste/edge/drills zipped")


def zip_assembly(outdir: Path):
    names = ["roco_pcb_bom.csv", "roco_pcb_cpl.csv",
             "roco_pcb_lcsc_stock_notes.csv", "roco_pcb_through_hole.csv"]
    with zipfile.ZipFile(outdir / "roco_pcb_jlcpcb_assembly.zip", "w", zipfile.ZIP_DEFLATED) as archive:
        for name in names:
            archive.write(outdir / name, name)


def git_commit():
    result = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=REPO,
                            text=True, capture_output=True)
    return result.stdout.strip() if result.returncode == 0 else "unknown"


def kicad_version():
    result = subprocess.run([KICAD_CLI, "--version"], text=True, capture_output=True)
    return result.stdout.strip() if result.returncode == 0 else "unknown"


def write_notes(board, metrics, outdir: Path, bom_rows, cpl_rows, table, flags, skipped, tht_rows, stock_rows):
    commit = git_commit()
    version = kicad_version()
    today = dt.date.today().isoformat()
    stock_lines = "\n".join(
        f"- **{row['Designators']} {row['MPN']} / {row['LCSC Part #']}** — LCSC stock {row['LCSC stock']}: {row['Status']}."
        for row in stock_rows)
    via_sizes = "\n".join(
        f"- {count} vias at {drill:g} mm drill / {pad:g} mm pad"
        for (drill, pad), count in metrics["via_sizes"])
    bom_count = sum(row[2] for row in bom_rows)
    top = sum(1 for row in cpl_rows if row[3] == "Top")
    bottom = len(cpl_rows) - top
    copper = ", ".join(metrics["copper_names"])
    tht_refs = ", ".join(row[0] for row in tht_rows)
    no_easyeda = [row for row in table if row[8] == "no EasyEDA footprint, KiCad position"]
    flagged = [row for row in table if row[7] != row[7] or row[7] > WARN_MM]
    flagged_summary = "\n".join(
        f"- `{ref}` ({lcsc}, {kfp}): EasyEDA footprint {efp}, match error "
        f"{'n/a' if err != err else f'{err:.2f} mm'}; review in placement preview."
        for ref, kfp, lcsc, efp, theta, dx, dy, err, method in flagged)
    cpl_note = (
        "All non-polar two-pad parts use the smaller 0°/180° equivalent correction. "
        "Rotations and offsets are computed from the checked-in EasyEDA pad snapshot "
        "(`scripts/jlc_easyeda_pad_data.json`), not generic package heuristics."
    )
    if no_easyeda:
        cpl_note += " Parts without an EasyEDA footprint keep their KiCad placement: " + \
            ", ".join(f"`{row[0]}` ({row[2]})" for row in no_easyeda) + "."
    if flagged_summary:
        cpl_note += "\n\nFlagged / check in preview:\n\n" + flagged_summary
    cpl_note += """

Local checks: U1 matches all 381 Lattice ball positions (A1 corner upper
left in top view; A1 itself is unpopulated). Q32 matches all eight pins
after mirroring. D3 and D4 are bidirectional: their symmetric pad spacing
difference leaves at least 1.8 × 2.2 mm land overlap at each end.
"""
    alternate_note = (
        "For a consigned LFE5U-85F-8BG381C use `roco_pcb_bom_grade8.csv` "
        "instead of the default BOM with the same CPL and Gerbers. U1 has no catalog ID in that BOM; match the consigned MPN manually. Confirm "
        "availability and A1 orientation with the assembler before payment."
    )

    hold = (
        "**HOLD FABRICATION.** Review `pcb/docs/si.md` before ordering. "
        "The 96 MHz SDRAM profile fails the external timing screen. "
        "Confirm the 48 MHz interface and supply margins, vendor CAM and sourcing."
    )
    order_notes = f"""# roco PCB — JLCPCB order package

{hold}

Source board: `pcb/roco_pcb.kicad_pcb` at commit `{commit}`.
Exported with KiCad {version} on {today}.

Regenerate this package with `make -C pcb release`. Tracked assembly and stock
notes live in `pcb/docs/jlcpcb_assembly.md` and `pcb/docs/lcsc_stock_notes.csv`.

## Bare PCB fabrication settings

Upload `roco_pcb_jlcpcb_gerbers.zip` to the JLCPCB PCB order page.

Order settings:

- Layers: **{metrics['layers']}**
- Dimensions: **{metrics['width']} × {metrics['height']} mm**
- Thickness: **{metrics['thickness']:g} mm**
- Stackup: **{STACKUP}** (1 oz outer copper, 0.5 oz inner copper; F.Sig / In1 GND / In2 Sig / In3 Power / In4 GND / In5 Sig / In6 GND / B.Sig)
- Minimum via: **{metrics['min_via_drill']:g} mm drill / {metrics['min_via_pad']:g} mm pad** ({metrics['vias']} vias)
{via_sizes}
- Minimum routed width: **{metrics['min_width']:g} mm**
- Surface finish, solder-mask color, and silkscreen color are not encoded in the Gerbers; select them on the order page

The Gerber zip is flat and contains:

- {metrics['layers']} copper layers: {copper}
- Front and back solder mask, silkscreen, and paste
- Edge.Cuts
- Separate plated and non-plated Excellon drill files (PTH and NPTH)
- Gerber job file

Validation:

- `make -C pcb check` and `make -C pcb drc` are prerequisites of `make -C pcb release`; the latest DRC run reported 0 violations, 0 unconnected items, 0 schematic-parity mismatches and 0 ignored checks.
- Zones are refilled/checked by the export; In1, In4 and In6 are solid GND references.
- REQUIRED: via-in-pad on both sides. Specify POFV (IPC-4761 Type VII resin fill,
  planarization and copper caps). Confirm drill sizes with CAM; do not tent only.

## Assembly files

The schematic and board carry `MPN` and `LCSC Part #` fields for all designators.
The generated BOM has {len(bom_rows)} grouped lines covering all {bom_count} references:

- `roco_pcb_bom.csv`: {len(bom_rows)} lines, {bom_count} designators
- `roco_pcb_cpl.csv`: {len(cpl_rows)} placement rows in mm, {top} top / {bottom} bottom
- `roco_pcb_lcsc_stock_notes.csv`: tracked LCSC stock exceptions
- `roco_pcb_through_hole.csv`: {len(tht_rows)} footprints with through-hole / NPTH pads

CPL notes:

{cpl_note}

{alternate_note}

Stock exceptions (JLCPCB snapshot 2026-12-26; reconfirm before ordering):

{stock_lines}

Assembly details:

- Double-sided SMT population is required; the back side has {metrics['bottom']} small passives.
- Through-hole/mixed footprints: {tht_refs}.
  `J1` has SMD contacts, plated shield slots, and non-plated alignment holes.
- JLCPCB supports mixed SMT + THT assembly. For SMT-only assembly, deselect the
  mixed through-hole parts and hand-solder them.
- The special impedance stackup requires the Standard PCBA tier, not Economic PCBA.
- Check the JLCPCB placement preview before payment; the final order preview is authoritative.
"""
    (outdir / "roco_pcb_jlcpcb_order_notes.md").write_text(order_notes, encoding="utf-8")

    release_notes = f"""JLCPCB order files for the {metrics['layers']}-layer roco PCB, generated from `{commit}` with KiCad {version}.

{hold}

## Upload files

1. **PCB fabrication:** `roco_pcb_jlcpcb_gerbers.zip`
   - {metrics['layers']} layers, {metrics['width']} × {metrics['height']} mm, {metrics['thickness']:g} mm
   - Stackup: {STACKUP} (1 oz outer / 0.5 oz inner); solid GND on In1, In4 and In6
   - Includes {metrics['layers']} copper layers, front/back masks, silkscreens, paste, Edge.Cuts, PTH/NPTH drills, and job file
   - Minimum via: {metrics['min_via_drill']:g} mm drill / {metrics['min_via_pad']:g} mm pad; minimum track {metrics['min_width']:g} mm
   - Select surface finish and mask/silkscreen colors on the order page
2. **Assembly BOM:** `roco_pcb_bom.csv`
   - {len(bom_rows)} grouped lines / {bom_count} designators
   - MPN and LCSC Part # populated for every line
3. **Assembly CPL:** `roco_pcb_cpl.csv`
   - {len(cpl_rows)} placements: {top} top, {bottom} bottom
   - Require POFV (IPC-4761 Type VII filled and copper-capped via-in-pad) on both faces.
   - Rotations and placement offsets computed from the tracked EasyEDA pad snapshot

Use Standard PCBA for the special stackup and double-sided placement. Check the JLCPCB placement preview for pin-1 orientation.

## Stock caveat (JLCPCB snapshot 2026-12-26)

{stock_lines}

{alternate_note}

See `roco_pcb_jlcpcb_order_notes.md` for the full order checklist and CPL notes.
"""
    (outdir / "release-notes.md").write_text(release_notes, encoding="utf-8")
    print(hold)

    build_info = f"""roco PCB JLCPCB release package
Source board: pcb/roco_pcb.kicad_pcb
Source commit: {commit}
Board SHA-256: {sha256(BOARD)}
Generated: {dt.datetime.now(dt.timezone.utc).isoformat(timespec='seconds')}
KiCad CLI: {version}
Board: {metrics['layers']} layers, {metrics['width']} x {metrics['height']} mm, {metrics['thickness']:g} mm
Footprints: {metrics['footprints']} ({metrics['top']} top / {metrics['bottom']} bottom)
Vias: {metrics['vias']}; tracks: {metrics['tracks']}
BOM: {len(bom_rows)} lines / {bom_count} designators
CPL: {len(cpl_rows)} placements, {flags} flagged for preview
"""
    (outdir / "roco_pcb_jlcpcb_BUILD-INFO.txt").write_text(build_info, encoding="utf-8")


def write_checksums(outdir: Path):
    lines = []
    for path in sorted(outdir.iterdir()):
        if path.is_file() and path.name != "SHA256SUMS":
            lines.append(f"{sha256(path)}  {path.name}")
    (outdir / "SHA256SUMS").write_text("\n".join(lines) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", type=Path, default=DEFAULT_OUT,
                        help=f"output directory (default: {DEFAULT_OUT})")
    args = parser.parse_args()
    outdir = args.output.resolve()
    if outdir.exists():
        shutil.rmtree(outdir)
    outdir.mkdir(parents=True)

    board = pcbnew.LoadBoard(str(BOARD))
    metrics = board_metrics(board)
    bom_rows = generate_bom(board, outdir)
    cpl_rows, table, flags, skipped = generate_cpl(board, outdir)
    tht_rows = generate_through_hole(board, outdir)
    stock_rows = copy_stock_notes(board, outdir)
    generate_gerbers(board, metrics, outdir)
    zip_assembly(outdir)
    write_notes(board, metrics, outdir, bom_rows, cpl_rows, table, flags, skipped, tht_rows, stock_rows)
    write_checksums(outdir)
    print(f"release package written to {outdir}")


if __name__ == "__main__":
    main()
