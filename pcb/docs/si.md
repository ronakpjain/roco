# ROCO pre-fabrication review

**Hold the order until external memory timing is closed.** The checks below
use PCB `163d301` and the local SoC working tree on 2026-12-30. The RTL had
uncommitted changes. Rebuild timing for the exact design going to hardware.

## Timing findings

`roco_soc.sv` forwards `clk_mem` to `sdram_clk` and selects CL3. The controller
samples DQ on a positive edge (`rtl/mem/sdram_ctrl.sv`). At 96 MHz one period
is 10.417 ns. OSS CAD Suite Yosys 0.71+230 and nextpnr seed 98 reached
117.88 MHz memory and 53.66 MHz core internally. All 54 LOCATE assignments in
`../soc/constraints/roco.lpf` matched U1. The I/O paths below are reported as
asynchronous. Internal Fmax does not constrain them.

| Endpoint | nextpnr path | Delay |
|---|---|---:|
| DQ14 output enable | register to I/O T | 16.079 ns |
| DQ15 write data | register to I/O I | 14.660 ns |
| DQ15 read data | I/O O to capture | 6.093 ns |

The [W9825G6KH data sheet](https://www.winbond.com/resource-files/w9825g6kh_a04.pdf)
AC table for -6I gives 1.5 ns input setup, 0.8 ns hold and CL3 tAC up to
5 ns. For a one-cycle read, 10.417 − 5 − 6.093 = **−0.676 ns** before
accounting for clock phase, board delays, pad delays or uncertainty. DQ15 and
the clock have about 128 and 156 ps of estimated trace flight respectively.
These are warning calculations, not measured slack. Verify launch and capture
edges, path sensitization and multicycle assumptions for both burst beats.
Check output-enable timing separately for contention at read/write turnaround.
Review registered I/O, capture phase or a lower validated clock rate if the
paths are single-cycle. Include pad delays and min/max corners in external STA.
Do not select drive strength from overshoot alone.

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
- `sdram_dqm[1]` had the largest modeled excursion: 1.82 V above 3.3 V at
  fast 16 mA, 60 Ω. Slow 4 mA reduced worst excursion to 0.006 V or less
  but took up to 4.25 ns to settle within 10%. These are unclamped stress
  estimates. No modeled edge crossed half supply more than once. The LPF
  specifies LVCMOS33 without explicit drive/slew. Confirm actual settings.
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
  and voids. 25 other high-speed nets project onto multiple rails, including
  the SDRAM clock. Review these in a coupled field solver with the fabricator's
  stackup, especially the +2V5 crossing. The projection alone cannot quantify
  return currents or prove a failure.
- `bypass.csv` sweeps 22 capacitor banks from 100 kHz to 1 GHz at nominal
  and half capacitance, assuming 20 mΩ ESR and 0.8 nH ESL per capacitor.
  Verify actual bias derating, regulator stability, load steps, sequencing,
  plane current density and thermal margins separately. No regulator,
  package power network, connector or plane impedance is included.

## Reproduce from `pcb/`

Use KiCad 10, `uv` and the [Lattice ECP5 IBIS distribution](https://www.latticesemi.com/api/document/download?id=50494)
(FPGA-MD-02094 v3.0). Keep the vendor archive local in `build/ecp.zip`.

```sh
mkdir -p build/pnr
curl -fLsS 'https://www.latticesemi.com/api/document/download?id=50494' -o build/ecp.zip
echo 'cef76668f91408f5732ad8dfb00f2a0967d52101e909652beab571923db3560d  build/ecp.zip' | shasum -a 256 -c -
make check drc
make -C ../soc timing BUILD_DIR=../pcb/build/pnr YOSYS="$HOME/.local/share/oss-cad-suite/current/bin/yosys"
make si
```

Use a freshly refilled and saved board. Results are local in `build/si/`.
`make si` reads an existing `build/pnr/timing_seed98.json` if present for
`io.csv`; it does not run place-and-route. Regenerate the timing report after
RTL or tool changes. The diagnostic timing target allows timing failures.
