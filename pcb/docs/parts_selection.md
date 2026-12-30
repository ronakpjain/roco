# Parts selection

These are planning quantities. Use the [CAD catalog](../libraries/parts.csv)
to find symbols and land patterns. The external adapter, housing and crimp
contacts are harness items. Rows without a part number still need selection.

## Power

| Part | Qty | Purpose / short justification |
|---|---:|---|
| SHOU HAN TYPE-C16PIN | 1 | Combined USB-C power and USB 2.0 debug connector. |
| TI TPS259470ARPWR | 1 | U2: USB-C input, auto-retry, 2.69 A nominal (R8 1.24 kΩ). |
| TI TPS259470LRPWR | 1 | U6: external 5 V input, latch-off, 3.58 A nominal (R14 931 Ω). |
| TI TPS2121RUXR | 1 | Selects USB or optional external 5 V without backfeeding the sources. |
| TI TPS7A1601AQDGNRQ1 | 1 | Approximately 2.98 V always-on control supply. |
| BAT54C | 1 | Diode-OR for the low-current control supply. |
| TI TPS62130RGTR | 2 | Separate 1.1 V FPGA core and 2.5 V auxiliary bucks with soft start, set to 2.5 MHz. |
| TI TPS63070RNMR | 2 | Regulated 3.3 V and 4.98 V despite input-path voltage drop. |
| Bourns SRP4020TA-1R5M | 4 | 1.5 µH inductors for the bucks and buck-boost converters. |
| TI TPS3808G01DBVT | 2 | Startup and FPGA configuration reset supervision. |
| TI SN74LVC2G02DCUR / SN74LVC1G08DBVR | 1 / 4 | USB-C current decode, source qualification and power-switch enables. |
| TI TPD2E2U06DRLR | 1 | CC pin ESD protection. |
| TI TUSB320LIRWBR | 1 | USB-C sink attach and current detection. The USB power path enables at a 3 A advertisement. |
| Vishay SMBJ6.0CA-E3/52 | 2 | Bidirectional 600 W TVS clamps on USB-C VBUS (D3) and external 5 V input (D4); input bulk is covered by the 22 µF 1210 and 10 µF 0805 entries below. |
| Diodes Inc. DMP2022LSS-13 | 1 | P-channel reverse-polarity protection MOSFET in series with J2 (16 mΩ maximum at −4.5 V, 25 °C, SO-8; Q32, gate pulldown R372 100 kΩ). |
| JST B2P-VH(LF)(SN) | 1 optional | Keyed external 5 V connector; pin 1 is `EXT_5V_IN` (+5 V) and pin 2 is GND. |
| VHR-2N + SVH-21T-P1.1 contacts | 1 housing + 2 contacts, optional | Matching external-power harness using 18 AWG wire; pin 1 to +5 V, pin 2 to GND. |
| Mean Well GST25A05-P1J | 1 optional | External 5 V / 4 A adapter; requires a suitable harness. |

## FPGA and memory

| Part | Qty | Purpose / short justification |
|---|---:|---|
| Lattice LFE5U-85F-6BG381C | 1 | CABGA381 FPGA for the dual-hart design. Leave bank 2 balls K16 and K17 unused. |
| Winbond W25Q128JVSIM | 1 | 16 MiB SPI configuration/application flash. |
| Winbond W9825G6KH-6I | 1 | 32 MiB x16 SDR SDRAM. |
| SCTF SX7M24.000M20F30TNN | 1 | 24 MHz reference for FPGA PLL clocks. |
| TI SN74LVC125APWR | 1 | JTAG buffering and powered-domain isolation for source status. |

## USB debug and FIFO

| Part | Qty | Purpose / short justification |
|---|---:|---|
| Microchip USB2512B-AEZG-TR | 1 | Shares the upstream USB connection between two embedded FTDI bridges. Internal self-powered configuration with both ports strapped non-removable. |
| FTDI FT2232HL | 1 | JTAG programming plus USB-UART. |
| FTDI FT232HL | 1 | Dedicated synchronous FIFO link; uses regulated 4.98 V input. Keep local VCCD separate from board 3.3 V. |
| Microchip 93LC56BT-I/SN | 2 | FTDI configuration EEPROMs; compatible with FT232H's required EEPROM family. |
| TI SN74CB3Q3245PWR | 2 | FIFO signal isolation when either domain is unpowered. |
| JYJE 5TJ412000JYGBC | 2 | FTDI reference crystals. |
| HCI 0153M4-24.000F10DTLLL | 1 | Hub reference crystal. |
| TECH PUBLIC TPD2EUSB30DRTR | 1 | Low-capacitance upstream USB data ESD protection. |

## USB host

| Part | Qty | Purpose / short justification |
|---|---:|---|
| TI TUSB1106IPWRQ1 | 1 | External USB transceiver for full-speed 12 Mbit/s host operation. |
| TE Connectivity 292303-1 | 1 | Through-hole USB-A socket. |
| TI TPS2553DBVR | 1 | Host-port power limiting; 44.2 kΩ programming resistor for a 500 mA useful load. |
| TECH PUBLIC TPD2EUSB30DRTR | 1 | Host USB data ESD protection. |
| ChuangHui RV151M350E080R1Z00ZZ | 1 | 150 µF host-port output reservoir. |
| Vishay CRCW06031K00FKEA | 1 | 1 kΩ host-port output discharge resistor. |
| Vishay CRCW060315K0FKEA | 2 | 15 kΩ host data pulldowns. |

## Controls, expansion and passives

| Part | Qty | Purpose / short justification |
|---|---:|---|
| Omron B3U-1000P | 4 | Reconfigure, reset and two user buttons. |
| Kingbright APT1608SGC | Up to 10 | Status/user LEDs, approximately 2 mA each. |
| XFCN PZ254V-12-12P | 2 | JTAG recovery and Pmod headers. |
| Samtec TSW-105-07-G-D | 1 | GPIO header. |
| Samtec TSW-104-07-G-S | 1 | UART header. |
| TI TPS2553DBVR | 1 | Shared expansion power limiting; 88.7 kΩ programming resistor for a 250 mA useful load. |
| TECH PUBLIC TPD2EUSB30DRTR | 13 | Low-capacitance two-channel ESD clamps on J21/J22 Pmod/GPIO and J40/J41 JTAG/UART header signals (`U57–U69`, one pair of pins per array). |
| Keystone 5019 | As needed | Rail and ground test points. |
| Murata BLM18PG121SN1D | 1 | FPGA auxiliary supply filtering. |
| Murata GRM188R71C104KA01D | As needed | 100 nF bypass and buck soft-start capacitors. |
| Murata GRM188R61A105KA61D | As needed | 1 µF local bypass. |
| Murata GRM21BR61A106KE19L | As needed | 10 µF local bulk. |
| Samsung CL32A226KOJNNNE | As needed | 22 µF regulator/local reservoirs; check effective capacitance. |
| Yageo CC0603JRNPO9BN160 | 6 | Initial 16 pF crystal load capacitors; tune on hardware. |
| Yageo RT0603 series | 10 | 0.1% feedback dividers for U53–U56 and reset divider for U52. |
| Yageo RC0603 series | 4 | 1% input current limits R8/R14, mux priority R18 and supervisor R22. |
| Vishay CRCW0603 series | As needed | General pulls, LED resistors and series terminations. |

## Sourcing and stock

The canonical stock snapshot is [lcsc_stock_notes.csv](lcsc_stock_notes.csv)
(LCSC lookup 2026-12-25). Two lines are constrained:

- **U1 `LFE5U-85F-6BG381C` / `C1551697`** — LCSC stock **0**; no pin-compatible,
  in-stock ECP5 45F/85F variant was found. Keep the exact part and source or
  consign it separately.
- **U20 `TUSB1106IPWRQ1` / `C2671848`** — LCSC stock **3** pieces; a five-board
  order needs replenishment, consignment or fewer boards.

Re-verify stock before ordering. [JLCPCB assembly](jlcpcb_assembly.md) covers
the reproducible release package (`make -C pcb release`) and its order notes.

Datasheets and provenance: [datasheet_sources.csv](datasheet_sources.csv). Exact footprints, values and quantities need checking against the completed schematic before ordering.
