# Rev B component libraries

The [catalog](parts.csv) maps the [parts list](../docs/parts_selection.md)
to KiCad. `part` is the search name, `symbol` is the source, `footprint`
is the assigned library ID and `datasheet` is the PDF stem under
[docs/datasheets](../docs/datasheets/). A blank stem means no local PDF.

| Choose from | Entries |
| --- | --- |
| [roco](roco.kicad_sym) | `LFE5U-85F-6BG381C`, 13 units with all 381 balls exposed |
| [roco_power](power.kicad_sym) | `TPS259470ARPWR`, `TUSB320LAIRWBR`, `TPS7A1601DGNR` |
| [roco_parts](parts.kicad_sym) | All other catalog rows, including the `custom` symbols |

The EEPROM search name is `93LC56BT-I_SN`; the MPN field preserves
`93LC56BT-I/SN`. Capacitors, resistors, inductors and crystals display
electrical values. `C_0603`, `CRCW0603` and `TNPW0603` are templates with
no MPN. Set the value, tolerance, rating and order code before generating a
BOM. The 10 nF capacitor on the power sheet still needs an order code.

## Footprints and models

`roco:` footprints live in [roco.pretty](roco.pretty/) and reference
[local STEP files](3dmodels/). Other footprints and their models come
from the KiCad 10 installation. Models represent package geometry;
check mating, panel and cable clearances against the actual connector.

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
| [Keystone 5015](../docs/datasheets/Keystone-5015.pdf) | Catalog page 55, 3.4 × 1.8 mm land. |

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
rewrites seven footprints and their STEP assemblies. Review generated diffs
before updating any cached schematic symbols.

The stock-derived symbols are adapted from the
[KiCad Libraries team](https://gitlab.com/kicad/libraries/kicad-symbols)
under [CC BY-SA 4.0 with the KiCad library exception](https://www.kicad.org/libraries/license/).
The catalog identifies the original symbol for each adaptation.
