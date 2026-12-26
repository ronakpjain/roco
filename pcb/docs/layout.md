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

The placement is deliberately front-light and back-dense for routing access:

- **Front (144 footprints):** power entry and the four regulators stay on the
  left; U10 SDRAM above U1, U11 flash, debug switches/LEDs and Y1 stay in the
  centre. `U30` hub and the `U40`/`U36`/`U37` buffers remain on the right.
  `U32` (FT2232HL) and `U33` (FT232HL) are front-side in the lower band so their
  USB upstream pairs can route through the cleared right-hand back corridor.
- **Back (194 footprints):** all 169 small passives, `U34`/`U35` EEPROMs,
  `U24`/`U25` output switches, `U21`/`U22`, the 13 header ESD arrays (plus
  U31/U21), crystals `Y3`/`Y4`, and regulator/FPGA local decoupling are on the
  back. The 98 relocated back passives share one horizontal grid at
  x = 2.4 + 3.65·i mm, y = 1.75 + 2.2·j mm, all at 0° orientation, forming
  aligned rows and columns around their ICs. The eight J21/J22 ESD arrays sit
  in one aligned row at y = 67.48 mm. Decoupling for the front ICs sits directly
  behind or beside the corresponding pins. This leaves front routing channels
  free.
- **Connector access:** J1 and J2 overhang the top edge as before. J20
  overhangs the bottom-right edge. J21/J22 are horizontal at the bottom-left,
  with PMOD/GPIO frames. J40/J41 and the rail test points keep their original
  lower-centre positions and access.
- **Silkscreen:** retained functional frames and labels cover power, boot
  flash, SDRAM, FPGA, debug controls, headers and regulators. The right column
  has USB HUB, JTAG BUF/FIFO BUS and USB HOST frames; the lower band has PMOD,
  GPIO, JTAG/UART, USB FIFO and USB HOST frames. The back has a clean legend
  panel at x 7.3–35.8, y 15.3–36.2 mm (J40/J41 pinouts, shunt notes and rail
  test order), a wordmark panel at x 62.8–74.2, y 39.3–47.7 mm (`roco` and
  `by Ronak`), and the `EXP PWR` label between the back-side U24/U25 switches.

## Routing targets

The project rules and stackup are unchanged from the prior routing pass:
90 Ω target for USB pairs (0.1356 mm outer, 0.115 mm inner geometry), solid
GND returns on In1/In4/In6, and length matching before fabrication. Route USB
pairs first through the cleared right-side back corridor; keep U32/U33
decoupling vias local, and keep the high-current power loops short on the
front. The previous routing was deliberately removed rather than salvaged, so
re-run the complete USB, SDRAM and power verification after routing.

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

Placement DRC with the active project rules reports **0 clearance, courtyard,
edge, hole or silkscreen violations**, 0 schematic-parity issues and 499
unconnected-pad items (expected because routing is not started). Do not
generate an order package until routing is complete and the routing/DRC
checks pass.
