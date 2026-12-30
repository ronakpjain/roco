# ROCO pre-fabrication review

**Hold fabrication** pending three confirmations that analysis alone
cannot close: configured pad clock-to-output differences, DRAM read
excursions into the FPGA clamps, and rail transients at startup. Vendor
CAM for the controlled impedance and filled/capped vias is also still
open. The external timing screen itself now passes both profiles.

## Registered SDRAM interface

The previous unregistered route had a 16.079 ns enable path. A launch stage
now feeds ECP5 pad registers, with DQ captured by registers clocked from
the forwarded (PLL-shifted) SDRAM clock and placed beside their pads.
Source-synchronous capture makes read setup independent of the forward
phase except for board clock/data skew, so the 96 MHz clock can sit late
enough for write setup without giving the time back on reads. The
enforced nextpnr runs for the -6 part gave:

| Memory / core MHz | Achieved MHz | TX / tristate / capture internal maxima (ns) | Clock offset (ns) |
|---|---|---|---|
| 48 / 48 | 107.61 / 55.62 | 3.540 / 4.120 / 2.326 | 6.944 |
| 96 / 48 | 108.03 / 51.38 | 4.361 / 4.535 / 2.223 | 5.425 |

`build/si/timing.csv` reports remaining time in ns **before** unknown
IOLOGIC and ODDR delay differences, simultaneous switching and crosstalk.
Write setup/hold carry a ±5%-of-period PLL phase-accuracy allowance
(tPH4, worst-case reading) and pulse widths carry the 45–55% duty-cycle
spec (tDT, DS p. 72). These are estimates, not static timing sign-off. The
screen also subtracts each DQ net's measured pad-to-capture routing
(0.51–1.15 ns at 96 MHz; `scripts/place_dq_capture.py` in `../soc`
keeps the registers at their pads).

| Image | Write setup / hold | Read setup / hold | Read setup after pad route |
|---|---:|---:|---:|
| `soc/build/bringup/roco.bit` (48 MHz) | 2.053 / 11.047 | 13.103 / 2.210 | 11.885 |
| `soc/build/roco.bit` (96 MHz) | 1.055 / 2.670 | 2.687 / 2.210 | 1.603 |

The timing screen reads the two PLL phase settings from `roco_top.sv`.
It bounds clock and data crossings between 0.8 and 2.0 V, sweeping the
typical, min and max FPGA driver columns independently between nets.
Writes need 1.5 ns setup and 0.8 ns hold. For slow edges, the worst
transition replaces the average in [Winbond §9, notes 8–9](datasheets/W9825G6KH.pdf).
Reads use CL3 tAC = 5 ns, tOH = 3 ns and FPGA setup/hold of 0.85/0.98 ns
([ECP5 DS p. 67](ECP5-ECP5-5G-Family-Data-Sheet-FPGA-DS-02012-v3.4.pdf)).
Adding the whole estimated return edge to tAC may count some test-load
delay twice. Hold gets no credit for the return trace. DQ is captured on
the forwarded clock, so moving the PLL phase later buys write setup
without costing read setup (only the board clock delay, already in
`clk_max`, moves read timing).

With ideal 50% duty at launch derated by the 45–55% duty spec, minimum
high/low time after crossing uncertainty is 8.935/8.755 ns at 48 MHz and
4.248/4.068 ns at 96 MHz.
Both exceed the 2 ns minimum. Check PLL duty distortion and jitter on
the assembled board.

The Icarus monitor observes both output enables continuously during
`tb_sdram_ctrl`. Six write-to-read and five read-to-write transitions
per profile gave minimum gaps of 152.782 / 138.894 ns at 48 MHz and
108.934 / 68.138 ns at 96 MHz, before up to 5 ns tHZ. This covers the
directed transactions only. Counting FSM cycles gives the worst cases
the monitor cannot reach: read→write cannot drive the pins until
wr_phase 1 plus the launch and pad tristate registers — at least
40 ns after the SDRAM's tHZ window closes at 96 MHz; write→read replays
T_WR drain and ACT/READ sequencing, putting the first read beat at
least 85 ns after the FPGA releases the bus. Both directions keep
tHZ/tLZ margin by construction.

## Clock return and USB

![In2 clock and CAS traces projected onto the filled In3 polygons before and after removing the +2V5 branch](clock-comparison.png)

The yellow trace is the clock between U1 and R100. In the revised layout
the same copper rail lies underneath that entire In2 trace except at its
two via clearances. The ground plane on its other side is In1.

The 2-D odd-mode solve gives 87.0 Ω inner and 91.9 Ω outer at 165 µm gap.
Changing width ±10 µm at fixed pitch gives 83.1–91.2 and 88.2–95.8 Ω.
These uniform sections assume continuous planes and ideal rectangular copper.
Confirm actual laminate, mask, etch, discontinuities and 90 Ω coupons with CAM.

## Supply voltage

The hot sheet model uses 21.6 nΩ·m copper, routed drill and land diameters,
20 µm assumed barrel plating, solid via disks, filled polygons, tracks,
approximate pads and equal sharing across each load's pins. `drops.json`
records maximum drop in mV per component, including divider taps. The
pre-mux input sections use 1 A each to estimate resistance in mΩ; they
exclude semiconductors and connectors. See `scripts/dc.py` for currents.
The grid is 30 µm except 75 µm on +3V3 and 150 µm on the GND return
solve (U1 ground balls to the TPS62130 ground pads: 1.08 mV at 1.5 A).
See the [core budget](power_budget.md) for feedback and model uncertainty.

`margins.json` records signed voltage headroom in volts. The fitted
dividers and revised copper passed all eleven static checks, now
including the modeled core ground return. At the screened limits the
core has 15 mV left at 3 A, U52 has 85 mV to release reset and J20 has
92 mV at 500 mA. Regulation under dynamic load, temperature drift and
connector resistance consume that headroom. The 3 A case sizes the
converter; it is not a measured FPGA load.

### Core plane before and after

![3D plot of the In3 voltage drop from L1 before and after widening the supply at U1](core-drop.png)

The heights show electrical loss in mV. The gray sides extend the plot
down to zero; they do not represent copper thickness. Color and height
use the same scales on both plots. The display samples every second mesh
point. The reported values use the full mesh and include the outer layers.
At 1.5 A, L1 to the worst U1 ball falls from 32.36 to 21.39 mV. The
corresponding loss from the R50 feedback tap falls by 42%.

To reproduce in `pcb/`, run `make dc` first. Extract the old
geometry into a separate build directory using the same solver. Use a
fresh Baku session name; the script resets its scene.

```sh
mkdir -p build/before/scripts
git show 34291ee:pcb/roco_pcb.kicad_pcb > build/before/roco_pcb.kicad_pcb
cp scripts/dc.py scripts/dc_extract.py build/before/scripts/
/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 build/before/scripts/dc_extract.py
uv run --with scipy --with shapely build/before/scripts/dc.py
ba --session roco-drop script --root "$PWD/build" --params '{"before":"before/build/si"}' scripts/core_render.js
ba --session roco-drop session.save --path "$PWD/build/core-drop.blend"
ba --session roco-drop render.frame --path "$PWD/build/core-drop.png" --samples 32
ba --session roco-drop session.shutdown
```

## Electrical screen

- `inventory.csv` covers 244 nets: 40 SDRAM net sections (39 paths with R100
  joining two clock sections), 164 generic unit-edge responses, 10 USB legs
  and 30 power/switch nets inventoried geometrically. Generic tests use a
  35 Ω source, 50 Ω line and 5 pF load. USB uses independent matched 45 Ω
  legs with 2 pF loads. These normalized tests compare trace sensitivity;
  they do not model functional activity, crystal startup or a USB eye.
- `sdram.csv` covers 1,362 combinations: five FPGA drive/slew settings, both
  edge polarities, 40/50/60 Ω lines, and two extra read drivers for 16 DQs.
  The 22 Ω R100 sits between the two clock sections. The FPGA model uses
  typical 0.4 V secants of Lattice pull-up/down curves, C_comp, [Ramp] times
  as Gaussian 20–80% durations, and the commented caBGA381 package RLC.
  This is a linear approximation without clamps, not nonlinear IBIS playback.
  Winbond §9.3 maximum loads are 3.5 pF clock, 3.8 pF control and 6.5 pF DQ.
  Read drive of 25/50 Ω and 0.6 ns is assumed; no Winbond IBIS was verified.
- The assumed 25 Ω read source peaks at 3.96 V unclamped on a 60 Ω line
  (3.80 V at 50 Ω), above the FPGA 3.63 V transient rating for under a
  nanosecond per edge. The ECP5 VCCIO clamp diode begins near 4.0 V, so
  clamp current at the modeled peak is essentially zero; the exposure is
  the rating exceedance itself, not latchup current. No public Winbond
  IBIS exists (vendor supplies it on contact; rechecked 2026-12-30), so
  confirm the actual DRAM output impedance and peak on first hardware.
  Lower clock frequency by itself cannot limit overshoot.
- `sdram_dqm[1]` had the largest modeled excursion: 1.82 V above 3.3 V at
  fast 16 mA, 60 Ω. Slow 4 mA reduced worst excursion to 0.006 V or less
  but took up to 4.25 ns to settle within 10%. These are unclamped stress
  estimates. No modeled edge crossed half supply more than once. The LPF
  sets slow LVCMOS33, 4 mA except 8 mA on the clock, confirmed in the routed config.
  Against `3d5d2c9`, cleanup changed estimated SDRAM excursions by ≤9 mV.
- `waves.npz` contains rising receiver voltages from 0 to 8 ns in 10 ps
  steps, referenced to the center of the source transition. The frequency
  domain cascade uses summed line lengths (including branches), assumed
  effective dielectric constants 3.15 outer / 4.3 inner, copper DC resistance
  and 0.7 nH / 0.25 pF per via. It omits losses versus frequency, coupling,
  stubs, simultaneous switching, ground bounce and rail-dependent impedance.
- `in2.csv` intersects high-speed centerlines with actual filled In3 copper.
  In3 lies 0.0994 mm from In2; solid In1 is 0.20 mm away. UART USB D− went
  from 5.653 mm above +5V_HOST to zero. Both legs now project only onto +3V3
  and voids. Removing an unused +2V5 branch and its six vias cleared the
  split under SDRAM CLK, CAS, A6, A7, A9 and A12 without moving the signals.
  CLK now projects onto +3V3 for 8.709 of 9.318 mm; the rest is clearance
  around its two vias. The +2V5 drop changed by less than 0.001 mV.
  Nineteen high-speed nets still project onto multiple rails, including
  DQ2, DQ4, DQ8 and flash CCLK. Review them in a coupled field solver
  with the fabricator's stackup. Projection alone cannot quantify return
  currents or prove a failure.
- `returns.csv` projects all 99 high-speed nets onto In1, In4 and In6
  ground fills, checking both sides of In5. Outside 0.45 mm of each net's
  own vias, the only centerline gaps are inside the J20 data pin clearances
  (0.94 mm radius allowance). The screen rejects gaps exceeding 10 µm
  elsewhere and any new In3 split under the In2 SDRAM clock. The four
  clock vias have a ground via within 1.14 mm; the longest nearest-ground
  distance across all high-speed vias is 2.88 mm on `FT_FIFO_D7`. These
  are geometric checks; they do not bound return inductance.
- `bypass.csv` sweeps 22 capacitor banks from 100 kHz to 1 GHz at nominal
  and half capacitance, assuming 20 mΩ ESR and 0.8 nH ESL per capacitor.
  Verify actual bias derating, regulator stability, load steps, sequencing,
  plane current density and thermal margins separately. No regulator,
  package power network, connector or plane impedance is included.

## Reproduce from `pcb/`

Use KiCad 10, Icarus Verilog, `uv` and the [Lattice ECP5 IBIS distribution](https://www.latticesemi.com/api/document/download?id=50494)
(FPGA-MD-02094 v3.0). Keep the vendor archive local in `build/ecp.zip`.

```sh
mkdir -p build/pnr
curl -fLsS 'https://www.latticesemi.com/api/document/download?id=50494' -o build/ecp.zip
echo 'cef76668f91408f5732ad8dfb00f2a0967d52101e909652beab571923db3560d  build/ecp.zip' | shasum -a 256 -c -
make check drc
make -C ../soc bringup bitstream YOSYS="$HOME/.local/share/oss-cad-suite/current/bin/yosys"
make electrical
```

Use a refilled, saved board. `make electrical` reads any existing SoC routed
reports and checks 37 TX, 16 tristate pad registers and 16 DQ capture
registers per profile. Rebuild both images after RTL changes. Outputs are
local under `build/si/`. The default gate applies to bring-up;
`make si SDRAM_PROFILE=performance` selects the 96 MHz gate. Both pass.
