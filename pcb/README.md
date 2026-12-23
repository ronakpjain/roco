# roco PCB · KiCad 10

The schematic targets the [dual-hart RISC-V SoC](../soc/README.md) on a Lattice
`LFE5U-85F-6BG381C` (CABGA381). The board file is empty; layout and hardware
validation are pending.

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
   make -C pcb check     # Python 3: hierarchy, local assets, pins, PDF hashes
   make -C pcb previews  # KiCad CLI: render library symbols and local footprints
   make -C pcb reports   # KiCad CLI: write build/erc.rpt and build/drc.rpt
   ```

`reports` allows outstanding violations. Run `make -C pcb erc` and
`make -C pcb drc` separately to fail on violations. If `kicad-cli` is outside
`PATH`, pass `KICAD_CLI=/path/to/kicad-cli`. The project also directs
schematic plots and BOM exports to `pcb/build/`.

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
| [Debug and user controls](debug_controls.kicad_sch) | Reference clock, pushbuttons, LEDs and headers |
| [Expansion](expansion.kicad_sch) | Pmod, GPIO and shared switched 3.3 V |

The FPGA children are [power and ground](fpga_power.kicad_sch),
[configuration and JTAG](fpga_configuration.kicad_sch), and banks
[0](fpga_bank0.kicad_sch), [1](fpga_bank1.kicad_sch), [2](fpga_bank2.kicad_sch),
[3](fpga_bank3.kicad_sch), [6](fpga_bank6.kicad_sch), [7](fpga_bank7.kicad_sch)
and [8](fpga_bank8.kicad_sch).

The [USB debug and programming](usb_debug.kicad_sch) sheet contains the
USB 2.0 hub and FT2232H JTAG/UART bridge. Its
[FIFO child sheet](usb_debug_fifo.kicad_sch) contains the FT232H FIFO
bridge, EEPROM, bus switches and isolation control.

The power sheet covers the [USB-C sink, eFuses, source mux and supervisors](power.kicad_sch)
and has one child for the [point-of-load regulators](power_regulators.kicad_sch)
(1.1 V and 2.5 V bucks, 3.3 V and 5.088 V buck-boosts).
The FPGA power sheet includes a child for all
[FPGA rail bypass capacitors](fpga_bypass.kicad_sch).

## Power and debug connections

- J1 can power the board when the Type-C source advertises 3 A at 5 V.
  J2 is the priority external 5 V input. Host VBUS and expansion power also
  require the external input and their respective FPGA enable signals.
- Fit a shunt on J41 pins 3–4 to connect the onboard FTDI transmit signal to
  the FPGA UART receive pin. Short J40 pins 11–12 before driving JTAG from an
  external probe; those pins disable the onboard JTAG drivers.
- The schematic brings the FIFO, USB host and expansion signals to the FPGA.
  Those interfaces are [reserved in the current RTL](docs/README.md#fpga-interfaces).

## Design rules

`roco_pcb.kicad_pro` sets 0.10 mm minimum clearance and track width, 0.15 mm
Default signal geometry and clearance, 0.45/0.20 mm vias with a 0.10 mm
annular ring, 0.18 mm hole clearance, 0.20 mm hole-to-hole and 0.30 mm
copper-to-edge. Netclasses add Power (1.0 mm tracks, 0.80/0.40 mm vias),
USB_Diff (90 ohm, 0.15/0.15 mm) and SDRAM (50 ohm single-ended, 0.15 mm).
High-speed 3W track spacing is in `roco_pcb.kicad_dru` so fine-pitch pads
use the 0.15 mm netclass clearance. Silkscreen overlap and over-copper checks
are ignored while the floorplan keeps origin-placed reference/value text;
the only remaining DRC items are the unrouted connections.

## Before layout

- Validate [core current, regulator headroom and source switchover](docs/power_budget.md).
- Review upstream USB power-mode behavior and FTDI EEPROM programming.
  Verify the [parts list](docs/parts_selection.md) and footprints against the
  exact order codes before purchasing parts.
- Agree on the fabricator's stackup, BGA escape limits, USB impedance and
  power copper requirements before release. The configured rules are layout
  defaults, not manufacturing signoff.

See the [hardware reference index](docs/README.md) for source PDFs, pin
ownership, boot behavior and library maintenance.
