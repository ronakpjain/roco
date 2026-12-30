# Power budget

Planning estimates, not measured consumption or guaranteed maximums. FPGA usage depends on the implemented design. Includes the full USB-A and expansion loads.

| Component / load | Supply | Estimated current |
|---|---:|---:|
| FPGA core | 1.1 V | `Icore` (see routed estimate below) |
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
| FT232HL FIFO bridge and its EEPROM/local rails | 4.98 V | 200 mA |
| USB-A peripheral | 4.98 V | 500 mA |
| USB-A discharge resistor | 4.98 V | 6 mA |
| Always-on / input-control allowance | Raw 5 V input | 10 mA |

## Rail totals

| Supply | Total current | Power | Planned regulator |
|---|---:|---:|---|
| 1.1136 V | `Icore` (A) | `1.1136 × Icore` W | TPS62130 (3 A rating) |
| 2.480 V | 100 mA | 0.248 W | TPS62130 |
| 3.328 V | 1,115 mA | 3.711 W | TPS63070 |
| 4.984 V | 706 mA | 3.519 W | TPS63070 |
| Raw 5 V control | 10 mA | 0.050 W | TPS7A1601 to ~2.98 V |
| **Total load power** | — | **7.527 + 1.1136 × Icore W** | |

## Routed estimate

The December 13 `soc/build/roco.config` contains 244,874 `arc:` destinations
on horizontal and vertical wires. Counting lengths 00/01 as one tile,
02 as two and 06 as six gives 61,012 + 2 × 133,935 + 6 × 49,927 =
628,444 tile spans. As a scale check, the generic
[VTR 40 nm model](https://github.com/verilog-to-routing/vtr-verilog-to-routing/blob/master/vtr_flow/arch/timing/k6_frac_N10_mem32K_40nm.xml)
uses 22.5 fF per tile and 4 fF per switch output. That gives 15.12 nF.
These are proxy values; ECP5 capacitance and tile dimensions differ.

Using the dominant 48 MHz clock and Lattice's suggested 15–25% activity
for this utilization (Power Management §5), `I = C × 1.1 × 48e6 × AF / 2`
gives **60–100 mA for those routes**. Adding the 212 mA static reference
gives **272–312 mA before other switching loads**. This is a partial
estimate, neither an operating range nor a guaranteed lower bound.
It omits logic internals, local loads, clocks, RAM, DSP, PLL, glitches
and the higher rate on SDRAM paths. At 20% activity, use
`Icore ≈ 0.292 A + Pother / 1.1 V` until a device-specific report is available.
For example, 0.23 W of other switching would put the core near 0.50 A;
0.78 W would put it near 1.00 A. Neither residual is measured.

## Input current

Assume 5 V **at the connector**, 0.20 Ω in the main input path (including the
external-input reverse-polarity MOSFET), 85% combined converter efficiency and
10 mA drawn separately by the control circuit. For regulated load `P`, solve
`I × (5 − 0.20 × I) = P / 0.85` for the lower current and add 0.010 A. Cable
drop and startup transients are excluded.

| Core sensitivity case | Regulated load with peripherals | J2 current | USB-C only current | Estimated R50-to-U1 drop |
| --- | ---: | ---: | ---: | ---: |
| 0.5 A | 8.034 W | 2.07 A | 1.16 A | 5.1 mV |
| 1.0 A | 8.591 W | 2.23 A | 1.31 A | 10.1 mV |
| 1.5 A | 9.148 W | 2.39 A | 1.46 A | 15.2 mV |

The following protection checks deliberately stress the regulator at
its 3 A rating (10.818 W regulated with peripherals, 2.89 A at J2).

The schematic keeps USB-A VBUS and expansion power off on USB-C alone.
Removing those loads and the VBUS discharge resistor leaves 7.46 W
of regulated load in the 3 A core sizing case, or about 1.91 A at the
connector (2.44 A with 25% margin). From [TPS25947](datasheets/TPS25947.pdf)
Eq. 5, `Ilim = 3334 / Rilm` (A, Ω). Including ±10% device and ±1% resistor
tolerance, U2's `R8 = 1.24 kΩ` gives **2.69 A** nominal (2.396–2.987 A).
The 25% case can reach current limit. Lower USB-C advertisements leave
the USB power path off.

Both peripheral power switches require the priority external 5 V input.
U6 (TPS259470LRPWR) uses `R14 = 931 Ω`, giving **3.58 A** nominal
(3.191–3.979 A including both tolerances). The control branch bypasses U6.
At 4.75 V on J2, the 3 A core case draws 3.079 A through U6 and 3.089 A
at J2, leaving 112 mA to the low limit. The high limit plus 10 mA control
leaves only 11 mA to the 4 A adapter rating. Verify startup and overload
behavior with the actual adapter. The 25% case exceeds the nominal limit
at 5 V and draws 4.04 A at 4.75 V. USB-A and expansion loads are estimates.

U6 retains adjustable OVLO and AUXOFF (device comparison table, p. 4).
After a latched fault, remove the fault and cycle J2. U2 retains auto-retry.

### Source transfer

U7 uses [TPS2121](datasheets/TPS2121.pdf) XREF mode (§10.4). CP2 connects
to the always-on 2.98 V rail. R18 (3.74 kΩ) and R19 (10 kΩ) divide IN1
(`EXT_5V_PROT`) down to PR1. With both inputs valid, the nominal crossing is
2.98 × 1.374 = 4.09 V at IN1, before comparator offset and tolerances.
If only one input is valid it wins (Table 9-3). USB takeover requires an
already qualified 3 A source. ST goes low on USB selection, disabling the
external-only loads.

For 2 A during the typical 5 µs transfer, Eq. 4 predicts 94 mV droop
with 106 µF nominal on SYS_5V (C15, C50, C60, C70–71, C80–81), or
200 mV at 50 µF effective. This excludes ESR, path loss and load shedding
delay. The 5 µs figure is typical, not a maximum. At bring-up scope TP1,
REG_EN, PROGRAMN and host VBUS while removing and reconnecting J2 under
load. Check for supervisor trips and chatter during slow input ramps too.

### Protection, supervisor and regulator margins

- **External input reverse protection:** `J2` pin 1 (`EXT_5V_IN`) feeds the
  drain of P-channel MOSFET `Q32` ([DMP2022LSS-13](datasheets/DMP2022LSS.pdf), SO-8); its source feeds
  `EXT_5V_RAW`, and `R372` (100 kΩ) pulls the gate to GND. In normal polarity
  the body diode conducts first and then the channel turns on with
  V_GS ≈ −5 V. The AO4407A's lowest specified drive magnitude was 6 V.
  Q32 now has a 16 mΩ maximum at −4.5 V and 25 °C. At that resistance
  and 3.98 A, allow 64 mV and 0.254 W. Check hot resistance and startup,
  and scope hot-plug overshoot: the new limits are ±12 V gate-source
  and −20 V drain-source. D4's 10.3 V clamp rating applies at its specified
  pulse current; it sits on the source side of Q32.
  Reversed polarity reverse-biases the body diode, keeps Q32 off and protects
  U6, D4, D2 and the source mux. The still-keyed JST VH harness should use
  pin 1 = +5 V and pin 2 = GND.
- **External supervisor:** `U51` uses a `78.7 kΩ / 10 kΩ` divider on `SYS_5V`
  (`R22`/`R23`), setting the 0.405 V TPS3808 threshold to **3.59 V**.
  At the 5.00 V adapter nominal with the 0.20 Ω path at 3.58 A, `SYS_5V` is
  ~4.28 V; a 5%-low adapter gives ~4.03 V, still ~0.44 V above the reset
  threshold. Add harness/cable drop checks before finalizing.
- **Supervisor timing and domain:** `U51`/`U52` leave `CT` open, selecting the
  TPS3808 fixed **20 ms** reset delay; `MR` has an internal 90 kΩ pull-up to
  `VDD`. `U52`'s `FPGA_RAILS_OK`/`MR` node is pulled up by `R83` (10 kΩ) to
  **`AON_3V0`**, the same always-on domain as `U52`/`U9`, with `R371` (100 kΩ)
  as the gate pulldown; `R25` (64.9 kΩ to `+3V3`) is the `SUP_SENSE1` divider
  top, not `MR`. Thus `MR` stays within the `AON_3V0` input range. At cold
  start, low `SENSE`/`MR` holds `REG_EN` and `PROGRAMN` asserted; a brownout
  below the threshold asserts the open-drain outputs immediately and holds
  them for 20 ms after recovery. Verify reset timing, release sequencing and
  brownout recovery on first hardware.
- **Buck-boost mode and setpoints:** `R72`/`R82` pull `PS/SYNC` to **GND**,
  selecting forced PWM (±1% feedback accuracy instead of PFM's −1%/+3%).
  `R70/R71 = 31.6 kΩ/10 kΩ` sets **3.328 V** nominal (3.287–3.370 V);
  `R80/R81 = 52.3 kΩ/10 kΩ` sets **4.984 V** (4.921–5.048 V).
  These limits include ±1% feedback, ±0.1% resistors and 100 nA leakage
  in either direction. Include both copper sections and U22's 135 mΩ
  maximum at 506 mA when checking J20. Verify connector drop and ripple.
- **U52 release:** TPS3808G01 has ±2% falling threshold accuracy, up to
  3% hysteresis and ±25 nA sense current. The old divider could require
  3.314 V to release reset with just 3.152 V available. R25/R26 are now
  64.9 kΩ/10 kΩ ±0.1%, making the maximum rising threshold 3.194 V.
  The nominal falling threshold drops from 3.098 V to 3.033 V. Brownout
  can still put the I/O outside its 3.135 V operating range before reset;
  do not rely on PROGRAMN to protect writes during loss of power.
- **Input power copper:** `SYS_5V`, `VBUS`, `EXT_5V_IN`/`RAW`/`PROT`,
  `USB_5V_PROT`, `+5V_HOST` and the buck switching nodes are routed as
  multi-layer copper pours with added 0.45 mm/0.20 mm via arrays instead of
  narrow tracks. The DRC rules require any remaining track on these rails to
  be at least 0.8–1.2 mm wide; validate DC drop and thermal rise on the
  fabricated board.

Removing the In3 neck just west of U1 reduced the modeled R50-to-worst-ball
drop at 1.5 A from 26.16 to 15.19 mV at 30 µm resolution. A 75 µm grid
gives 16.56 mV. Use the larger result for planning; the table above
scales the 30 µm result linearly. At 3 A, the lower PWM corner leaves
about 14 mV after the larger drop, before ground and dynamic effects.

R50/R51 are 3.92 kΩ/10 kΩ ±0.1%, nominal 1.1136 V. R60/R61 are
21 kΩ/10 kΩ ±0.1%, nominal 2.480 V. Each divider draws 80 µA.
Combining divider limits with the TPS62130 initial PWM reference range
(785.6–814.4 mV) and ±100 nA leakage gives 1.0925–1.1347 V at R50.
The 22 µF power-save limits are proxies for the fitted networks. Budget
50 mΩ for FB1 as an assumption. Verify ground rise, drift, line/load
regulation, ripple, loop response and transients separately. Require a
workload power report and verify 1.045–1.155 V at U1. See [model](si.md).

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

Keep the 3 A-class TPS62130 candidate for headroom. For a design-specific
number, import the routed Diamond NCD and TRACE report into
[Lattice Power Calculator](datasheets/ECP5-Power-Management.pdf), §5.
Use idle, dual-hart compute and sustained SDRAM traffic to set activity;
check worst-process, temperature and peak startup current separately.
Then measure the 1.1 V rail during startup and the same workloads at bring-up.
