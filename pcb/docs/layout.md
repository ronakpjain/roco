# roco PCB layout

The routed board is a **102 × 60 mm** eight-layer design built around the Lattice
ECP5 `LFE5U-85F-6BG381C` (U1, 381 balls on 0.8 mm pitch with 0.37 mm pads). It
uses **four signal layers**, each adjacent to a solid GND plane, with the
+1V1/+3V3 power pours isolated on In3.Cu:

| Layer | Use |
| --- | --- |
| F.Cu | front-side components, signal routing, dog-bone BGA fanout (ref In1 GND, 0.0994 mm) |
| In1.Cu | solid GND reference |
| In2.Cu | signal routing (ref In1 GND, 0.100 mm core) |
| In3.Cu | split +1V1 / +3V3 power pours |
| In4.Cu | solid GND reference |
| In5.Cu | signal routing (ref In6 GND, 0.100 mm core; bounded by In4 GND, 0.3568 mm) |
| In6.Cu | solid GND reference |
| B.Cu | back-side passives, signal routing (ref In6 GND, 0.0994 mm) |

## Routing checks

Run `make -C pcb routing` with KiCad 10 Python after refilling and saving
zones. Both `check` and `release` include this step. Run `drc` as well for
clearance, layer-specific width and connectivity checks. The Python check
counts track centerlines including branches, excluding via barrels. Its
length and via limits preserve routing improvements; they do not establish
impedance or timing. Keep C302 and C303 beneath U30 with a single signal
via each. Reduce the interim FIFO_REF limit when R352 moves closer.

`make -C pcb route-inventory` ranks every net with tracks, vias or zones
in `build/route-inventory.csv`. Review routes at least 5 mm longer than a
tree joining pad centers, with four or more vias, or ten or more segments
under 0.1 mm. The tree ignores obstacles, branching between pads, timing,
pair matching and layer changes. The difference is not recoverable length.
Inspect pours separately; track lengths omit their copper.

Use filled, capped vias in U30's only ground pad (USB251xB Table 3-2,
VSS) and both TPS62130 thermal pads. Keep six 0.20 mm drilled vias between
the L1 output pour and the In3 core plane. Verify the voltage at U1 at
load: 1.045–1.155 V including ripple and transients. A preliminary 3 A
resistive estimate leaves little margin; see the power budget.

## Placement

- **Front (F.Cu, 232 SMT placements, 10 through-hole parts, 3 fiducials and 2 tooling
  holes):** connectors (`J1` USB-C, `J2` 5 V input, `J20` USB-A host,
  `J21/J22` PMOD/GPIO, `J40/J41` debug headers, test points) stay on the front
  and keep their edge/overhang access. The left column holds
  power entry, power path, the four regulators and rail test points; the centre
  holds U10 SDRAM directly above U1, the FPGA bypass ring, debug switches/LEDs,
  Y1 and the JTAG/UART headers; the right holds the USB hub, FIFO/JTAG bridges,
  EEPROMs, crystals and the USB host section.
- **Back (B.Cu, 106 SMT placements plus 3 fiducials):** U31 under J1, passives on
  aligned grids plus the three oscillator crystals and their load capacitors
  placed beneath their ICs (Y2/C300/C301 under U30, Y3/C320/C321 under U32,
  Y4/C350/C351 under U33), the reverse-polarity protection MOSFET `Q32` and its gate
  pulldown `R372` near `J2`, and thirteen `TPD2EUSB30DRTR` SOT-9X3 ESD arrays
  (`U57–U69`) beside the J21/J22 Pmod/GPIO and J40/J41 JTAG/UART header pins:
  - 26 × 100 nF under U1 use the existing supply and ground vias in both
    lands: 12 on +1V1, four on +2V5 and ten on +3V3. The remaining eight
    0603 core capacitors stay under U10 with `C100–C104` and `R144`.
    The local 0402 footprint uses 0.50 × 0.54 mm pads on 0.84 mm centers
    matching the C1525 assembly land pattern. Confirm the 0.8 mm row pitch
    and filled, capped vias with the assembler before production.
  - 16 regulator bias passives under the regulator blocks (two 4 × 2 banks).
  - 10 USB-host passives in a 5 × 2 grid under the host section.
  - 4 FIFO passives in a row under U33/U35.
  - `Q32` (AO4407A SO-8) under `J2` with the wide `EXT_5V_IN` / `EXT_5V_RAW`
    source and drain copper and `R372` gate pull-down beside it.
  - Thirteen `TPD2EUSB30DRTR` ESD arrays beside the right-edge `J21/J22` pins
    and the bottom-edge `J40/J41` pins, each tied to GND through a local via.
    `pmod[2]` and `pmod[6]` upstream branches were moved to `In2.Cu`/`In5.Cu`
    to keep the B.Cu header escape clear for these arrays and their stubs.
  - `FB1` near the 2V5 regulator bank.
- **Back silkscreen:** `roco` wordmark and `by Ronak` credit, plus concise
  bench references: J40 JTAG pinout/probe short note, J41 UART pinout/onboard
  short note, USB-C/EXT 5V power reminder, and the rail-test order. No
  RISC-V/part-number silkscreen on the back. Front and back silk are DRC-clean
  with no overlaps or solder-mask clipping.

The B.Cu passive grids avoid the U1 dog-bone via field and connector
through-holes. The four decorative back-side legend texts near U32/U33 were
moved to B.Fab to clear the new pads; reference designators are compacted and
hidden on the moved crystal/load-capacitor footprints. The `BGA_ESCAPE` rule
area tracks U1's new position (41.5–60.5 mm × 15.6–33.1 mm) and includes
In5.Cu for the 3W exemption.

- **USB pair routing:** The two 480 Mbps hub-to-FTDI links are single-layer
  coupled pairs with one via at each end of each net. UART
  (`UART_USB_D_N/P`) runs on In2.Cu between U30 pads 1/2 and U32 pads 7/8,
  using via-in-pad transitions on the U30 pads and a short tuning jog near
  U32 (0.16 mm routed skew). FIFO (`FIFO_USB_D_N/P`) runs on B.Cu between
  U30 pads 3/4 and U33 pads 6/7, threading the 0.80 mm C300–C301 gap at
  x ≈ 66.1 mm and carrying an outward tuning bump on FIFO_USB_D_N (0.19 mm
  routed skew). FIFO pads 3/4 escape on F.Cu to paired vias at x ≈ 65.2 mm
  left of U30. The upstream J1-to-U30 pair runs on In5.Cu. From the shared
  J1/U31 vias to U30 the tracks measure 64.27 mm (D+) and 64.38 mm (D−),
  excluding the equal via traversals and the reversible connector bridges.
  Rerouted around the new USB corridors: `HUB_RBIAS` on
  In2.Cu, `FIFO_ISO_OE_N` moved from B.Cu to In2.Cu, and `FIFO_VCCD`
  crossed on a short In5/In2 detour with two vias; the removed GND stitch
  via is replaced near (69.05, 19.05) mm. On the full-speed host, the
  `PHY_USB_D_N/P` traces from U20 to R201/R200 each measure 9.18 mm in
  the copper layers. Both traverse the stack once from front to back;
  the positive trace also changes from In2.Cu to In5.Cu.

- **USB-C protection:** U31 pads 1 and 2 share filled, capped vias with
  J1 A6 and B7 respectively. Pad 3 connects to GND through its own via.
  The B.Cu VBUS pour connects both sides of the connector in parallel with
  In5.Cu. Include the two additional J1 VBUS vias in the via-in-pad process.
  Confirm both faces of the shared data vias are planar before assembly.

- **Boot flash:** R154 (CCLK), R155 (MOSI) and R156 (MISO) sit on B.Cu
  beneath U11. Each signal via lands in pad 2 of its pull-up, eliminating
  the separate B.Cu branches. Include these three pads in the filled,
  capped via process. Eight GND vias provide nearby returns for flash
  signals changing layers.

- **SDRAM clock:** The 22 Ω series resistor R100 sits under U1. A 0.57 mm
  F.Cu escape connects U1 C13 to a through-via in R100 pad 1. Use the
  same filled, capped via process as the bypass capacitors. From pad 2,
  the clock runs on B.Cu and crosses to F.Cu once on its way to U10 pin 38.

## Fab and assembly notes

- The design target is the [JLC08161H-3313 stackup](https://jlcpcb.com/impedance)
  in the nominal 1.6 mm option (1.5736 mm calculated, ±10%): 1 oz outer
  copper, 0.5 oz inner copper, and finished dielectric separations of
  0.0994 / 0.100 / 0.3568 / 0.300 / 0.3568 / 0.100 / 0.0994 mm. The two
  outer signal layers use 3313 prepreg over solid GND. In2.Cu and In5.Cu sit
  on 0.100 mm cores against solid GND planes; In4.Cu and In6.Cu are solid GND
  planes added around the In5.Cu signal layer and the In3.Cu power pours.
  For a non-coplanar 90 Ω pair on L1 over L2, the
  [JLCPCB calculator](https://jlcpcb.com/pcb-impedance-calculator) returns
  5.34 mil (0.1356 mm) trace width at 6.00 mil (0.1524 mm) edge spacing;
  the FIFO pair uses this geometry on B.Cu. The inner UART and upstream
  traces use **0.115 mm** copper width. On the long parallel runs, UART
  on In2.Cu has 0.288 mm center spacing (0.173 mm gap); upstream on
  In5.Cu has 0.300 mm center spacing (0.185 mm gap).

  A 2D electrostatic estimate gives 89.7 Ω and 90.6 Ω respectively. It uses
  rectangular 15.2 µm copper, 100 µm of core (Dk 4.6) and 356.8 µm of
  prepreg (Dk 4.16) to ideal reference planes. The estimate uses odd-mode
  capacitance with and without dielectric, `Zdiff = 2/(c sqrt(C C_air))`.
  It excludes etch taper, nearby copper, vias, plane gaps and breakouts. Obtain
  separate 90 Ω differential calculations for L1/L8, L3 and L6 from the
  fabricator before ordering, including the actual gaps and finished copper.
  The board uses 0.30 mm diameter / 0.15 mm drill and 0.45 mm diameter /
  0.20 mm drill through-vias. [JLCPCB's multilayer capabilities](https://jlcpcb.com/capabilities/pcb-capabilities)
  list a 0.15 mm minimum via hole and 0.25 mm minimum via diameter, with a
  surcharge for 0.15 mm holes. Confirm the combination with the selected
  stackup. Specify resin fill, planarization and copper caps (IPC-4761 Type VII,
  POFV) for vias in SMT lands on either face, including ground returns.
- U1 BGA fanout is via-in-pad-free dog-bone: every connected ball has a short
  45° F.Cu stub to a through via on the adjacent interstitial grid site
  (0.30 mm stub for power/GND balls, 0.15 mm for signals).
- Four signal layers are available: F.Cu, In2.Cu, In5.Cu and B.Cu. In1.Cu,
  In4.Cu and In6.Cu are solid GND planes; In3.Cu carries the split +1V1 / +3V3
  pours (0.10 mm minimum pour thickness so the pours thread the BGA via field).
- Double-sided SMT is required for the back-side passives including 0402s and the
  SO-8 reverse-polarity MOSFET `Q32` (the board already needed back-side
  assembly for the decoupling bank). All back-side parts are non-connector,
  non-fine-pitch components.
- Connector overhangs and edge clearances are preserved: J1/J2 at the top edge,
  J20 USB-A overhanging the bottom edge, J21/J22 at the right edge, J40/J41 and
  rail test points along the bottom.
- In3 +1V1 pour extends under the U10 back-side bank so all bank +1V1 vias land
  on their rail pour.

## Mechanical and connector verification

### Fiducials, tooling holes and assembly rails

- **Global fiducials (`Fiducial_1mm_Mask2mm`):** 1 mm bare copper with a 2 mm
  solder-mask opening, at least 3.5 mm from the board edge (JLCPCB recommends
  ≥3.35 mm). Top: `FID1` (38.1, 4.9), `FID2` (13.9, 42.9), `FID3`
  (64.1, 46.4). Bottom: `FID4` (7.1, 3.6), `FID5` (98.4, 39.6), `FID6`
  (3.6, 53.6). Coordinates are mm from the board top-left origin. Board-only
  footprints are excluded from the BOM and CPL. Five existing front-silkscreen
  divider lines were split with 2.4 mm gaps around `FID1–FID3` and `TH1` so
  no silkscreen clips their mask openings; DRC is clean.
- **Tooling holes (`ToolingHole_1.152mm`):** two 1.152 mm non-plated holes with
  0.074 mm solder-mask margin at `TH1` (25.4, 11.1) and `TH2` (64.9, 49.9),
  in opposite quadrants roughly 56 mm apart. Their all-layer copper/footprint
  keepout circles are clear and zone fills are regenerated around them.
- **Standard PCBA rails:** the 102 × 60 mm board is below JLCPCB's 70 × 70 mm
  single-board minimum for double-sided Standard PCBA, so 5 mm process rails
  on two sides (or a panel) are required. Use the rails for panel handling and
  confirm any additional JLCPCB-added rail fiducials/tooling holes in the
  order preview; the on-board `FID1–FID6` and `TH1`/`TH2` remain the design
  references. Re-check the assembly preview after any panelization change.

### Mounting support and edge retention

- This revision has **no dedicated screw-down mounting holes**: the 102 × 60 mm
  outline is fully occupied by connectors on all four edges and dense component
  banks inboard, so no clear 5 mm+ standoff footprint exists without a board
  layout change. If screw mounting is required, add board ears/corner holes in
  a future revision rather than placing a hole through routing or a connector
  keepout.
- The current enclosure retention is designed around four insulating edge
  clips at the x-spans **[30, 34] mm** and **[64, 68] mm** on both the top and
  bottom edges, with clip jaws within 1.3 mm of the edge on both faces. DRC
  footprint bounds confirm these four rectangles remain clear of front and
  back components. Verify clip grip, board thickness and edge clearance on the
  physical assembly.
- Support the board from below during plug insertion/removal. Provide
  insulating enclosure bosses under the connector bodies rather than relying
  on the connector solder joints:
  - **J1 (USB-C):** body/overhang spans x 2.85–13.54 mm, y −1.92–7.08 mm,
    overhanging the top edge by 1.92 mm. The back side under J1 is free of SMT
    parts except `FID4` at (7.1, 3.6); keep any support boss clear of that
    fiducial and of the shell slots.
  - **J2 (5 V JST VH):** body spans x 13.88–22.93 mm, y 1.04–10.64 mm with the
    keyed cable plug entering from the top. `Q32`/`R372` sit on the back near
    this area; place a support boss on the clear strip near the top edge and
    provide cable/plug overmold clearance.
  - **J20 (USB-A):** body spans x 82.83–100.17 mm, y 48.02–63.98 mm and
    overhangs the bottom edge by 3.98 mm. The back side under J20 has no SMT
    parts; use two insulating bosses under the body, clear of the through-hole
    shell tabs, and leave clearance below the board for the plug overmold.
- **J21/J22 headers:** J21 is a 2×06 vertical male header wired to the
  Digilent Pmod pinout (pins 1–4/7–10 signals, 5/11 GND, 6/12 `EXP_3V3`);
  J22 is a custom 2×05 vertical header (pins 1–8 `gpio[0..7]`, pin 9 GND,
  pin 10 `EXP_3V3`). Both sit inside the right edge (x ≤ 101.04 mm) and mate
  vertically from the top. They are **not** right-angle female Pmod
  receptacles: use a cable/ribbon harness or a vertical mating connector, and
  verify cable housing clearance above the board. Do not direct-mate a
  right-angle Pmod module without checking mechanical interference.
- **J40/J41 headers:** vertical 2×06/1×04 headers at the bottom edge (y ≤
  58.67 mm); mating access is from the top. Silkscreen labels the pinout and
  the 11–12 / 3–4 shunt positions; verify probe/harness clearance above the
  board.

### Required physical fit checks (before production)

1. Verify J1 and J20 plug insertion/removal clearances and overmold envelopes
   against the enclosure front panel and support bosses; confirm no flex loads
   the connector solder joints.
2. Verify all four edge-clip jaw positions, retention force and clearance to
   front/back components at the physical board thickness.
3. Verify vertical mating clearance and pin orientation for J21/J22 and
   J40/J41 using the actual cable/harness; confirm J21 is used as a Pmod-pinout
   cable header, not a direct right-angle Pmod mate.
4. Confirm the assembly preview shows the six on-board fiducials and two
   tooling holes (or equivalent JLCPCB rail features for the required 5 mm
   process rails).

## SDRAM timing checks

U10 is the [W9825G6KH-6I](datasheets/W9825G6KH.pdf). Section 7.1 requires
200 µs with CKE and DQM high, precharge-all and eight auto-refresh commands.
`make -C soc test_sdram` checks the controller's startup masks, refresh count
and mode load. Check the pin levels separately during FPGA configuration,
before the controller drives them.

At 96 MHz, CL3, the controller samples each read beat one cycle after
the SDRAM launches it. From §9.5, `tAC` is at most 5 ns. The clock route
through R100 is about 23 mm including vias; DQ10 is about 43 mm. At an
assumed 7 ps/mm that leaves `10.417 − 5 − 0.462 ≈ 4.95 ns` for FPGA clock
output delay, input routing, setup, jitter and other uncertainty. This is a
budget, not measured slack. Check the placed design at both timing corners,
including the 1.5 ns write setup and 0.8 ns data hold requirements.

The controller schedules one refresh every 738 cycles at 96 MHz, or
62.976 ms for 8192 commands against the 64 ms requirement. A stalled AXI
write can still delay service. Verify worst-case stalls with the full system.

## Verification commands

The board is fully connected and passes the active project DRC and
schematic-parity checks, including custom return-path, USB intra-pair skew
(0.5 mm) and SDRAM length-matching rules. Before
fabrication, verify USB impedance against the production stackup, SDRAM
reference continuity, and core-rail voltage drop separately.

```sh
kicad-cli pcb drc --refill-zones --schematic-parity \
  --severity-all --all-track-errors --exit-code-violations --format json \
  -o pcb/build/drc.json pcb/roco_pcb.kicad_pcb
make -C pcb renders    # pcb/build/roco-top.png, roco-angle.png, roco-bottom.png
```

Placement/preview renders are in `pcb/build/` (`layout-preview-top.png` and
`layout-preview-bottom.png`); a back-side part index is written to
`pcb/build/back-parts.csv`.
