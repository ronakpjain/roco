# Power budget

Planning estimates, not measured consumption or guaranteed maximums. FPGA usage depends on the implemented design. Includes the full USB-A and expansion loads.

| Component / load | Supply | Estimated current |
|---|---:|---:|
| FPGA core | 1.1 V | 3,000 mA (regulator sizing case; operating current TBD) |
| FPGA auxiliary | 2.5 V | 100 mA |
| FPGA I/O banks | 3.3 V | 250 mA |
| SDRAM | 3.3 V | 180 mA |
| FT2232HL JTAG/UART bridge | 3.3 V | 200 mA |
| USB2512B hub | 3.3 V | 120 mA |
| SPI flash | 3.3 V | 30 mA |
| TUSB1106 USB host PHY | 3.3 V | 15 mA |
| 24 MHz oscillator | 3.3 V | 15 mA |
| FT2232H EEPROM | 3.3 V | 5 mA |
| LEDs | 3.3 V | 20 mA |
| Isolation, supervisors, buffers and pullups | 3.3 V | 30 mA |
| Expansion output, shared across headers | 3.3 V | 250 mA |
| FT232HL FIFO bridge and its EEPROM/local rails | 5.088 V | 200 mA |
| USB-A peripheral | 5.088 V | 500 mA |
| USB-A discharge resistor | 5.088 V | 6 mA |
| Always-on / input-control allowance | Raw 5 V input | 10 mA |

## Rail totals

| Supply | Total current | Power | Planned regulator |
|---|---:|---:|---|
| 1.1 V | 3,000 mA | 3.300 W | TPS62130 |
| 2.5 V | 100 mA | 0.250 W | TPS62130 |
| 3.3 V | 1,115 mA | 3.680 W | TPS63070 |
| 5.088 V | 706 mA | 3.592 W | TPS63070 |
| Raw 5 V control | 10 mA | 0.050 W | TPS7A1601 to ~2.98 V |
| **Total load power** | — | **10.872 W** | |

## Input current

Assume 5 V **at the connector**, 0.18 Ω in the main input path, 85% combined
converter efficiency and 10 mA drawn separately by the control circuit.
For regulated load `P`, solve `I × (5 − 0.18 × I) = P / 0.85` for the lower
current and add 0.010 A. Cable drop and startup transients are excluded.

| Case | Regulated load | Connector current |
| --- | ---: | ---: |
| 0.5 A FPGA core | 8.072 W | 2.06 A |
| 1.0 A FPGA core | 8.622 W | 2.21 A |
| 1.5 A FPGA core | 9.172 W | 2.37 A |
| 3.0 A FPGA core (regulator sizing case) | 10.822 W | 2.85 A |
| 3.0 A FPGA core case with 25% extra regulated load | 13.527 W | 3.68 A |

The schematic keeps USB-A VBUS and expansion power off on USB-C alone.
Removing those loads and the VBUS discharge resistor leaves 7.42 W
of regulated load in the 3 A core sizing case, or about 1.88 A at the
connector (2.41 A with 25% margin). The USB eFuse is programmed for a nominal
2.63 A limit. Lower USB-C advertisements leave the USB power path off.

Both peripheral power switches require the priority external 5 V input.
The full-load margin case reaches about 3.68 A, near the external eFuse's
nominal 3.66 A limit; validate the regulator temperatures, protection
tolerances, mux losses and harness voltage drop. The 500 mA USB-A and
250 mA expansion figures are load targets, not exact switch trip points.

With the other loads held as listed, a 3 A source leaves room for about
**1.41 A at the core with 25% regulated-load margin** under these assumptions.
The current cases above are sensitivity checks; they do not predict FPGA draw.

The In4 +1V1 pour between x = 14 and 48 mm has at least 6.6 mm of total
copper across each sampled slice (0.1 mm sampling on the filled board).
Integrating the reciprocal slice width gives 4.46 squares, down from 7.14
before widening the corridor. At 15.2 µm copper and 85 °C this gives a
**19 mV lower bound at 3 A** for that section alone. The estimate excludes
current crowding, feed and escape vias, and the rest of the rail; it is
not a full regulator-to-ball voltage-drop calculation.

## FPGA core evidence

- The [ECP5 datasheet](ECP5-ECP5-5G-Family-Data-Sheet-FPGA-DS-02012-v3.4.pdf),
  §3.10, gives **212 mA typical static** for the LFE5U-85F at 85 °C junction
  temperature, with a minimum-static-power bitstream, stopped clocks and
  tri-stated outputs. It lists 26 mA typical auxiliary and 0.5 mA typical
  per I/O bank under the same conditions. It does not specify 3 A for the core.
- The December 13 local nextpnr report used 48,534 of 83,640 combinational
  sites (58%), 13,716 registers (16%), 10 of 208 block RAMs, eight of 156 DSP
  multipliers and one PLL. The clock constraints were 48 MHz core and 96 MHz
  SDRAM. This reports resource use, without signal activity or rail current.
- The [ULX3S](https://github.com/ulx3s/ulx3s) supports the same 85F part
  with 1.5/2 A-class switching regulators. That is a board-design comparison;
  it does not establish the current for this SoC.

Keep the 3 A-class TPS62130 candidate for headroom. For a design-specific
number, import the routed Diamond NCD and TRACE report into
[Lattice Power Calculator](datasheets/ECP5-Power-Management.pdf), §5.
Use idle, dual-hart compute and sustained SDRAM traffic to set activity;
check worst-process, temperature and peak startup current separately.
Then measure the 1.1 V rail during startup and the same workloads at bring-up.
