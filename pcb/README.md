# roco Rev B · KiCad 10

Rev B targets the [dual-hart RISC-V SoC](../soc/README.md) on a Lattice
`LFE5U-85F-6BG381C` (CABGA381). **Schematic capture is in progress.**
The board file is empty. There is no orderable BOM or fabrication package.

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

| Sheet under [roco_pcb](roco_pcb.kicad_sch) | In the project today | Intended scope |
| --- | --- | --- |
| [Power](power.kicad_sch) | Partial USB-C input, CC controller and eFuse circuit | Source selection, protection, supervision and regulators |
| [FPGA](fpga.kicad_sch) | U1 split across nine child sheets | Bank wiring, configuration, JTAG and power |
| [Memory](memory.kicad_sch) | Empty | 32 MiB x16 SDR SDRAM and 16 MiB SPI NOR |
| [USB debug](usb_debug.kicad_sch) | Empty | USB2512B hub, FT2232HL JTAG/UART and FT232HL FIFO |
| [USB host](usb_host.kicad_sch) | Empty | TUSB1106 full-speed PHY, USB-A and switched VBUS |
| [Debug controls](debug_controls.kicad_sch) | Empty | Reconfigure, reset, user buttons, LEDs and recovery headers |
| [Expansion](expansion.kicad_sch) | Empty | Pmod, GPIO and shared switched 3.3 V |

The FPGA children are [power and ground](fpga_power.kicad_sch),
[configuration and JTAG](fpga_configuration.kicad_sch), and banks
[0](fpga_bank0.kicad_sch), [1](fpga_bank1.kicad_sch), [2](fpga_bank2.kicad_sch),
[3](fpga_bank3.kicad_sch), [6](fpga_bank6.kicad_sch), [7](fpga_bank7.kicad_sch)
and [8](fpga_bank8.kicad_sch).

## Before layout

- Resolve the [input and core current margins](docs/power_budget.md).
  Define which loads can start for each USB-C current advertisement and
  how external power takes priority.
- Review the [parts list](docs/parts_selection.md), USB hub straps, flash
  pull-ups and [bank assignments](docs/README.md#fpga-interfaces).
  Check each footprint against the exact order code.
- J1 currently uses a 14-contact symbol. The `USB4105-GF-A` has **16**
  contacts, including SBU1 and SBU2. Use the catalog entry when revising
  the power sheet and check both CC pins and all shield tabs.
- Compare the cached U1 units and eFuse with the libraries before updating them.
  KiCad 10.0.8 reports symbol mismatches, unconnected pins and undriven
  inputs and supplies. DRC reports a missing board outline.
- Agree on the fabricator's stackup, BGA escape limits, USB impedance and
  power copper requirements before setting routing rules. The KiCad defaults
  are not manufacturing specifications.

See the [hardware reference index](docs/README.md) for source PDFs, pin
ownership, boot behavior and library maintenance.
