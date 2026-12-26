# roco PCB · KiCad 10

The schematic targets the [dual-hart RISC-V SoC](../soc/README.md) on a Lattice
`LFE5U-85F-6BG381C` (CABGA381). The board is currently a **75 × 75 mm**
eight-layer placement with 338 component footprints plus six fiducials and two
tooling holes (346 total, 194 on the back). All tracks, vias and copper pours
were removed for a clean placement revision; routing and release validation
remain pending. See the [PCB layout notes](docs/layout.md) for the new
floorplan, back-side usage, silkscreen frames and mechanical notes.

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

The project rules remain configured for the re-route: 0.10 mm minimum
clearance and track width, 0.15 mm Default signal clearance, 0.18 mm hole
clearance, 0.30 mm copper-to-edge, USB_Diff 90 Ω geometry, SDRAM 50 Ω geometry
and solid-GND return-path rules on F.Cu/In2.Cu/In5.Cu/B.Cu. No tracks, vias or
zones exist on the current board.

- **Placement:** 75 × 75 mm rounded outline; 144 footprints on the front and
  194 on the back. Power entry/regulators remain front-left; U10 SDRAM and U1
  FPGA stay central; U30 hub and U40/U36/U37 buffers stay right. U32/U33 sit
  in the lower front band, while their local decoupling and EEPROMs are on the
  back. Front/back courtyard, edge, hole and silkscreen DRC is clean.
- **Silkscreen:** clean functional frames and labels are redrawn on the front
  and back. The back legend panel (x 7.3–35.8, y 15.3–36.2 mm) carries the
  J40/J41 and rail-test notes; a wordmark panel (x 62.8–74.2, y 39.3–47.7 mm)
  carries `roco` and `by Ronak`; `EXP PWR` labels the back-side U24/U25 column.
- **Passive alignment:** the 98 relocated back passives share one horizontal
  grid (center pitch 3.65 × 2.2 mm) and 0° orientation; the J21/J22 ESD arrays
  form an aligned row on the back.
- **Expected placement DRC result:** 0 spacing/hole/edge/silkscreen errors,
  0 schematic parity issues, and 499 unconnected-pad items because routing is
  absent.
- **Fabrication:** 8 layers, 1.6 mm, JLC08161H-3313 target stackup; specify
  filled, planarized, copper-capped vias (IPC-4761 Type VII) for SMT lands.
  The 75 × 75 mm square meets the 70 × 70 mm Standard PCBA minimum without
  process rails. Do not fabricate this unrouted snapshot; complete routing and
  rerun all checks first.

See the [layout notes](docs/layout.md) for placement details and the
[parts list](docs/parts_selection.md) for exact order codes and connector
mechanical checks.
