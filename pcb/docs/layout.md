# roco PCB layout

The board is a **75 × 75 mm** eight-layer placement with 3.5 mm rounded
corners, built around the Lattice ECP5 `LFE5U-85F-6BG381C` (U1, CABGA381,
0.8 mm pitch). **All routing, vias and copper pours were removed for this
placement revision.** The schematic, footprint assignments and netlist are
unchanged; routings below are targets for the next routing pass, not existing
copper.

| Layer | Intended use |
| --- | --- |
| F.Cu | front components, BGA dog-bone fanout (In1 GND reference) |
| In1.Cu | solid GND reference |
| In2.Cu | signal routing (In1 GND reference) |
| In3.Cu | split +1V1 / +3V3 power pours |
| In4.Cu | solid GND reference |
| In5.Cu | signal routing (In6 GND reference) |
| In6.Cu | solid GND reference |
| B.Cu | back passives and signal routing (In6 GND reference) |

## Placement

The placement is front-loaded with local back-side decoupling and deliberately
clears the principal routing channels:

- **Front (151 footprints + FID1–FID3 + TH1/TH2 = 156 total):** power entry
  and the four regulators remain on the left; U10 SDRAM above U1, U11 flash,
  debug switches/LEDs and Y1 stay in the centre. `U1` is shifted 2 mm down
  (centre y = 26.35 mm) to open the SDRAM gap and expose a complete FPGA frame
  top edge above the package. `U30` hub and the
  `U40`/`U36`/`U37` buffers remain on the right. The six 100 nF bypass
  capacitors `C305–C308`/`C448`/`C452` form a 2 × 3 aligned bank under `U30`
  and above `U40`. `U32` (FT2232HL) is rotated 180° in the lower front band and
  `U33` (FT232HL) is shifted 1 mm right (centre x = 42.3 mm), so their USB pins
  face the open inter-bridge channel and the right-hand routing corridor;
  `C202` is shifted 1.3 mm right with the USB-A connector group. `U20`
  (TUSB1106) is rotated 180° so its `PHY_USB_D_P/N` pins face inward toward
  `R200`/`R201` and `U21`; `C221` sits above `U23` at (71.75, 44.85) mm.
- **Back (187 footprints + FID4–FID6 = 190 total):** 162 small passives
  (`106 C`, `51 R`, `5 FB`), `U34`/`U35` EEPROMs, `U24`/`U25` output switches,
  `U21`/`U22`, the 15 TPD2EUSB30 ESD arrays (`U31`, `U21`, `U57–U69`),
  crystals `Y2`–`Y4` and the local decoupling are on the back. The back-side
  passives are packed in aligned rows/columns next to their pin groups: the
  lower-band rows use 1.8 mm row pitch, the FPGA rim has a right-hand column
  at x = 57.25 mm, and U24/U25 support parts flank the column at x = 38.60 and
  46.80 mm. The eight J21/J22 ESD arrays remain in one aligned row at
  y = 67.48 mm.
- **Crystals and USB access:** `Y2` (24 MHz hub crystal) is at (68.0, 2.5) mm
  on the back, directly under the U30 oscillator pins; `C300` (XI) and `C301`
  (XO) sit at its pads and `C302`/`C303`/`C304` sit by `HUB_CRFILT`,
  `HUB_PLLFILT` and `HUB_RESET_N`. `Y3` (12 MHz, U32) is at (34.01, 70.25) mm,
  centred on the rotated U32 XI/XO pins, with `C320`/`C321` at the crystal
  pads. `Y4` (12 MHz, U33) is at (38.14, 65.0) mm, centred on the U33 XI/XO
  pins, with `C350`/`C351` at its pads. U32 and U33 USB pins face each other
  across the open inter-bridge channel; U30's downstream USB pins exit into the
  clean x 60.5–65.1 mm right-side corridor, and U20's PHY pins face the host
  series resistors/ESD (`R200`/`R201`, `U21`, `J20`).
- **Decoupling locality:** `C200`/`C201` sit directly behind U20 at 0.7/0.9 mm
  from its +3V3 pins; U24/U25 support capacitors are 2.8–3.2 mm from their
  pins; U34/U35 each have a local 100 nF bypass (`C141` at 1.9 mm, `C360` at
  3.9 mm). On the FPGA side, 30 of 50 rail capacitors are within 2 mm of a
  matching power ball and 32 within 3 mm; the remaining 10 µF parts form the
  outer ring. All 13 U32 rail/load capacitors are within 4.0 mm. U33's 100 nF
  and crystal capacitors are within 4.7 mm, `C362` (10 µF) sits directly under
  the U33 bottom edge at pin 24, and only the `C364` 10 µF bulk part is at
  7.4 mm because the `C202`/`U22` host-power group occupies the space beside
  U33.
- **Connector access:** J1 and J2 overhang the top edge as before. J20
  overhangs the bottom-right edge. J21/J22 are horizontal at the bottom-left,
  with PMOD/GPIO frames. J40/J41 and the rail test points keep their original
  lower-centre positions and access.
- **Silkscreen:** every functional frame is closed. On the front, the
  power-input/power-path divider is complete with a clean notch around `U3`;
  the left-block right edge steps around the `R142`/`R143` pad bank; curved
  arcs clear `FID1`, `FID2` and `FID3`; the top-left corner follows the board
  radius and notches around `J1`; and the FPGA, SDRAM, button/LED, J40/J41 and
  right-column frames share closed walls. The right column splits USB HUB,
  JTAG BUF, FIFO BUS and USB HOST; the bottom band has complete PMOD, GPIO,
  JTAG/UART, USB FIFO and USB HOST frames (bottom edge at y = 74.50 mm, with
  the `J20`-overhang frame closed under the connector and rounded at the
  board corner). `J20`'s long duplicate side silk lines were trimmed where
  they crossed the frame. The back keeps the
  legend panel at x 7.3–35.8, y 15.3–36.2 mm (J40/J41 pinouts, shunt notes and
  rail test order), the wordmark panel at x 62.8–74.2, y 39.3–47.7 mm (`roco`
  and `by Ronak`) and the `EXP PWR` label beside the back-side U24/U25 column.
- **3D models:** all 338 component footprints resolve a valid STEP model;
  only the six fiducials and two tooling holes are board-only features without
  a component body. Retrieved local models and their SHA-256 hashes, source
  URLs, and alignment transforms are pinned in
  [sources/3dmodels.csv](../libraries/sources/3dmodels.csv): LCSC/EasyEDA models
  for `B2P-VH`, `Keystone_5019`, `RGT0016C`, `RNM0015A`, `RUX0012A`,
  `TE_292303-1` and `SOT-9X3`; the Antmicro `L_Bourns-SRP4020TA` model
  converted to STEP for `SRP4020TA`; KiCad 10 5032-4P ABM3B and 7050-4P ASV
  package models for the crystals/oscillator; and the pre-existing
  Lattice/TI vendor STEPs. Standard footprints use the KiCad 10 3D library.

## Routing targets

The stackup and impedance rules are unchanged: 90 Ω USB pairs (0.1356 mm outer,
0.115 mm inner geometry), 50 Ω SDRAM, solid GND reference planes on In1/In4/In6
under F.Cu/In2/In5/B.Cu, and length matching before fabrication. Every net now
has an explicit voltage/current rating class and high-speed marking; see
[net ratings and routing rules](net_rules.md) and the schematic
*Net ratings and routing rules* sheet. The active custom DRC rules enforce:

- rating clearance (0.15 mm process floor across the 6 V/4 V/2.8 V/1.3 V
  ceiling) and minimum track widths by current tier: 4 A 2.00 mm, 3 A 1.50 mm,
  2 A 1.00 mm, 1 A 0.80 mm, 0.5 A 0.50 mm, 0.1 A 0.15–0.25 mm, GND plane
  fallback 0.50 mm;
- 0.30 mm 3W clearance between high-speed tracks/vias and other nets, plus
  exact USB impedance widths (0.115 mm on In2/In5, 0.1356 mm on F.Cu/B.Cu) and
  USB pair skew (0.5 mm) / uncoupled fanout (5 mm);
- a high-speed **max two vias per net** budget (endpoint layer changes only);
- route-length ceilings: USB 115 mm, SDRAM 55 mm, oscillator 50 mm, clock
  80 mm, FIFO 110 mm, SPI 70 mm; SDRAM keeps 52 mm DQ / 31 mm
  address-control skew envelopes.

Route USB pairs first through the cleared right-side corridor and inter-bridge
channel, keep local decoupling vias at their pins, and route high-current power
paths as copper pours. The previous routing was deliberately removed rather
than salvaged, so re-run the complete USB, SDRAM, crystal, power and rule
verification after routing.

## Mechanical and connector verification

- **Fiducials:** six 1 mm copper / 2 mm mask `FID1–FID6`. Top: `FID1`
  (38.1, 4.9), `FID2` (13.9, 42.9), `FID3` (64.1, 46.4). Bottom: `FID4`
  (7.1, 3.6), `FID5` (70.7, 58.5), `FID6` (3.6, 53.6).
- **Tooling holes:** `TH1` (25.4, 11.1) and `TH2` (64.9, 49.9) remain
  1.152 mm NPTH holes.
- **Assembly size:** 75 × 75 mm meets JLCPCB Standard PCBA's 70 × 70 mm
  minimum without process rails. Connector overhangs still require care in
  the order preview; confirm fiducials, tooling holes and any panel rails.
- **Mounting:** no screw-down mounting holes exist. The old 102 × 60 mm
  enclosure clips and bosses no longer apply to the 75 × 75 outline; redesign
  the supports for the new connector positions and verify plug insertion,
  overhangs and mating clearance physically.
- **Headers:** J21/J22 are horizontal headers in the lower-left band; J40/J41
  are vertical headers near the lower centre. Confirm harness/housing
  clearance above the board and orientation before production.

## Verification state

Placement DRC with the active project and custom rules reports **0 violations**
(clearance, courtyard, edge, hole, silkscreen and custom rating/high-speed
rules), 0 schematic-parity issues, and 499 unconnected-pad items (expected
because routing is not started). ERC reports 0 errors/warnings. `make -C pcb
check` validates that all 432 board nets have rating-class patterns (99 marked
high-speed), that the custom rule set is active, and that the 15 local STEP
models match their pinned manifest hashes/transforms. Do not generate an order
package until routing is complete and the routing/DRC checks pass.
