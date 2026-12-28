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
| 1.1 V | `Icore` (A) | `1.1 × Icore` W | TPS62130 (3 A rating) |
| 2.5 V | 100 mA | 0.250 W | TPS62130 |
| 3.3 V | 1,115 mA | 3.680 W | TPS63070 |
| 4.98 V | 706 mA | 3.516 W | TPS63070 |
| Raw 5 V control | 10 mA | 0.050 W | TPS7A1601 to ~2.98 V |
| **Total load power** | — | **7.495 + 1.1 × Icore W** | |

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
| 0.5 A | 7.995 W | 2.06 A | 1.16 A | 8.7 mV |
| 1.0 A | 8.545 W | 2.22 A | 1.30 A | 17.3 mV |
| 1.5 A | 9.095 W | 2.37 A | 1.45 A | 26.0 mV |

The following protection checks deliberately stress the regulator at
its 3 A rating (10.745 W regulated with peripherals, 2.86 A at J2).

The schematic keeps USB-A VBUS and expansion power off on USB-C alone.
Removing those loads and the VBUS discharge resistor leaves 7.40 W
of regulated load in the 3 A core sizing case, or about 1.89 A at the
connector (2.42 A with 25% margin). From [TPS25947](datasheets/TPS25947.pdf)
Eq. 5, `Ilim = 3334 / Rilm` (A, Ω). Including ±10% device and ±1% resistor
tolerance, U2's `R8 = 1.24 kΩ` gives **2.69 A** nominal (2.396–2.987 A).
The 25% case can reach current limit. Lower USB-C advertisements leave
the USB power path off.

Both peripheral power switches require the priority external 5 V input.
U6 (TPS259470LRPWR) uses `R14 = 931 Ω`, giving **3.58 A** nominal
(3.191–3.979 A including both tolerances). The control branch bypasses U6.
At 4.75 V on J2, the 3 A core case draws 3.054 A through U6 and 3.064 A
at J2, leaving 137 mA to the low limit. The high limit plus 10 mA control
leaves only 11 mA to the 4 A adapter rating. Verify startup and overload
behavior with the actual adapter. The 25% case exceeds the nominal limit
at 5 V and draws 4.01 A at 4.75 V. USB-A and expansion loads are estimates.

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
  drain of P-channel MOSFET `Q32` (AO4407A, SO-8); its source feeds
  `EXT_5V_RAW`, and `R372` (100 kΩ) pulls the gate to GND. In normal polarity
  the body diode conducts first and then the channel turns on with
  V_GS ≈ −5 V. Check Q32 heating up to the 3.98 A upper limit.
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
  as the gate pulldown; `R25` (66.5 kΩ to `+3V3`) is the `SUP_SENSE1` divider
  top, not `MR`. Thus `MR` stays within the `AON_3V0` input range. At cold
  start, low `SENSE`/`MR` holds `REG_EN` and `PROGRAMN` asserted; a brownout
  below the threshold asserts the open-drain outputs immediately and holds
  them for 20 ms after recovery. Verify reset timing, release sequencing and
  brownout recovery on first hardware.
- **Buck-boost mode and setpoints:** `R72`/`R82` pull `PS/SYNC` to **GND**,
  selecting forced PWM (±1% feedback accuracy instead of PFM's −1%/+3%).
  `R70/R71 = 309 kΩ/100 kΩ` sets the 3.3 V rail to **3.27 V** nominal
  (3.19–3.36 V including ±1% feedback and ±1% resistors), below the ECP5
  VCCIO 3.465 V maximum. `R80/R81 = 523 kΩ/100 kΩ` sets the 5 V host rail to
  **4.98 V** nominal (4.85–5.12 V), inside the USB-A 5 V window and the
  FT232H VREGIN rating. Verify ripple and load-step behavior on hardware.
- **Input power copper:** `SYS_5V`, `VBUS`, `EXT_5V_IN`/`RAW`/`PROT`,
  `USB_5V_PROT`, `+5V_HOST` and the buck switching nodes are routed as
  multi-layer copper pours with added 0.45 mm/0.20 mm via arrays instead of
  narrow tracks. The DRC rules require any remaining track on these rails to
  be at least 0.8–1.2 mm wide; validate DC drop and thermal rise on the
  fabricated board.

The In3 +1V1 pour between x = 14 and 48 mm has at least 6.6 mm of total
copper across each sampled slice (0.1 mm sampling on the filled board).
Integrating the reciprocal slice width gives 4.46 squares, down from 7.14
before widening the corridor. At 15.2 µm copper and 85 °C this gives a
**19 mV lower bound at 3 A** for that section alone. The estimate excludes
current crowding, feed and escape vias, and the rest of the rail; it is
not a full regulator-to-ball voltage-drop calculation.

A preliminary 0.04 mm grid DC model of the saved +1V1 copper estimates
55 mV from L1 to the worst U1 ball, down from 90 mV before the front
pour and six feed vias. **Relative to R50's feedback tap**, the estimated
drop is still 52 mV (previously 58 mV). The nominal 1.1 V rail has only
55 mV of low-side tolerance. Assumptions: 3 A shared equally by 20 balls,
35/15.2 µm outer/inner copper, 21.6 nΩ·m resistivity, and idealized
0.1 mΩ via sections between modeled layers. Ground drop, regulator error,
transients and pad geometry approximations could consume the remaining
margin. Do not qualify 3 A operation from this estimate.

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
