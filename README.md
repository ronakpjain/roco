# roco

**Ronak's Computer** — a full-stack computer built from scratch around a Lattice
ECP5 FPGA board: KiCad 10 hardware design, a dual-hart RV32IMA+Zve32x SoC in
plain SystemVerilog, a C20-hosted C compiler/assembler/linker targeting it, and
a freestanding supervisor OS capable of compiling and installing its own kernel
in-guest.

The SoC, toolchain, fast C11 functional model, and OS run end-to-end in
simulation today. The Rev B PCB schematics and layout in `pcb/` are still in
early hardware design.

## Highlights

- **Dual-hart RISC-V SoC (`soc/`).** Two five-stage pipelined RV32IMA harts
  with M/S/U privilege, Sv32 virtual memory, coherent write-back D-caches,
  I-caches, a Zve32x vector subset, an AXI4 crossbar, a 96 MHz SDR SDRAM
  controller, SPI flash cold boot, and a UART bootloader — plain SystemVerilog
  below the ECP5 PLL top.
- **Fast functional model (`soc/model/`).** Dependency-free C11 model of the
  software-visible machine for rapid OS bring-up and differential testing
  against Verilator RTL.
- **Formal verification (`soc/formal/`).** SymbiYosys/Yosys RVFI, cache,
  AXI4, SDRAM, and whole-SoC proof and cover jobs gated in CI.
- **From-scratch C toolchain (`cc/`).** Host C++20 compiler (`roco_cc`),
  assembler (`roco_as`), and linker (`roco_ld`) with `-O0`/`-O1`/`-O2`,
  cost-model instruction selection, and Zve32x auto-vectorization. No RISC-V
  GCC or binutils required for normal builds.
- **Self-hosting freestanding OS (`os/`).** Dual-hart S-mode kernel with Sv32
  process isolation, RAM filesystem, interactive shell, modal `vi` editor,
  in-guest C compiler (`cc`), in-guest kernel linker (`ldkernel`), and
  warm-boot / SPI flash installation (`install`, `install -f`).
- **Custom ECP5 carrier (`pcb/`).** KiCad 10 Rev B design for the
  `LFE5U-85F-6BG381C` with 32 MiB SDR SDRAM, 16 MiB SPI NOR flash, FT2232HL
  JTAG/UART, FT232HL FIFO, and USB-A host.

## How the stack fits together

```text
C / ASM source ──▶ cc/ (roco_cc, roco_as, roco_ld) ──▶ ELF / flat .bin / ROCO packet
                                                              │
                                  ┌───────────────────────────┴───────────────────────────┐
                                  ▼                                                       ▼
                     soc/model (fast C11 model)                             soc/ (Verilator / ECP5 RTL)
                                  └───────────────────────────┬───────────────────────────┘
                                                              ▼
                                                  os/ (kernel + rootfs + shell)
```

`cc/` builds RV32 executables for the SoC. `os/` compiles its kernel and user
programs with `roco_cc`/`roco_as`/`roco_ld` and packs them into one flat image
or `ROCO` boot packet that either `soc/model/roco-model`, the Verilator SoC
testbench, or the ECP5 hardware bootloader loads at `0x1000_0000`.

## Requirements

- **Toolchain (`cc/`):** CMake 3.20+, a C++20 compiler, and GoogleTest (for unit
  tests).
- **SoC simulation and lint (`soc/`):** Verilator, Icarus Verilog, Yosys,
  Verible, and Python 3. `nextpnr-ecp5` and `ecppack` are only needed for
  bitstream builds; `riscv64-elf-gcc` is only needed for the official
  `riscv-tests` ISA suite; SymbiYosys (`sby`) and `bitwuzla` are only needed for
  formal checks.
- **OS (`os/`):** Python 3 plus the built `cc/` tools (and `soc/model` or
  Verilator for tests and consoles).
- **PCB (`pcb/`):** KiCad 10.
- **Documentation (optional):** Doxygen (`brew install doxygen` on macOS).

## Quick start

Build the host C toolchain and run its unit tests:

```bash
cmake -S cc -B cc/build
cmake --build cc/build
ctest --test-dir cc/build --output-on-failure
```

Build and verify the OS on the fast C11 SoC model, or launch an interactive
guest shell:

```bash
make -C os test-model     # boot, isolation, console, and workbench checks
make -C os console        # interactive shell over simulated UART (Verilator)
```

Run SoC RTL checks and directed simulations:

```bash
make -C soc               # formatting, syntax, lint, RTL docs, formal manifest
make -C soc test_core     # directed pipeline smoke test
make -C soc test_soc      # full cached SoC + SDRAM + APB regression
make -C soc test_boot     # UART bootloader test in Verilator
```

## Project layout

| Path | Contents |
| --- | --- |
| `pcb/` | `roco_pcb`: KiCad 10 Rev B schematics, PCB layout, libraries, budgets, pin plan, and datasheets. |
| `soc/` | `roco_soc`: Dual-hart RV32 SystemVerilog RTL, Verilator/Icarus testbenches, formal harnesses, ECP5 constraints, and Lattice Diamond flow. |
| `soc/model/` | `roco-model`: Fast standalone C11 functional model of the SoC. |
| `cc/` | `roco_cc`: C++20 C compiler, RV32 assembler, ELF32 linker, target cost model, and GoogleTest suite. |
| `os/` | `roco_os`: Freestanding dual-hart supervisor kernel, RAM filesystem, user programs (`shell`, `vi`, `cc`, `ldkernel`, `mkboot`), and host packaging scripts. |
| `docs/` | Shared Doxygen Awesome theme assets and top-level documentation configuration. |

## Documentation

| Topic | Reference |
| --- | --- |
| Hardware board, schematics, budgets, and pin plan | [roco_pcb](pcb/README.md), [Parts selection](pcb/docs/parts_selection.md), [Power budget](pcb/docs/power_budget.md), [Pin plan](pcb/docs/pin_plan.csv), [Datasheets](pcb/docs/README.md) |
| SoC architecture, ISA, memory map, and boot protocol | [roco_soc](soc/README.md), [Bus architecture](soc/docs/bus.md), [RTL interfaces](soc/docs/interfaces.md), [FPGA timing](soc/docs/timing.md), [RTL style](soc/docs/rtl_style.md) |
| SoC verification and models | [Formal verification](soc/docs/formal.md), [Formal harnesses](soc/formal/README.md), [roco-model](soc/model/README.md), [Lattice Diamond flow](soc/diamond/README.md) |
| C compiler, assembler, and linker | [roco_cc](cc/README.md), [Architecture](cc/docs/architecture.md), [Compiler](cc/docs/compiler.md), [Optimizations](cc/docs/optimizations.md), [Target profile](cc/docs/target.md), [Assembler](cc/docs/assembler.md), [Linker](cc/docs/linker.md), [Testing](cc/docs/testing.md) |
| Operating system, syscalls, shell, and self-hosting | [roco_os](os/README.md) |
| Static HTML theme and regeneration | [Documentation theme](docs/theme.md) |

### Building HTML documentation

With Doxygen installed, every documentation site uses the shared dark sidebar
theme in `docs/theme/`:

```bash
make docs          # top-level overview -> docs/html/index.html
make docs-all      # top-level + soc + cc + os
```

Individual subsystem sites can also be built directly:

```bash
make -C soc docs                        # soc/build/docs/html/index.html
make -C os docs                         # os/build/docs/html/index.html
cmake --build cc/build --target docs    # cc/docs/html/index.html
```
