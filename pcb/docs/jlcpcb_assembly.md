# JLCPCB fabrication and assembly package

**Hold fabrication** pending the [electrical review](si.md), vendor CAM
and part sourcing. The package is for review. The release command checks
geometry and file generation; run `make -C pcb electrical` separately.

The release package is generated reproducibly from the routed board with:

```sh
make -C pcb release
```

That target gates on `make -C pcb check` and `make -C pcb drc`, then runs
[`scripts/gen_jlcpcb_release.py`](../scripts/gen_jlcpcb_release.py) under
KiCad's Python (`pcbnew`). Outputs go to the ignored `pcb/build/jlcpcb/`
directory; nothing in the generated package is used as an input to the design.

## Package contents

- `roco_pcb_jlcpcb_gerbers.zip` — flat Gerber/drill package for bare PCB
  fabrication.
- `roco_pcb_bom.csv` — grouped assembly BOM with `MPN` and `LCSC Part #`
  populated for every designator.
- `roco_pcb_bom_grade8.csv` — standalone alternative for consigned
  `LFE5U-85F-8BG381C`. Match U1 manually by MPN. Its catalog field is blank
  because [C1552002](https://jlcpcb.com/partdetail/C1552002) identifies grade 7.
  Only U1 changes. Use one BOM per order.
- `roco_pcb_cpl.csv` — assembly placement file with JLCPCB/EasyEDA footprint
  rotation and origin corrections.
- `roco_pcb_lcsc_stock_notes.csv` — a copy of the tracked
  [LCSC stock notes](lcsc_stock_notes.csv).
- `roco_pcb_through_hole.csv` — through-hole and mixed-technology footprints.
- `roco_pcb_jlcpcb_assembly.zip` — the four assembly files above.
- `roco_pcb_jlcpcb_order_notes.md`, `release-notes.md`,
  `roco_pcb_jlcpcb_BUILD-INFO.txt`, `SHA256SUMS` — order checklist, source
  provenance, tool versions and checksums.

## Order settings

- PCB: **8 layers**, **75 × 75 mm**, **1.6 mm**, target via
  **0.15 mm drill / 0.30 mm pad**, target routed width **0.115 mm**.
  Confirm the routing geometry and USB cross-sections with CAM after rerouting.
- Stackup: **JLC08161H-3313** (1 oz outer / 0.5 oz inner copper):
  F.Sig / In1 GND / In2 Sig / In3 Power / In4 GND / In5 Sig / In6 GND / B.Sig.
- Select surface finish, solder-mask and silkscreen colors on the order page.
- Assembly requires the **Standard PCBA** tier for the controlled-impedance
  stackup, with double-sided placement (77 active front and 261 active back
  footprints, plus three fiducials on each side and two front tooling holes;
  346 total footprints, including back-side small passives and fifteen SOT-9X3
  `TPD2EUSB30DRTR` ESD arrays U21/U31/U57–U69) and mixed SMT/through-hole
  population. For SMT-only assembly, deselect the mixed through-hole parts and
  hand-solder them.
- The 75 × 75 mm outline meets the 70 × 70 mm Standard PCBA minimum without
  mandatory process rails, though the overhanging connectors still need the
  order preview checked. Six 1 mm/2 mm fiducials (`FID1–FID3` top,
  `FID4–FID6` bottom) and two 1.152 mm NPTH tooling holes (`TH1`, `TH2`) are
  included on the board. These board-only mechanical footprints are excluded
  from the BOM and CPL. JLCPCB recommends three or four fiducials along the
  board edges and two or three tooling holes in opposite corners.
- After routing, the Gerber export must run with `--check-zones` to verify and
  refill the copper pours. In1, In4 and In6 are solid GND references.

## CPL generation

The board's `LCSC Part #` fields determine placement corrections. The script
compares each KiCad footprint's copper pads to the EasyEDA footprint pads in
the tracked snapshot
[`scripts/jlc_easyeda_pad_data.json`](../scripts/jlc_easyeda_pad_data.json)
(LCSC parts captured through the EasyEDA component API on 2026-12-25,
converted to millimetres relative to the footprint origin). It searches the
0/90/180/270° rotations and origin shifts that align the pad sets, using two
equivalent orientations for non-polar two-pad passives.

- Board-only fiducials and tooling holes (`FID1–FID6`, `TH1`, `TH2`) are
  excluded from the BOM and CPL and appear only in the fabrication/placement
  notes.
- `U1` has no public EasyEDA footprint. The release checks the top-side CPL
  position and rotation against all 381 positions in the Lattice pinout.
  Confirm the A1 corner at upper left in top view; A1 itself has no ball.
- `Q32` uses the EasyEDA SOIC-8 origin. C154919 was checked on 2026-12-30;
  all eight pad centers match the previous part. The release checks the bottom-side
  mirror and all eight pin positions within 0.05 mm.
- Keep the 0.1% tolerance on R25/R26, R50/R51, R60/R61, R70/R71 and
  R80/R81. A 1% substitution changes the [DC limits](power_budget.md).
- `R8`, `R14`, `R18` and `R22` use 1% Yageo 0603 parts. `U11` uses `C401671`
  for the same `W25Q128JVSIM` with programmable QE defaulting to zero.
- `D3`/`D4` (`SMBJ6.0CA-E3/52`) match the generic SMB EasyEDA footprint with a
  0.44 mm pad-centre difference and are flagged in `cpl_corrections.md`.
  Both ends move outward equally. The release requires at least 1.8 × 2.2 mm
  overlap per land. These bidirectional parts can turn 180°.
- Always check the JLCPCB placement preview before payment; the order preview
  is authoritative.

## Sourcing and stock caveats

The canonical stock snapshot is [lcsc_stock_notes.csv](lcsc_stock_notes.csv)
(JLCPCB parts lookup 2026-12-26). The release script validates each noted designator's
LCSC/MPN against the board before copying it into the package.

- **`U1` `LFE5U-85F-6BG381C` / `C1551697`** — LCSC stock **0**; no compatible
  speed grade was in stock at JLCPCB. For consignment, check
  [Mouser's grade 8 listing](https://www.mouser.com/en/ProductDetail/Lattice/LFE5U-85F-8BG381C).
  The [Lattice ordering tables](ECP5-ECP5-5G-Family-Data-Sheet-FPGA-DS-02012-v3.4.pdf)
  on pp. 100–101 list both grades as commercial ECP5U-85F CABGA381.
  Use the same board and CPL. Verify timing for the fitted grade.
- **`U20` `TUSB1106IPWRQ1` / `C2671848`** — LCSC stock **3** pieces;
  a five-board order needs replenishment, consignment or fewer boards.

Re-run the stock lookup before ordering; the CSV is the tracked source of
truth, and its exceptions should be updated whenever a part is substituted or
stock returns.

## Related notes

- [Parts selection and quantities](parts_selection.md)
- [Layout, stackup and impedance notes](layout.md)
- [Mechanical and connector verification](layout.md#mechanical-and-connector-verification)
- [FTDI EEPROM provisioning](ftdi_eeprom.md)
- [Power budget](power_budget.md)
