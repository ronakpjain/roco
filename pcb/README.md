# roco PCB · KiCad 10

The schematic targets the [dual-hart RISC-V SoC](../soc/README.md) on a Lattice
`LFE5U-85F-6BG381C` (CABGA381). The board is currently a **75 × 75 mm**
eight-layer placement with 338 component footprints (151 active front, 187
active back) plus six fiducials and two tooling holes (346 total; 156 front and
190 back footprints including mechanical items). All tracks, vias and copper
pours were removed for a clean placement revision; routing and release
validation remain pending. Every board net also has explicit maximum-voltage/
current and high-speed net classes/rules, documented on the
[net ratings sheet](net_ratings.kicad_sch) and in
[net rules](docs/net_rules.md). See the [PCB layout notes](docs/layout.md) for
the floorplan, back-side usage, silkscreen removal and mechanical notes.

## Open and check the project

1. Install KiCad 10 with its standard symbol, footprint and 3D libraries. On first
   launch, use the default global library tables (`Connector`, `Device` and
   `power` are already in use).
2. Open [roco_pcb.kicad_pro](roco_pcb.kicad_pro) in the project manager.
   Open the root schematic from there to preserve the sheet hierarchy.
   The [local libraries](docs/README.md#cad-libraries) resolve through
   `${KIPRJMOD}`. No downloads or symbol generation are needed.
3. From the repository root, run:

   ```sh
   make -C pcb check     # Python checks + KiCad CLI ERC
   make -C pcb previews  # KiCad CLI: render library symbols and local footprints
   make -C pcb renders   # KiCad CLI: assembled top, angled and underside PNGs
   make -C pcb reports   # KiCad CLI: write build/erc.rpt and build/drc.rpt
   make -C pcb release   # check + DRC + JLCPCB Gerber/BOM/CPL/order package
   ```

`reports` allows outstanding violations. `check` runs the Python checks
followed by ERC and routing checks; `release` gates on `check` and `drc`.
With routing intentionally removed from this placement snapshot, routing
checks and `release` will fail until the board is routed; ERC and placement
checks remain valid. `make -C pcb erc` or `make -C pcb drc` can be run directly. If `kicad-cli` is
outside `PATH`, pass
`KICAD_CLI=/path/to/kicad-cli`. The project also directs schematic plots and
BOM exports to `pcb/build/`. See
[JLCPCB assembly](docs/jlcpcb_assembly.md) for the generated package and
tracked sourcing caveats.

## Find a part

Search `roco_parts` by part number in the symbol chooser. The FPGA is in
`roco`; the input eFuse, CC controller and control LDO are in `roco_power`.
All three libraries have footprint assignments. The [catalog](libraries/parts.csv)
lists the symbol source, footprint and datasheet for each entry. See
[library maintenance](libraries/README.md) for the three passive templates,
STEP model locations and how to regenerate the assets.

## Sheet map

| Sheet under [roco_pcb](roco_pcb.kicad_sch) | Scope |
| --- | --- |
| [Power entry and rails](power.kicad_sch) | USB-C sink and 3 A qualification; child sheets cover input protection, source selection, supervision and regulators |
| [ECP5 FPGA](fpga.kicad_sch) | U1 bank wiring, configuration, JTAG and power |
| [Boot and main memory](memory.kicad_sch) | 32 MiB x16 SDR SDRAM and 16 MiB SPI NOR |
| [USB debug and programming](usb_debug.kicad_sch) | USB2512B hub, FT2232HL JTAG/UART and FT232HL FIFO |
| [USB full-speed host](usb_host.kicad_sch) | TUSB1106 PHY, USB-A and switched VBUS |
| [Debug and user controls](debug_controls.kicad_sch) | Reference clock, pushbuttons, LEDs, JTAG/UART headers and header ESD |
| [Expansion](expansion.kicad_sch) | Pmod, GPIO, header ESD and shared switched 3.3 V |
| [Net ratings and routing rules](net_ratings.kicad_sch) | Reference sheet listing every net's maximum voltage/current, rating/functional net classes, high-speed marking and active DRC rule summary |

The [FPGA sheet](fpga.kicad_sch) contains configuration, JTAG and banks
0, 1, 2, 3, 6, 7 and 8. Its [power and ground](fpga_power.kicad_sch) child
contains the rail and ground units.

The [USB debug and programming](usb_debug.kicad_sch) sheet contains the
USB 2.0 hub and FT2232H JTAG/UART bridge. Its
[FIFO child sheet](usb_debug_fifo.kicad_sch) contains the FT232H FIFO
bridge, EEPROM, bus switches and isolation control.

The power sheet covers the [USB-C sink, eFuses, source mux and supervisors](power.kicad_sch)
and has one child for the [point-of-load regulators](power_regulators.kicad_sch)
(1.1 V and 2.5 V bucks, 3.3 V and 4.98 V buck-boosts).
The FPGA power sheet includes a child for all
[FPGA rail bypass capacitors](fpga_bypass.kicad_sch).

## Power and debug connections

- J1 can power the board when the Type-C source advertises 3 A at 5 V.
  J2 is the priority external 5 V input, protected against reverse polarity
  by P-channel MOSFET Q32 in series with pin 1 (`EXT_5V_IN` to
  `EXT_5V_RAW`); the keyed JST VH harness must still use pin 1 = +5 V and
  pin 2 = GND. Host VBUS and expansion power also require the external input
  and their respective FPGA enable signals.
- Fit a shunt on J41 pins 3–4 to connect the onboard FTDI transmit signal to
  the FPGA UART receive pin. Short J40 pins 11–12 before driving JTAG from an
  external probe; those pins disable the onboard JTAG drivers.
- Thirteen `TPD2EUSB30DRTR` two-channel low-capacitance ESD arrays (`U57–U69`,
  SOT-9X3 on the back) clamp every J21/J22 Pmod/GPIO signal and every J40/J41
  JTAG/UART signal to GND, one pair of header pins per array. They are placed
  beside the connector pins and protect against cable and handling ESD. They
  do **not** provide galvanic isolation or block back-powering.
- **Header power-off requirement:** J21/J22 are 3.3 V-only expansion headers
  powered from `EXP_3V3`, which is off on USB-C alone. External modules and
  cables must be unpowered, high-impedance, or otherwise prevented from
  driving any header signal while `EXP_3V3` is off; the FPGA firmware must hold
  bank 3 Pmod/GPIO pins high-impedance while `EXP_3V3` is disabled. Do not
  attach a self-powered module that drives header I/O without adding external
  isolation. J40/J41 are likewise not hot-plug isolated: connect a common-ground
  3.3 V probe and avoid driving JTAG/UART pins into an unpowered board.
- The schematic brings the FIFO, USB host and expansion signals to the FPGA.
  Those interfaces are [reserved in the current RTL](docs/README.md#fpga-interfaces).

## Design rules and placement status

The base board rules remain 0.10 mm minimum clearance/width, 0.15 mm Default
signal clearance, 0.18 mm hole clearance and 0.30 mm copper-to-edge. Every one
of the 432 board nets is now assigned a voltage/current **rating class** by
exact netclass pattern (`244` real nets plus `188` single-pin unconnected nets
in `NC_0V_0A`), and **99 high-speed nets** additionally carry the `HighSpeed`
class (orange in the schematic; functional classes `USB_Diff`, `SDRAM`,
`Oscillator`, `Clock`, `HS_FIFO`, `HS_SPI`). See
[net ratings and routing rules](docs/net_rules.md) and the schematic reference
sheet for the per-net table.

- **Voltage/current rating rules:** 6 V/4 A, 3 A, 2 A, 1 A, 0.1 A tiers for
  5 V/input/control; 4 V/2 A, 0.5 A, 0.1 A for 3.3 V logic and filtered rails;
  2.8 V/3 A for 2.5 V; 1.3 V/3 A for 1.1 V; `GND_0V_4A` for ground. DRC
  enforces a 0.15 mm process clearance floor and minimum track widths by
  current tier: 4 A 2.00 mm, 3 A 1.50 mm, 2 A 1.00 mm, 1 A 0.80 mm, 0.5 A
  0.50 mm, 0.1 A 0.15 mm (`V6_I0A1` 0.25 mm, GND fallback 0.50 mm), with
  PowerControl 0.19 mm. These thicknesses are for any remaining tracks; the
  high-current paths are intended as copper pours.
- **High-speed enforcement:** `HighSpeed` nets get 0.30 mm 3W track/via
  clearance, exact USB widths (0.115 mm In2/In5, 0.1356 mm outer), 0.5 mm USB
  intra-pair skew and 5 mm uncoupled-fanout limits, SDRAM DQ/address skew
  envelopes, a **max 2 vias per net** budget for minimal layer changes, and
  route-length ceilings (USB 115 mm, SDRAM 55 mm, oscillator 50 mm, clock
  80 mm, FIFO 110 mm, SPI 70 mm). The stackup keeps solid In1/In4/In6 GND
  references under signal layers; KiCad 10.0 does not implement the newer
  `return_path` custom constraint, so the reference-layer requirement remains a
  documented stackup/routing rule. No tracks, vias or zones exist on the
  current board.
- **Placement:** 75 × 75 mm rounded outline; 151 active footprints front and
  187 back. Power entry/regulators remain front-left; U10 SDRAM and U1 FPGA
  stay central, with U1 moved 2 mm down (centre y = 26.35 mm) to open the
  SDRAM gap and expose a complete FPGA frame top edge; U30 hub and U40/U36/U37
  buffers stay right. U32 is rotated 180° and U33 shifted right in the lower
  front band so their USB pins face the inter-bridge channel; U20 is rotated
  180° so its PHY pins face `R200`/`R201`/`U21`. Crystals Y2/Y3/Y4 sit on the
  back at their oscillator pins with load caps at the crystal pads; local
  decoupling is packed around power pins (30/50 U1 rail caps within 2 mm, 32
  within 3 mm; all 13 U32 within 4.0 mm; U33 100 nF/crystal within 4.7 mm,
  with only the 10 µF `C364` bulk part at 7.4 mm beside the host-power group).
  Front/back courtyard, edge, hole and rating/high-speed rule DRC is clean.
- **Silkscreen:** removed from both sides of the board. No front/back
  graphics, frames, labels or footprint silk outlines remain; footprint
  reference/value fields were moved to the Fab layers. Both footprint versions
  are kept: with-silkscreen originals in `libraries/roco.pretty` and
  `libraries/silk/`, and silkless copies in `libraries/silkless/` (selected by
  `fp-lib-table`; the with-silk copies are exposed as `roco_silk` and
  `<library>_silk`). All checks stay active: `check.py` verifies board and
  silkless libraries are silk-free and both footprint versions match, while
  `lib_footprint_mismatch` stays enabled with DRC clean.
- **3D models:** every component footprint resolves a valid STEP model; the
  six fiducials and two tooling holes are board-only features with no
  component body. The 15 local models have pinned sources, SHA-256 hashes and
  alignment transforms in [the model manifest](libraries/sources/3dmodels.csv):
  LCSC/EasyEDA models for the local connectors, ICs and ESD array; the
  converted Antmicro `SRP4020TA` inductor; KiCad 10 ABM3B/ASV package models
  for the crystals and oscillator; and retained Lattice/TI vendor models.
  Standard footprints use the KiCad 10 3D library.
- **Passive alignment:** relocated back passives are packed in aligned local
  rows/columns around their ICs (1.8 mm lower-band row pitch; U1 right column
  x = 57.25 mm; U24/U25 flanking columns x = 38.60/46.80 mm); the J21/J22 ESD
  arrays form an aligned row on the back at y = 67.48 mm.
- **Expected placement DRC result:** 0 violations with active project/custom
  rules, 0 schematic-parity issues, 0 ERC errors/warnings, and 499
  unconnected-pad items because routing is absent. `make -C pcb check`
  validates net-rating coverage and rule presence.
- **Fabrication:** 8 layers, 1.6 mm, JLC08161H-3313 target stackup; specify
  filled, planarized, copper-capped vias (IPC-4761 Type VII) for SMT lands.
  The 75 × 75 mm square meets the 70 × 70 mm Standard PCBA minimum without
  process rails. Do not fabricate this unrouted snapshot; complete routing and
  rerun all checks first.

See the [layout notes](docs/layout.md) and [net rules](docs/net_rules.md) for
placement and electrical-rule details, and the
[parts list](docs/parts_selection.md) for exact order codes and connector
mechanical checks.
