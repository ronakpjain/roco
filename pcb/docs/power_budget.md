# Rev B power budget

Planning estimates, not measured consumption or guaranteed maximums. FPGA usage depends on the implemented design. Includes the full USB-A and expansion loads.

| Component / load | Supply | Estimated current |
|---|---:|---:|
| FPGA core | 1.1 V | 3,000 mA |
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
| Full planned load | 10.822 W | 2.85 A |
| 25% extra regulated load | 13.527 W | 3.68 A |

The margin case exceeds a 3 A USB-C advertisement. A nominal 4 A adapter
could supply that current, but the harness, protection settings, mux losses
and regulator temperatures still need checking. The 500 mA USB-A and
250 mA expansion figures are load targets, not exact switch trip points.

The 1.1 V core estimate grows from the previous 2.0 A single-core planning estimate to 3.0 A for the dual-core 85F at high utilization. Validate with the Lattice Power Calculator against the routed bitstream before finalizing the regulator margins; the TPS62130 1.1 V buck is rated 3 A.
