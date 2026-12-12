# roco_pcb

KiCad 10 hardware design for the **roco Rev B** board — a Lattice ECP5 FPGA
carrier built to host [`roco_soc`](../soc/README.md) and
[`roco_os`](../os/README.md).

Early hardware design: schematics and PCB layout are incomplete. Exact
footprints, passive values, quantities, and bank-8 configuration straps still
need schematic and layout verification before fabrication or ordering.

## Board architecture

- **FPGA:** Lattice `LFE5U-85F-6BG381C` (ECP5, CABGA381) driven by a 24 MHz
  reference oscillator (`ASV-24.000MHZ-LJ-T`) feeding the SoC PLL (96 MHz SDRAM
  and 48 MHz core clocks).
- **Memory:** 32 MiB x16 SDR SDRAM (`IS42S16160J-7TLI`) and 16 MiB SPI NOR
  flash (`W25Q128JVSIQ`) shared between FPGA configuration and the reserved 1 MiB
  OS boot slot at `0x00f0_0000`.
- **Debug and host links:** Combined USB-C power/debug connector feeding a
  `USB2512B` hub to an `FT2232HL` (JTAG + USB-UART) and an `FT232HL` (dedicated
  synchronous FIFO link), plus a `TUSB1106` full-speed USB-A host port.
- **Power tree:** USB-C or optional external 5 V input through `TPS259470`
  protection and `TPS2121` power-muxing into regulated `1.1 V` (core), `2.5 V`
  (auxiliary), `3.3 V` (I/O and peripherals), and `5.088 V` (FIFO and USB-A)
  rails. Total planning load is ~10.87 W (~2.9 A at 5 V before margin).
- **Controls and expansion:** Reconfigure, reset, and two user buttons (user
  button 0 forces UART boot recovery), up to 10 status/user LEDs, and JTAG,
  Pmod, GPIO, and UART headers.

## Opening the project

Open [`roco_pcb.kicad_pro`](roco_pcb.kicad_pro) in KiCad 10. Project-local
symbol and footprint tables (`sym-lib-table`, `fp-lib-table`) resolve against
`libraries/`.

## Schematic sheets

| Sheet | Contents |
| --- | --- |
| `roco_pcb.kicad_sch` | Top-level hierarchical sheet |
| `power.kicad_sch` | Input protection, source selection, and voltage regulators |
| `fpga.kicad_sch` | FPGA top sheet |
| `fpga_power.kicad_sch` | Core, auxiliary, and bank supply decoupling |
| `fpga_configuration.kicad_sch` | JTAG, SPI configuration, and mode straps |
| `fpga_bank0.kicad_sch` – `fpga_bank8.kicad_sch` | Per-bank I/O connections (banks 0–3, 6–8) |
| `memory.kicad_sch` | 32 MiB SDR SDRAM and 16 MiB SPI flash |
| `usb_debug.kicad_sch` | USB-C upstream, USB2512B hub, FT2232HL, and FT232HL |
| `usb_host.kicad_sch` | TUSB1106 PHY, USB-A port, and 500 mA power switch |
| `debug_controls.kicad_sch` | Buttons, LEDs, and debug headers |
| `expansion.kicad_sch` | Pmod, GPIO, UART headers, and 250 mA power limit |

## Layout

| Path | Contents |
| --- | --- |
| `roco_pcb.kicad_pro`, `roco_pcb.kicad_pcb` | KiCad 10 project and board layout |
| `*.kicad_sch` | Hierarchical schematic sheets |
| `libraries/` | Project symbols (`roco.kicad_sym`, `power.kicad_sym`), footprints (`roco.pretty`), 3D models, and `generate_ecp5.py` |
| `docs/` | Parts selection, power budget, pin plan, and vendored datasheets |

## Documentation

| Topic | Reference |
| --- | --- |
| Component choices and open TBDs | [Parts selection](docs/parts_selection.md) |
| Rail currents and 5 V input budget | [Power budget](docs/power_budget.md) |
| FPGA pin assignments | [Pin plan](docs/pin_plan.csv) |
| ECP5 datasheet and part datasheets | [Reference documents](docs/README.md), [datasheet sources](docs/datasheet_sources.csv) |
| FPGA constraint file | [`soc/constraints/roco.lpf`](../soc/constraints/roco.lpf) |
