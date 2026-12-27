# Component libraries

The [catalog](parts.csv) maps the [parts list](../docs/parts_selection.md)
to KiCad. `part` is the search name, `symbol` is the source, `footprint`
is the assigned library ID and `datasheet` is the PDF stem under
[docs/datasheets](../docs/datasheets/). A blank stem means no local PDF.

| Choose from | Entries |
| --- | --- |
| [roco](roco.kicad_sym) | `LFE5U-85F-6BG381C`, 13 units with all 381 balls exposed |
| [roco_power](power.kicad_sym) | `TPS259470ARPWR`, `TPS259470LRPWR`, `TUSB320LIRWBR`, `TPS7A1601AQDGNRQ1` |
| [roco_parts](parts.kicad_sym) | All other catalog rows, including the `custom` symbols |

The EEPROM search name is `93LC56BT-I_SN`; the MPN field preserves
`93LC56BT-I/SN`. Capacitors, resistors, inductors and crystals display
electrical values. `C_0603`, `CRCW0603` and `TNPW0603` are templates with
no MPN. Set the value, tolerance, rating and order code per schematic
instance before generating a BOM.

## Footprints and models

`roco:` footprints live in [roco.pretty](roco.pretty/) and reference
[local STEP files](3dmodels/). Other footprints and their models come
from the KiCad 10 installation. Models represent package geometry;
check mating, panel and cable clearances against the actual connector.
The retrieved local models, their source URLs, alignment transforms and
SHA-256 hashes are pinned in [sources/3dmodels.csv](sources/3dmodels.csv):
LCSC/EasyEDA models cover `B2P-VH`, `Keystone_5019`, `RGT0016C`, `RNM0015A`,
`RUX0012A`, `TE_292303-1` and `SOT-9X3`; `SRP4020TA` is the Antmicro
Apache-2.0 `L_Bourns-SRP4020TA` model converted to STEP; the 5032-4P crystals
and 7050-4P oscillator use KiCad 10's ABM3B and ASV package models; and the
Lattice/TI vendor STEPs are retained. Fiducials and tooling holes are
board-only features with no component body. `make -C pcb check` verifies every
manifest hash and footprint model transform.

Both footprint versions are kept. The **with-silkscreen** originals live in
[roco.pretty](roco.pretty/) and the project-local copies of the 13 used KiCad
standard libraries under [silk/](silk/). The **silkless** copies live in
[silkless/roco.pretty](silkless/roco.pretty/) and
[silkless/<library>.pretty](silkless/), with silkscreen removed and
Reference/Value fields placed on the Fab layers. The project
[fp-lib-table](../fp-lib-table) maps the board's footprint nicknames to the
silkless copies and exposes the with-silkscreen copies as `roco_silk` and
`<library>_silk`, keeping `lib_footprint_mismatch` enabled and clean while the
board itself stays silk-free. `make -C pcb check` verifies both versions exist
with matching footprint filenames and checks their silkscreen state.

| Local package | Source and checks |
| --- | --- |
| CABGA381 | [Lattice pinout](sources/ECP5U-85-pinout.csv). The supplied STEP is Y-up. The footprint rotates it and raises it 0.3 mm so the balls sit at Z=0. |
| RPW, RWB, DGN | Existing power library. Preserve the [TPS259470A variant corrections](sources/TPS259470ARPWR.md) when updating vendor CAD. |
| [RUX0012A](../docs/datasheets/TPS2121.pdf) | TPS2121, 12-pin VQFN-HR. Use both OUT pins. |
| [RGT0016C](../docs/datasheets/TPS62130.pdf) | TPS62130, 1.68 mm exposed pad 17. Tie to AGND and PGND. Thermal vias depend on the assembly process. |
| [RNM0015A](../docs/datasheets/TPS63070.pdf) | TPS63070, mask-defined power lands and split paste on pins 9–11. Joined lands require pins 7/8 on VOUT and 12/13 on VIN. |
| [SRP4020TA](../docs/datasheets/SRP4020TA.pdf) | Bourns recommended pattern, 5.2 mm overall span and 2.2 mm gap. |
| [TE 292303-1](../docs/datasheets/TE-292303.pdf) | Drawing E12 sheet 1, through-hole. Sheet 2 covers the surface-mount variant. Confirm finished hole tolerances and board thickness. |
| [B2P-VH](../docs/datasheets/JST-VH.pdf) | Top-entry locking header, 3.96 mm pitch. The matching housing and crimps are off-board. |
| [Keystone 5019](../docs/datasheets/Keystone-5019.pdf) | Compact SMT test point; 3.81 × 2.03 mm land, 2.29 mm loop height. |
| [HCI 0153M4](../docs/datasheets/HCI-0153M4.pdf) | 5.0 × 3.2 mm 4-pad crystal; datasheet land pattern 1.6 × 1.3 mm pads with 2.2/1.0 mm gaps. |
| [JYJE 5TJ4](../docs/datasheets/JYJE-5TJ4.pdf) | 5.0 × 3.2 mm 4-pad crystal; suggested layout 2.0 × 1.2 mm pads with 1.7/1.0 mm gaps. |
| [SCTF 7CM](../docs/datasheets/SCTF-7CM.pdf) | 7.0 × 5.0 mm 4-pad oscillator; 2.0 × 1.8 mm pads on 5.08 × 4.2 mm centres. |
| [SOT-9X3](../docs/datasheets/TechPublic-TPD2EUSB30.pdf) | 0.8 mm pitch 3-lead ESD package; pin 1 D+ bottom-left, pin 2 D− bottom-right, pin 3 GND top-centre. |

`TYPE-C16PIN` uses the KiCad `USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal`
land pattern and STEP model. The SHOU HAN `TYPE-C16PIN` EasyEDA footprint matches
all 16 signal pads and the four shell slots within 0.031 mm, so the footprint and
routing are intentionally shared.

## Maintenance

From the repository root, `make -C pcb check` compares every symbol's pin
numbers with its footprint pads and checks the STEP references. It also checks
the sheet hierarchy, LPF, vendor pinout and PDF hashes. For nonstandard
installations set `KICAD10_FOOTPRINT_DIR` and `KICAD10_3DMODEL_DIR` in the
shell. `make -C pcb previews` writes SVGs to `pcb/build/` for visual review.
These checks do not validate electrical function or manufacturing tolerances.

Only regenerate the library you are changing:

```sh
python3 pcb/libraries/generate_ecp5.py
python3 pcb/libraries/generate_parts.py
uv run --no-project --python 3.12 --with cadquery python pcb/libraries/generate_packages.py
```

`generate_parts.py` reads the KiCad 10 symbol directory. Set
`KICAD10_SYMBOL_DIR` outside the default macOS installation. It assigns
footprints, MPNs, values and local datasheets, adjusts field placement and
builds the custom ICs from their package pin tables. `generate_packages.py`
rewrites eleven local footprint geometries and model references in both
versions (`roco.pretty` with silkscreen and `silkless/roco.pretty` without);
it no longer exports STEP geometry, so the retrieved vendor/library models
under `3dmodels/` are preserved. Its `MODEL_TRANSFORMS` table records the
`B2P-VH` offset and `SOT-9X3` rotation. Review generated footprint diffs
before updating any cached schematic symbols.

The stock-derived symbols are adapted from the
[KiCad Libraries team](https://gitlab.com/kicad/libraries/kicad-symbols)
under [CC BY-SA 4.0 with the KiCad library exception](https://www.kicad.org/libraries/license/).
The catalog identifies the original symbol for each adaptation.
