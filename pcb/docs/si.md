# ROCO pre-fabrication review

**Hold fabrication.** Both FPGA builds pass internal timing. External SDRAM
setup, hold and bus turnaround, loaded supply margins and vendor CAM remain open.

## Registered SDRAM interface

The previous unregistered route had a 16.079 ns enable path. A launch stage
now feeds ECP5 pad registers, with registered DQ capture and a PLL-shifted
ODDR clock. The enforced nextpnr runs for the -6 part gave:

| Memory / core MHz | Achieved MHz | TX / tristate / RX internal maxima (ns) | Clock offset (ns) |
|---|---|---|---|
| 48 / 48 | 109.65 / 51.93 | 5.049 / 5.270 / 6.261 | 6.944 |
| 96 / 48 | 100.27 / 49.94 | 4.786 / 6.447 / 4.754 | 2.604 |

Use `soc/build/bringup/roco.bit` first. The 48 MHz profile halves peak
memory bandwidth. For the W9825G6KH-6I, subtract 1.5 ns setup from the
clock offset and 5 ns CL3 access plus 0.85 ns FPGA setup (ECP5 DS v3.4,
p. 67) from the remaining period. That leaves 5.44 / 8.04 ns for write/read
at 48 MHz and 1.10 / 1.96 ns at 96 MHz. These are allocations before pad
and board delays, PLL uncertainty, skew and loading. Obtain min/max timing
for the configured IOLOGIC and ODDR, including 0.8 ns device hold, FPGA
hold and DQ release. The behavioral test uses ideal clock phase and 5 ns
read delay. It cannot verify these limits.

## Copper and USB

The hot sheet model uses 21.6 nΩ·m copper, routed drill and land diameters,
20 µm assumed barrel plating, solid via disks, filled polygons, tracks,
approximate pads and equal sharing across each load's pins. `drops.json`
records maximum drop in mV per component, including divider taps. The
pre-mux input sections use 1 A each to estimate resistance in mΩ; they
exclude semiconductors and connectors. See `scripts/dc.py` for currents.
The grid is 30 µm except 75 µm on +3V3. See the
[core budget](power_budget.md) for feedback and model uncertainty.

The 2-D odd-mode solve gives 87.0 Ω inner and 91.9 Ω outer at 165 µm gap.
Changing width ±10 µm at fixed pitch gives 83.1–91.2 and 88.2–95.8 Ω.
These uniform sections assume continuous planes and ideal rectangular copper.
Confirm actual laminate, mask, etch, discontinuities and 90 Ω coupons with CAM.

### Core plane before and after

![3D plot of the In3 voltage drop from L1 before and after widening the supply at U1](core-drop.png)

The heights show electrical loss in mV. The gray sides extend the plot
down to zero; they do not represent copper thickness. Color and height
use the same scales on both plots. The display samples every second mesh
point. The reported values use the full mesh and include the outer layers.
At 1.5 A, L1 to the worst U1 ball falls from 32.36 to 21.39 mV. The
corresponding loss from the R50 feedback tap falls by 42%.

To reproduce in `pcb/`, run `make electrical` first. Extract the old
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
make -C ../soc bringup bitstream YOSYS="$HOME/.local/share/oss-cad-suite/current/bin/yosys"
make electrical
```

Use a refilled, saved board. `make electrical` reads any existing SoC routed
reports and checks 37 TX, 16 tristate and 16 RX pad registers per profile.
Rebuild both images after RTL changes. Outputs are local under `build/si/`.
