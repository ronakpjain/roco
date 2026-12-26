# roco PCB · KiCad 10

The schematic targets the [dual-hart RISC-V SoC](../soc/README.md) on a Lattice
`LFE5U-85F-6BG381C` (CABGA381). The board is a routed 102 × 60 mm eight-layer
design with 338 component footprints plus six fiducials and two tooling holes
(346 total, 97 on the back), four signal layers with solid GND references and
clean front/back silkscreen. See the [PCB layout notes](docs/layout.md)
for the floorplan, BGA fanout, stackup and fabrication details; hardware
validation is pending.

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
followed by a failing ERC pass; run `make -C pcb erc` or `make -C pcb drc`
directly as well. `release` gates on `check` and `drc`. If `kicad-cli` is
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

## Design rules

`roco_pcb.kicad_pro` sets 0.10 mm minimum clearance and track width, 0.15 mm
Default signal geometry and clearance, 0.18 mm hole clearance, 0.20 mm
hole-to-hole and 0.30 mm copper-to-edge. Netclasses add Power (1.0 mm tracks),
PowerControl (0.25 mm feedback/soft-start/enable), Switch (0.65 mm converter
switching nodes), USB_Diff (90 Ω target, [layer-specific widths](docs/layout.md))
and SDRAM (50 Ω
target, 0.15 mm). High-current 5 V rails and buck switching nodes are routed
as multi-layer copper pours with added via arrays; DRC rules require any
track on those rails to be at least 0.8–1.2 mm wide.
`roco_pcb.kicad_dru` sets 0.30 mm spacing from high-speed tracks to
other tracks and vias, 0.23 mm minimum track width for Power/Switch nets and
0.19 mm for PowerControl, per-rail 5 V width rules, solid-GND return-path
checks for every high-speed layer, 0.5 mm USB intra-pair skew and SDRAM
length-matching envelopes. The 3W rule exempts differential partners and
items in the `BGA_ESCAPE` rule area. The board uses 0.30 mm / 0.15 mm drill
and 0.45 mm / 0.20 mm drill through-vias. U1 uses 45° F.Cu dog-bone stubs to
interstitial through-vias. Ground returns include via-in-pad connections.
The stackup has four signal layers (F.Cu, In2.Cu, In5.Cu, B.Cu), solid GND
planes on In1.Cu, In4.Cu and In6.Cu, and split +1V1/+3V3 pours on In3.Cu.
Silkscreen overlap and over-mask checks are enabled with 0.10 mm minimum
clearance.

## Schematic and layout audit

- **Checked:** ERC, local libraries, FPGA pin ownership and schematic-to-board
  parity. The floorplan generator, `libraries/generate_board.py`, writes
  `build/floorplan.kicad_pcb` separately from the routed project board.
- **USB:** The USB2512B `VBUS_DET` uses the datasheet's two 100 kΩ resistors
  on upstream VBUS. `CFG_SEL[1:0]` is strapped to `00`, which selects
  self-powered, individual port-power switching mode per the
  [USB2512B datasheet](docs/datasheets/USB251xB.pdf), Table 5-1.
  `PRTPWR1`/`PRTPWR2` drive the active-low FTDI bridge resets
  (`UART_BRIDGE_RESET_N`/`FIFO_BRIDGE_RESET_N`) with `R307`/`R308` pulldowns;
  the datasheet specifies that `PRTPWR` is negated by `RESET_N` and USB bus
  reset and asserted after hardware configuration when the host enables port
  power. The bridges are downstream devices on those ports, so they stay in
  reset until the hub and ports are configured and reset with a hub bus reset;
  verify enumeration and reset timing on hardware. Resolve the descriptor and
  power behavior when USB-C is the only source; program the versioned
  [FTDI EEPROM images](docs/ftdi_eeprom.md). J1 and J20
  have nearby ESD clamps (U31 and U21); the links are routed connector
  → clamp → receiver with short ground returns. J1 and U30 are about 61 mm
  apart by footprint origin; the upstream pair stays on In5.Cu across the
  top over continuous GND (0.33 mm skew). The hub-to-UART/FIFO links are
  coupled single-layer routes on In2.Cu and B.Cu with one via per net at
  each end (0.16/0.19 mm skew); FIFO_VCCD bridges the new B.Cu corridor on
  a short In5/In2 detour.
- **Memory and FPGA:** Plan the 96 MHz SDRAM route and the BGA escape before
  committing the remaining passive locations. The FPGA bypass ring is a
  placement start; reassign positions based on each rail's balls and verify
  loop inductance and nearby ground vias, especially for the core rail.
  ECP5 JTAG/configuration terminations and CFG straps are corrected in the
  schematic; `WRITEN` (T3) has no external pull-up because that BGA ball is
  boxed in by existing escape routing and the ECP5 provides an internal weak
  pull-up during configuration. Verify deterministic SPI reset behavior on
  hardware if the boot flow depends on it.
- **Power:** Prioritize input and output capacitor loops on U53–U56 before
  routing signals. Validate [core current, regulator headroom and source
  switchover](docs/power_budget.md). The 25% extra load case draws 3.72 A
  at 5 V, above U6's nominal 3.58 A limit. After a latched fault, clear the
  fault and cycle J2 power.
- **Fabrication and mechanics:** In1.Cu, In4.Cu and In6.Cu are solid ground
  references around the four signal layers. In3.Cu carries the 1.1 V core and
  3.3 V distribution pours. **Require resin-filled, planarized and copper-capped
  vias (POFV, IPC-4761 Type VII) in SMT lands on both sides.** Tenting alone
  is insufficient. Confirm both drill sizes with CAM before ordering. Six 1 mm/2 mm
  fiducials (`FID1–FID3` top, `FID4–FID6` bottom) and two 1.152 mm NPTH
  tooling holes (`TH1`, `TH2`) are board-only features excluded from the
  BOM/CPL. Standard PCBA requires 5 mm process rails/panelization because the
  60 mm board width is below the 70 mm single-board minimum. The dense
  102 × 60 mm outline has no screw-down mounting holes; enclosure retention
  uses the verified four-edge-clip zones plus insulating connector support
  bosses under J1/J2/J20. Verify [parts and footprints](docs/parts_selection.md)
  against exact order codes and complete the physical connector/plug fit check
  in [layout notes](docs/layout.md#mechanical-and-connector-verification).

See the [hardware reference index](docs/README.md) for source PDFs, pin
ownership, boot behavior and library maintenance.
