# roco

**Ronak's Computer** — a Lattice ECP5-based computer board. Early hardware design; schematics and PCB layout are incomplete.

## Layout

```text
pcb/                 roco_pcb: KiCad 10 hardware project
├── roco_pcb.kicad_pro
├── roco_pcb.kicad_sch
├── roco_pcb.kicad_pcb
├── *.kicad_sch      Hierarchical schematic sheets
├── libraries/       Symbols, footprints, and 3D models
└── docs/            Design notes, budgets, pin plan, and datasheets
soc/                 roco_soc: dual-hart RISC-V SoC for ECP5
cc/                  roco_cc: C compiler, assembler, and linker
os/                  roco_os: freestanding supervisor kernel and user programs
```

The toolchain builds RV32 executables for the SoC. The OS build packages
its kernel and user programs into one image that the SoC's UART bootloader
can load in simulation or on a board. Open the
[PCB project](pcb/roco_pcb.kicad_pro) in KiCad 10.

## Documentation

- [Parts selection](pcb/docs/parts_selection.md)
- [Power budget](pcb/docs/power_budget.md)
- [Pin plan](pcb/docs/pin_plan.csv)
- [roco_soc](soc/README.md)
- [roco_cc toolchain](cc/README.md)
- [roco_os kernel and user environment](os/README.md)
- [Datasheets](pcb/docs/datasheets/) and [sources](pcb/docs/datasheet_sources.csv)

With Doxygen installed, `make -C soc docs` and `make -C os docs` generate
HTML at `soc/build/docs/html/index.html` and `os/build/docs/html/index.html`,
respectively.
