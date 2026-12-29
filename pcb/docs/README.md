# Hardware references

[KiCad project](../README.md) · [Parts and quantities](parts_selection.md) ·
[JLCPCB release package](jlcpcb_assembly.md) ·
[Power calculations](power_budget.md) · [Net rules](net_rules.md) · [Pin plan](pin_plan.csv) ·
[FTDI EEPROM images](ftdi_eeprom.md) · [PDF inventory](datasheet_sources.csv)

## FPGA interfaces

The [pin plan](pin_plan.csv) records board intent. Directions are relative to
the FPGA. The [LPF](../../soc/constraints/roco.lpf) assigns the ports used by
[roco_top](../../soc/rtl/roco_top.sv). A reserved ball is not an implemented
interface.

| Status | Count | Signals |
| --- | ---: | --- |
| LPF locations | 54 | SDRAM, 24 MHz clock, application reset, buttons, LEDs, UART and SPI data/control |
| Reserved for later integration | 42 | FT232H FIFO, USB host PHY and power controls, source status, Pmod and GPIO |
| Dedicated pins | 11 | CCLK, PROGRAMN, INITN, DONE, CFG[2:0] and JTAG |

Keep K16 and K17 unused. Check changes against the
[Lattice CABGA381 column](../libraries/sources/ECP5U-85-pinout.csv)
([document 50487](https://www.latticesemi.com/view_document?document_id=50487)).
When adding a reserved interface, update the RTL, LPF and reserved list in
[check.py](../check.py) together. The check compares ball, bank, function and
dual function, not electrical compatibility or timing.

| Bank | Board connection | Review point |
| --- | --- | --- |
| 0, 1 | W9825G6KH data (also bank 7), masks, address and control | 96 MHz SDRAM clock and timing relative to the 48 MHz core |
| 2 | FT232HL synchronous FIFO (also bank 3) | Separate 60 MHz clock domain; account for bus-switch delay and unpowered states |
| 3 | Pmod, GPIO and FIFO TXE#, RD#, WR# | 3.3 V only; keep expansion pins high impedance while expansion power is off; external modules must not back-power the header (TVS clamps are not isolation) |
| 6 | UART, USB PHY and power requests/status | FT2232HL channel B; qualify host and expansion enables in hardware |
| 7 | Clock, reset, two buttons, four LEDs and SDRAM DQ bits 0, 2, 12, 14, 15 | 24 MHz input on A4; active-low reset and buttons |
| 8 | SPI flash and configuration | Confirm VCCIO, mode straps and pull-ups through configuration and handoff |
| 40 | Dedicated JTAG pins in the vendor CSV | Check recovery header and bridge drive isolation |

The FPGA configuration starts at the beginning of the W25Q128. The
[SoC boot path](../../soc/README.md) uses the final 1 MiB at byte offset
`0x00f0_0000`. The LPF disables the master SPI port after configuration;
fabric access to the dedicated CCLK pin uses `USRMCLK`. Hold user button 0
while releasing application reset to bypass flash and boot over UART.

### Flash part revision and QE bit

The selected W25Q128JVSIM (`M` suffix) has **QE = 0 (programmable)** in
status register 2 from the factory, whereas the earlier `W25Q128JVSIQ`
(`Q` suffix) has **QE = 1 (fixed)**. Their device IDs also differ: the
`Q` suffix returns `4018h` and the `M` suffix returns `7018h` for the `9Fh`
JEDEC ID (both `17h` device byte for `90h`/`ABh`/`92h`/`94h`, Winbond
manufacturer ID `EFh`). The board keeps `WP#` and `HOLD#` pulled high and the
current bitstream flow uses single-SPI fast-read (`ecppack --spimode
fast-read`), so the part boots without changing the status register. If the
bitstream or boot software is changed to Dual/Quad SPI, first write the
non-volatile QE bit (bit 1 of status register 2) and account for the `7018h`
ID, then re-test configuration. See [W25Q128JV](datasheets/W25Q128JV.pdf),
ordering information (§11) and status-register description (§7.1.4).

## CAD libraries

Use the [part catalog](../libraries/parts.csv) for exact KiCad assignments
and the [library guide](../libraries/README.md) for package drawings,
symbol sources and regeneration. The project [symbol](../sym-lib-table) and
[footprint](../fp-lib-table) tables use `${KIPRJMOD}`. Footprints keep their silkscreen (local `libraries/roco.pretty/` plus the KiCad 10 standard libraries), alongside labelled board-level silkscreen frames on `F.SilkS` and the unframed signature on `B.SilkS`. Local
3D-model sources, hashes and alignment transforms are listed in
[3dmodels.csv](../libraries/sources/3dmodels.csv).

## Datasheets

The [inventory](datasheet_sources.csv) gives the local path, download URL,
manufacturer URL, source type and SHA-256 for each PDF. Some files are
mirrors or cover earlier candidates. Use the parts list for selection status
and the manufacturer's current package drawing for footprint review.

| Topic | Local references |
| --- | --- |
| FPGA | [Family data sheet v3.4](ECP5-ECP5-5G-Family-Data-Sheet-FPGA-DS-02012-v3.4.pdf), [hardware checklist](datasheets/ECP5-Hardware-Checklist.pdf), [power](datasheets/ECP5-Power-Management.pdf), [sysCONFIG](datasheets/ECP5-sysCONFIG.pdf), [sysCLOCK](datasheets/ECP5-sysCLOCK.pdf) |
| Memory | [SDRAM](datasheets/W9825G6KH.pdf), [flash](datasheets/W25Q128JV.pdf) |
| Input | [CC controller](datasheets/TUSB320LI.pdf), [eFuse](datasheets/TPS25947.pdf), [source mux](datasheets/TPS2121.pdf) |
| Rails | [Buck](datasheets/TPS62130.pdf), [buck-boost](datasheets/TPS63070.pdf), [control LDO](datasheets/TPS7A16.pdf), [output switches](datasheets/TPS2553.pdf) |
| USB | [Hub](datasheets/USB251xB.pdf), [JTAG/UART](datasheets/FT2232H.pdf), [FIFO](datasheets/FT232H.pdf), [host PHY](datasheets/TUSB1106.pdf) |
| Connectors | [USB-C](datasheets/TYPE-C16PIN.pdf), [USB-A](datasheets/TE-292303.pdf), [external power](datasheets/JST-VH.pdf), [headers](datasheets/Samtec-TSW.pdf), [2×6 header](datasheets/XFCN-PZ254V.pdf) |
