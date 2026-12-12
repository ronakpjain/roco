# roco_pcb

KiCad 10 hardware project for the **roco Rev B** board, targeting
[`roco_soc`](../soc/README.md) on a Lattice `LFE5U-85F-6BG381C` (CABGA381).

Status: early hardware design. Schematics and PCB layout are incomplete, and
parts, passive values, footprints, and configuration straps still need review
before fabrication or ordering.

Open [`roco_pcb.kicad_pro`](roco_pcb.kicad_pro) in KiCad 10. Project-local
`sym-lib-table` and `fp-lib-table` resolve against `libraries/`.

## Major components

| Subsystem | Parts | Notes |
| --- | --- | --- |
| FPGA and clock | `LFE5U-85F-6BG381C`, `ASV-24.000MHZ-LJ-T` | 24 MHz reference into ECP5 PLL (96 MHz SDRAM, 48 MHz core). |
| Memory | `IS42S16160J-7TLI`, `W25Q128JVSIQ` | 32 MiB x16 SDR SDRAM; 16 MiB SPI NOR flash (config + 1 MiB OS slot at `0x00f0_0000`). |
| Debug and FIFO | `USB4105-GF-A`, `USB2512B-AEZG`, `FT2232HL`, `FT232HL`, 2× `93LC56BT` | USB-C upstream split across JTAG/UART (`FT2232HL`) and synchronous FIFO (`FT232HL`), isolated with `SN74CB3Q3245PWR`. |
| USB host | `TUSB1106PWR`, `TPS2553DBVR`, `292303-1` | Full-speed 12 Mbit/s USB-A host port, 500 mA current limit. |
| Power | 2× `TPS259470ARPWR`, `TPS2121RUXR`, 2× `TPS62130RGTR`, 2× `TPS63070RNMR`, `TPS7A1601DGNR` | USB-C or optional external 5 V input; 1.1 V, 2.5 V, 3.3 V, and 5.088 V rails. |
| Controls and I/O | 4× `B3U-1000P`, `APT1608SGC`, Samtec headers, `TPS2553DBVR` | Reconfigure, reset, and two user buttons (user button 0 forces UART boot); JTAG, Pmod, GPIO, and UART headers (250 mA shared limit). |

## Power rails

Planning estimates from [power_budget.md](docs/power_budget.md) (including full
USB-A and expansion loads):

| Rail | Estimated current | Power | Regulator |
| --- | ---: | ---: | --- |
| 1.1 V (FPGA core) | 3,000 mA | 3.300 W | `TPS62130` (3 A rated — verify against routed bitstream) |
| 2.5 V (FPGA aux) | 100 mA | 0.250 W | `TPS62130` |
| 3.3 V (I/O, SDRAM, flash, debug, expansion) | 1,115 mA | 3.680 W | `TPS63070` |
| 5.088 V (FT232HL, USB-A) | 706 mA | 3.592 W | `TPS63070` |
| Raw 5 V (control allowance) | 10 mA | 0.050 W | `TPS7A1601` (~2.98 V) |

Total estimated load power is 10.872 W (~2.9 A at 5 V assuming 85% efficiency
and 0.18 Ω input-path resistance, or ~3.6 A with 25% margin).

## Open hardware items

- Finalize USB-C CC termination/current detection, input TVS/bulk capacitance,
  and source-qualification logic (`TPS3808` + glue logic).
- Confirm `TPS62130` inductor values, switching frequency, and 1.1 V current
  margin in Lattice Power Calculator against the routed 85F bitstream.
- Confirm `USB2512B` power-mode straps and bank-8 VCCIO / SPI flash pull-ups
  for `MASTER_SPI_PORT=DISABLE` runtime flash access.
- Verify footprints, passive values, and BOM quantities against the finished
  schematic before layout and ordering.

## Schematic sheets

| Sheet | Contents |
| --- | --- |
| `roco_pcb.kicad_sch` | Top-level hierarchical sheet |
| `power.kicad_sch` | Input protection, source mux, and regulators |
| `fpga.kicad_sch` | FPGA hierarchy top |
| `fpga_power.kicad_sch` | Core, auxiliary, and bank decoupling |
| `fpga_configuration.kicad_sch` | JTAG, SPI flash configuration, and mode straps |
| `fpga_bank0.kicad_sch` – `fpga_bank8.kicad_sch` | Per-bank I/O (banks 0–3, 6–8) |
| `memory.kicad_sch` | 32 MiB SDR SDRAM and 16 MiB SPI flash |
| `usb_debug.kicad_sch` | USB-C connector, hub, FT2232HL, and FT232HL |
| `usb_host.kicad_sch` | TUSB1106 PHY, USB-A port, and power switch |
| `debug_controls.kicad_sch` | Buttons, LEDs, and JTAG/UART debug headers |
| `expansion.kicad_sch` | Pmod/GPIO headers and expansion power limit |

## Layout and references

| Path | Contents |
| --- | --- |
| `libraries/` | Symbols (`roco.kicad_sym`, `power.kicad_sym`), footprints (`roco.pretty`), 3D models, and `generate_ecp5.py` |
| [Parts selection](docs/parts_selection.md) | Full BOM rationale and open TBDs |
| [Power budget](docs/power_budget.md) | Per-load current breakdown and 5 V input estimate |
| [Pin plan](docs/pin_plan.csv) | ECP5 ball assignments |
| [Reference documents](docs/README.md) | ECP5 datasheet and [datasheet sources](docs/datasheet_sources.csv) |
| [`soc/constraints/roco.lpf`](../soc/constraints/roco.lpf) | FPGA pin locations and clock constraints |
