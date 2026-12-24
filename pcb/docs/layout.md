# roco PCB layout

The routed board is a **102 × 60 mm** six-layer design built around the Lattice
ECP5 `LFE5U-85F-6BG381C` (U1, 381 balls on 0.8 mm pitch with 0.37 mm pads). It
uses **four signal layers** with a solid GND reference on In1 and split
+1V1/+3V3 pours on In4, matching the usual six-layer ECP5 breakout stackup:

| Layer | Use |
| --- | --- |
| F.Cu | front-side components, signal routing, dog-bone BGA fanout |
| In1.Cu | solid GND reference |
| In2.Cu | signal routing |
| In3.Cu | signal routing |
| In4.Cu | split +1V1 / +3V3 power pours |
| B.Cu | back-side passives, signal routing |

## Placement

- **Front (F.Cu, 257 footprints):** connectors (`J1` USB-C, `J2` 5 V input,
  `J20` USB-A host, `J21/J22` PMOD/GPIO, `J40/J41` debug headers, test points)
  stay on the front and keep their edge/overhang access. The left column holds
  power entry, power path, the four regulators and rail test points; the centre
  holds U10 SDRAM directly above U1, the FPGA bypass ring, debug switches/LEDs,
  Y1 and the JTAG/UART headers; the right holds the USB hub, FIFO/JTAG bridges,
  EEPROMs, crystals and the USB host section.
- **Back (B.Cu, 59 footprints):** small passives only, on aligned grids:
  - 28-part SDRAM/FPGA decoupling bank under U10 (`C400–C419`, `C430`,
    `C100–C104`, `R100`, `R144`) on a 7 × 4 grid with offset through-vias
    for GND/+1V1/+3V3 pads.
  - 16 regulator bias passives under the regulator blocks (two 4 × 2 banks).
  - 10 USB-host passives in a 5 × 2 grid under the host section.
  - 4 FIFO passives in a row under U33/U35.
  - `FB1` near the 2V5 regulator bank.
- **Back silkscreen:** `roco` wordmark and `by Ronak` credit, plus concise
  bench references: J40 JTAG pinout/probe short note, J41 UART pinout/onboard
  short note, USB-C/EXT 5V power reminder, and the rail-test order. No
  RISC-V/part-number silkscreen on the back. Front and back silk are DRC-clean
  with no overlaps or solder-mask clipping.

The B.Cu passive grids avoid the U1 dog-bone via field and connector
through-holes. The `BGA_ESCAPE` rule area tracks U1's new position
(41.5–60.5 mm × 15.6–33.1 mm) and includes In3.Cu for the 3W exemption.

## Fab and assembly notes

- The design target is the [JLC06161H-3313 stackup](https://jlcpcb.com/impedance)
  in the nominal 1.6 mm option (the calculator lists 1.54 mm finished, ±10%):
  1 oz outer copper, 0.5 oz inner copper, and finished dielectric
  separations of 0.0994 / 0.55 / 0.1088 / 0.55 / 0.0994 mm.
  For a non-coplanar 90 Ω pair on L1 over L2, the
  [JLCPCB calculator](https://jlcpcb.com/pcb-impedance-calculator) returns
  5.34 mil (0.1356 mm) trace width at 6.00 mil (0.1524 mm) edge spacing.
  This geometry applies to that layer and reference only.
  The board uses 0.30 mm diameter / 0.15 mm drill and 0.45 mm diameter /
  0.20 mm drill through-vias. [JLCPCB's multilayer capabilities](https://jlcpcb.com/capabilities/pcb-capabilities)
  list a 0.15 mm minimum via hole and 0.25 mm minimum via diameter, with a
  surcharge for 0.15 mm holes. Confirm the combination with the selected
  stackup; the offset vias do not require a via-in-pad process.
- U1 BGA fanout is via-in-pad-free dog-bone: every connected ball has a short
  45° F.Cu stub to a through via on the adjacent interstitial grid site
  (0.30 mm stub for power/GND balls, 0.15 mm for signals). Back-side decoupling
  plane vias are offset from their pads with short B.Cu stubs. This leaves F.Cu
  and the three inner/back signal layers available for routing.
- Four signal layers are available: F.Cu, In2.Cu, In3.Cu and B.Cu. In1.Cu
  remains a solid GND reference; In4.Cu carries the split +1V1 / +3V3 pours
  (0.10 mm minimum pour thickness so the pours thread the BGA via field).
- Double-sided SMT is required for the back-side 0603/0803 passives (the board
  already needed back-side assembly for the decoupling bank). All back-side
  parts are non-connector, non-fine-pitch passives.
- Connector overhangs and edge clearances are preserved: J1/J2 at the top edge,
  J20 USB-A overhanging the bottom edge, J21/J22 at the right edge, J40/J41 and
  rail test points along the bottom.
- The outline has no dedicated mounting holes. An enclosure can retain it
  with four insulating edge clips, one at each of the two x-spans
  [30, 34] mm and [64, 68] mm on both the top and bottom edges. Keep
  the clip jaws within 1.3 mm of the edge on both faces; those rectangles
  clear the current front and back footprint bounds. Support the board
  under the connectors during plug insertion and verify clip tolerances
  and mating-plug clearance against the enclosure model.
- In4 +1V1 pour extends under the U10 back-side bank so all bank +1V1 vias land
  on their rail pour. Two extensions at the north edge of the pour keep the
  B.Cu `sdram_clk`, `sdram_a[11]`, and `sdram_dq[12]` routes on the same
  side of the +1V1/+3V3 split.

## Verification commands

The board is fully connected, but the active routing rules report clearance and
width violations. Resolve them before fabrication and verify USB impedance,
SDRAM reference continuity, and core-rail voltage drop separately.

```sh
kicad-cli pcb drc --refill-zones --schematic-parity \
  --severity-all --all-track-errors --exit-code-violations --format json \
  -o pcb/build/drc.json pcb/roco_pcb.kicad_pcb
make -C pcb renders    # pcb/build/roco-top.png, roco-angle.png, roco-bottom.png
```

Placement/preview renders are in `pcb/build/` (`layout-preview-top.png` and
`layout-preview-bottom.png`); a back-side part index is written to
`pcb/build/back-parts.csv`.
