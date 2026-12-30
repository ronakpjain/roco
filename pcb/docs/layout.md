# PCB layout, stackup and impedance notes

This document describes the 8-layer `roco_pcb.kicad_pcb` physical design:
board geometry, stackup, impedance targets, functional floorplan, power/ground
distribution, routing rules, silkscreen, and mechanical checks.

## Board geometry and stackup

- **Outline:** 75.0 × 75.0 mm square with 4.5 mm rounded corners (`Edge.Cuts`;
  full-board inner planes pulled back 0.40 mm with 4.1 mm corner radii).
  Auxiliary origin at lower-left `(0, 75)` mm.
- **Thickness and stackup:** 1.6 mm nominal, JLCPCB **JLC08161H-3313**
  (1 oz outer copper, 0.5 oz inner copper, 3313 prepreg):

| Layer | Role | Reference / contents |
| --- | --- | --- |
| `F.Cu` | Signal + local high-current pours | Outer-ring BGA escapes, local 5 V / switch pours, USB outer fanout |
| `In1.Cu` | Solid `GND` reference plane | Unbroken ground return for `F.Cu` and `In2.Cu` |
| `In2.Cu` | High-speed / general signal | Horizontal-preferred inner routing (SDRAM, FIFO, clocks, USB) |
| `In3.Cu` | Split power plane | `+3V3` background plane with `+1V1`, `+2V5`, `SYS_5V`, `+5V_HOST`, `FIFO_VCCD`, `EXP_3V3` islands |
| `In4.Cu` | Solid `GND` reference plane | Shielding between `In3.Cu` power and `In5.Cu` signal |
| `In5.Cu` | High-speed / general signal | Vertical-preferred inner routing (SDRAM, FIFO, USB, SPI) |
| `In6.Cu` | Solid `GND` reference plane | Unbroken ground return for `In5.Cu` and `B.Cu` |
| `B.Cu` | Signal + local bypass/power pours | Back-side passives, ESD arrays, local decoupling, low-speed/BGA escapes |

- **Via process:** 0.15 mm drill / 0.30 mm pad through-vias with **POFV**
  (IPC-4761 Type VII resin-filled and copper-capped via-in-pad) on both faces,
  used for 0.80 mm CABGA381 (`U1`) escape and QFN/regulator thermal and rail
  stitching.

## Impedance and marked-net routing rules

Every board net carries an explicit voltage/current rating class and, where
applicable, a functional and `HighSpeed` class defined by
[`scripts/net_rules.py`](../scripts/net_rules.py), shown on
[`net_ratings.kicad_sch`](../net_ratings.kicad_sch), and enforced by
[`roco_pcb.kicad_dru`](../roco_pcb.kicad_dru) and
[`scripts/check_routing.py`](../scripts/check_routing.py):

- **USB 2.0 90 Ω differential pairs (5 pairs, 10 nets):**
  - Outer (`F.Cu`/`B.Cu`): exact **0.1356 mm** track width, coupled gap.
  - Inner (`In2.Cu`/`In5.Cu`): exact **0.115 mm** track width, coupled gap.
  - Intra-pair skew <= 0.5 mm, uncoupled fanout <= 5.0 mm, max length <= 115 mm,
    <= 2 vias per net.
- **High-speed 3W isolation (99 `HighSpeed` nets):**
  - >= 0.30 mm track-to-track and track-to-via clearance (excluding intra-pair
    USB coupling).
  - <= 2 vias per high-speed net (at most one layer excursion).
  - Length ceilings: USB <= 115 mm, SDRAM <= 55 mm, Oscillator <= 50 mm,
    Clock <= 80 mm, HS_FIFO <= 110 mm, HS_SPI <= 70 mm.
  - SDRAM skew envelopes: DQ/DQM <= 52 mm, address/control <= 31 mm.
- **Power and rating widths:**
  - High-current rails (`>= 1 A`) and switch nodes (`BUCK0/1_SW`, `BB0/1_L1/L2`)
    are implemented with multi-layer copper pours and via arrays rather than
    narrow tracks.
  - Track width minimums match each rating class (2.00 / 1.50 / 1.00 / 0.80 /
    0.50 / 0.25 / 0.15 mm) and `PowerControl` >= 0.19 mm (0.25 mm nominal).

## Floorplan and double-sided placement

The board holds **346 footprints** (**338** schematic components + **6**
fiducials `FID1–FID6` + **2** 1.152 mm NPTH tooling holes `TH1`, `TH2`):
**82 front** (77 components + 3 fiducials + 2 tooling holes) and **264 back**
(261 components + 3 fiducials). `R143`, `R145`, `R146` and `R151` occupy
the top-side space below `U40`; `R205` sits beside the USB host labels.

- **West edge (power entry & USB host):** `J2` external 5 V JST VH `(5.2, 8.8)`,
  `J1` USB-C `(2.6, 22.8)` (front shell overhanging the west board edge by
  1.13 mm) with `U2`/`D1` ESD and input protection/mux (`U3`, `U5`, `U6`, `U7`,
  `Q32` on back), switching regulators (`U50–U54`, `L1–L4`) in the
  northwest/west corridor, and `J20` USB-A host `(10.6, 63.0)` (front opening
  overhanging the west board edge by 2.45 mm) with `U20` PHY `(18.8, 47.6)`
  and `U21` ESD in the southwest.
- **Center (FPGA & memory):** `U1` ECP5 CABGA381 `(38.5, 29.0)` at 0° rotation
  (A1 upper-left), with `U10` 32 MiB SDR SDRAM `(38.5, 10.0)` directly north
  facing Bank 0/1 and `U11` 16 MiB SPI NOR `(32.0, 44.0)` directly south.
  FPGA bypass capacitors sit directly beneath `U1` on `B.Cu`.
- **East & southeast (USB debug, FIFO & expansion):** `U30` USB2512B hub
  `(42.2, 44.2)`, `U32` FT2232HL JTAG/UART `(51.5, 55.2)`, `U33` FT232HL FIFO
  `(65.2, 27.5)` with `U36`/`U37` bus switches between `U1` and `U33`, and
  `J21` Pmod `(68.5, 42.2)` / `J22` GPIO `(68.5, 59.8)` along the east edge
  with `U57–U64` ESD arrays on the back.
- **South & northeast (debug headers & controls):** `J40` JTAG `(29.0, 71.2)`
  and `J41` UART `(48.0, 71.2)` along the south edge with `U65–U69` ESD arrays
  on the back; `SW1`/`SW2` pushbuttons `(54.5, 11.2)` / `(60.2, 11.2)` and
  status LEDs in the northeast.

## Silkscreen

- **Front (`F.SilkS`):** Clipped rounded-corner block frames (0.9–1.0 mm
  inner radii, outer corners concentric with the 4.5 mm board outline) grouping
  `POWER`, `REG`, `USB HOST`, `SDRAM`, `ECP5`, `CONTROLS`, `USB FIFO`,
  `SPI / HUB / FT2232H`, `EXPANSION` (`PMOD` / `GPIO`), and `JTAG` / `UART`,
  while retaining all 346 footprint silkscreen outlines and pin-1 markers.
  - **LED labels (`D20–D26`):** `L0`, `L1`, `L2`, `L3` (user LEDs) separated by
    a divider tick from `3V3`, `5V`, `DONE` (status LEDs).
  - **Header & control legends:** `J2` (`+5V`, `GND`), `SW1–SW4` (`PROG`, `RST`,
    `B0`, `B1`), test points (`1V1`, `3V3`, `GND`), `J21` Pmod (`0/1/G/3/2/G`
    and `4/5/+/7/6/+`), `J22` GPIO (`0/2/4/6/G` and `1/3/5/7/+`, `+=3V3`),
    `J40` JTAG (`G/G/G/G/IN/3V` and `CK/MS/DI/DO/PG/OE`), and `J41` UART
    (`GND`, `TX`, `RX`, `FTX`).
- **Back (`B.SilkS`):** Unframed board signature (`roco` / `By Ronak`) in open
  space, mirrored PMOD, GPIO, JTAG and UART pin legends, and retained
  footprint silkscreen.

## Mechanical and connector verification

- **Edge overhangs & mating clearances:** Side-entry west-edge connectors
  overhang the board edge cleanly for enclosure/cable access (`J1` USB-C
  overhangs 1.13 mm; `J20` USB-A overhangs 2.45 mm); vertical headers `J2`
  (JST VH), `J21`/`J22` (east edge), and `J40`/`J41` (south edge) have
  unobstructed plug access and full silkscreen pin legends.
- **Fiducials & tooling holes:** Three 1 mm/2 mm copper fiducials on top
  (`FID1–FID3`) and three on bottom (`FID4–FID6`) near board corners; two
  1.152 mm NPTH tooling holes (`TH1`, `TH2`) in opposite corners, excluded
  from BOM and CPL.
- **Courtyard & mask checks:** Verified via `make -C pcb drc` with
  `--refill-zones --schematic-parity --severity-all --all-track-errors` and
  visual inspection of `make -C pcb renders` (`roco-top.png`, `roco-bottom.png`,
  `roco-angle.png`).

## Final verified metrics

Verified with `make -C pcb drc`, `make -C pcb routing`,
`make -C pcb route-inventory`, `make -C pcb check`, and `make -C pcb release`:

- **DRC & ERC:** `0` DRC violations, `0` unconnected items, `0` schematic parity
  issues, `0` ERC violations.
- **Routing totals:** **244** real nets, **4,423** track segments, **1,491**
  vias, **5,478.1 mm** total routed track length.
- **High-speed groups (99 nets, all <= 2 vias, all passing `check_routing.py`):**
  - `usb` (10 nets): `16.66..52.26 mm` (max 2 vias, intra-pair skew <= 0.5 mm)
  - `sdram` (40 nets): `5.33..49.04 mm` (max 2 vias, DQ/DQM <= 52 mm, Addr/Ctrl <= 31 mm)
  - `osc` (7 nets): `2.53..8.26 mm` (max 2 vias)
  - `clock` (3 nets): `7.35..16.26 mm` (max 2 vias)
  - `fifo` (28 nets): `4.29..26.92 mm` (max 2 vias)
  - `spi` (5 nets): `13.98..65.97 mm` (max 2 vias)
  - `other` (6 nets): `24.20..70.27 mm` (max 2 vias)
- **JLCPCB release package:** 81 BOM lines / 338 placed designators (skipping
  `FID1–FID6`, `TH1`, `TH2`), 8-layer Gerber + drill archive in
  `pcb/build/jlcpcb/`.
