# roco

`roco` is a Lattice ECP5 computer built across four subprojects: a KiCad 10
carrier board (`pcb/`), a dual-hart RV32IMA SoC (`soc/`), a host C++20 C
toolchain (`cc/`), and a freestanding supervisor operating system (`os/`).

The toolchain, SoC RTL, C11 functional model, and OS run together in simulation
today. The Rev B schematics and PCB layout in `pcb/` are incomplete.

[Build and run](#build-and-run) · [System overview](#system-overview) ·
[Verification](#verification) · [Layout](#layout) · [Documentation](#documentation)

## System overview

- **SoC (`soc/`).** Two five-stage pipelined RV32IMA harts with M/S/U privilege,
  Sv32 virtual memory, 2 KiB I-caches, coherent 4 KiB write-back D-caches, a
  Zve32x vector subset, an AXI4 crossbar, a 96 MHz SDR SDRAM controller, an APB4
  peripheral bridge, SPI flash cold boot, and a UART packet bootloader. Plain
  SystemVerilog below `rtl/roco_top.sv` (the ECP5 PLL wrapper).
- **Functional model (`soc/model/`).** Standalone C11 model of the
  software-visible machine (dual harts, RV32IMA, Sv32, flat SDRAM, APB
  peripherals, and the W25Q128 OS flash slot) for fast OS iteration and
  differential testing against Verilator RTL.
- **C toolchain (`cc/`).** Host-compiled C++20 C compiler (`roco_cc`),
  assembler (`roco_as`), and linker (`roco_ld`) targeting RV32IMA, Zicsr,
  Zifencei, and the SoC's Zve32x subset. Supports `-O0`/`-O1`/`-O2`, a target
  cost model (`targets/roco_soc.costs`), and counted-loop auto-vectorization.
  No RISC-V GCC or binutils are needed for normal SoC or OS builds.
- **Operating system (`os/`).** Freestanding dual-hart S-mode kernel with Sv32
  user isolation, a 2 MiB RAM filesystem, an interactive shell, a modal `vi`
  editor, an in-guest C compiler (`cc`), an in-guest kernel linker (`ldkernel`),
  and warm-boot / SPI flash installation (`install`, `install -f`).
- **Hardware (`pcb/`).** KiCad 10 Rev B design for an `LFE5U-85F-6BG381C` with
  32 MiB SDR SDRAM, 16 MiB SPI NOR flash, FT2232HL (JTAG + UART), FT232HL
  (synchronous FIFO), and a full-speed USB-A host port.

Programs compile with `roco_cc`, assemble with `roco_as`, and link with
`roco_ld` at the SDRAM base `0x1000_0000`. The OS build packages its kernel and
rootfs manifest into a flat binary or a CRC-checked `ROCO` boot packet that runs
on `roco-model`, in the Verilator SoC testbench, or over UART/SPI flash on the
board.

## Requirements

- **Toolchain (`cc/`):** CMake 3.20+, a C++20 compiler, and GoogleTest for unit
  tests (`brew install cmake googletest` on macOS).
- **SoC simulation and lint (`soc/`):** Verilator, Icarus Verilog, Yosys,
  Verible, and Python 3. Optional: `nextpnr-ecp5` and `ecppack` for bitstreams,
  `sby` and `bitwuzla` (OSS CAD Suite) for formal proofs, and `riscv64-elf-gcc`
  only for the official `riscv-tests` ISA suite.
- **OS (`os/`):** Python 3 and the built `cc/` binaries, plus `soc/model` or
  Verilator for tests and consoles. `pyserial` is needed only when uploading
  over a serial port with `soc/scripts/boot.py`.
- **PCB (`pcb/`):** KiCad 10.
- **Documentation (optional):** Doxygen (`brew install doxygen` on macOS).

## Build and run

Build the host C toolchain and run its unit tests:

```sh
cmake -S cc -B cc/build
cmake --build cc/build
ctest --test-dir cc/build --output-on-failure
```

Build the OS and run its boot, isolation, console, and workbench tests on the
fast C11 model:

```sh
make -C os test-model
```

Boot the interactive shell in Verilator (or pipe commands over stdin):

```sh
make -C os console
```

At the `roco_os> ` prompt you can launch background jobs (`run countdown &`),
edit files with `vi`, compile C programs in-guest (`cc /tmp/hello.c /tmp/hello`),
or run the self-hosting and in-guest kernel install flows (`make -C os
selfhost-console`, `make -C os kernel-console`). See
[roco_os](os/README.md) for the full command set and syscall ABI.

Run SoC RTL formatting/lint/manifest checks and directed simulations:

```sh
make -C soc               # format_check, syntax, lint, docs_check, formal_check
make -C soc test_core     # directed pipeline smoke test
make -C soc test_soc      # cached SoC, AXI4, SDRAM, and APB regression
make -C soc test_boot     # UART bootloader test in Verilator
make -C soc test_flash    # SPI flash cold boot and UART recovery
```

## Verification

- **SoC simulation:** Directed pipeline, MMU/Sv32, SDRAM, D-cache, SMP, atomic
  MMIO, vector, UART boot, and SPI flash suites run under Verilator and Icarus
  Verilog; `riscv-tests` `rv32ui` passes 41/41 on the bare core and through the
  cached SoC (`ma_data` excluded because misaligned accesses trap by design).
- **Formal verification:** SymbiYosys/Yosys RVFI, cache, AXI4, SDRAM, and
  whole-SoC jobs are defined in `soc/formal/jobs.py` and gated in GitHub
  Actions (`.github/workflows/formal.yml`). See
  [formal verification](soc/docs/formal.md) for exact proof and cover scope.
- **Toolchain:** GoogleTest unit tests cover the ISA encoder, assembler, ELF32
  reader/writer, linker, target cost model, and compiler, alongside C end-to-end
  and cycle-count checks (`cmake --build cc/build --target cycles`).
- **OS:** `make -C os test` and `make -C os test-model` verify dual-hart boot,
  Sv32 user/supervisor isolation, shell transcripts, compiler self-hosting
  (`cc1 == cc2`), in-guest kernel relinking, and persistent SPI flash cold boot
  (`make -C os test-kernel-flash-rtl`).
- **CI:** `.github/workflows/toolchain.yml` builds `cc/` from source and runs
  its unit and CPU smoke tests; `.github/workflows/os.yml` rebuilds `cc/` from
  source, compiles and validates the OS images with those fresh tools, and
  runs the model checks and `make -C os test-model` boot/workbench suite;
  `.github/workflows/explorer.yml` builds, checks, and freezes
  `soc/model/roco.html` with Emscripten 7.0.5 and prebuilt Verilator 5.054,
  then publishes it on master as the immutable prerelease tag
  `explorer-<full-sha>`.
- **Hardware:** `soc/constraints/roco.lpf` targets the `LFE5U-85F-6BG381C`;
  routed timing is tracked in [FPGA timing notes](soc/docs/timing.md) and
  `.github/workflows/timing.yml`. The Rev B PCB has not been fabricated or
  brought up yet.

## Layout

| Path | Contents |
| --- | --- |
| `pcb/` | KiCad 10 Rev B schematics, PCB layout, libraries, budgets, pin plan, and datasheets. |
| `soc/` | Dual-hart RV32 SystemVerilog RTL, Verilator/Icarus testbenches, formal harnesses, ECP5 constraints, and Lattice Diamond flow. |
| `soc/model/` | Standalone C11 functional model (`roco-model`). |
| `cc/` | C++20 C compiler, RV32 assembler, ELF32 linker, target cost model, and GoogleTest suite. |
| `os/` | Freestanding dual-hart supervisor kernel, RAM filesystem, user programs, and host packaging/test tools. |
| `docs/` | Shared Doxygen Awesome theme assets and top-level documentation config. |

## Documentation

| Topic | Reference |
| --- | --- |
| Board schematics, parts, power budget, and pin plan | [roco_pcb](pcb/README.md), [Parts selection](pcb/docs/parts_selection.md), [Power budget](pcb/docs/power_budget.md), [Pin plan](pcb/docs/pin_plan.csv), [Datasheets](pcb/docs/README.md) |
| SoC architecture, ISA, memory map, and boot protocol | [roco_soc](soc/README.md), [Bus architecture](soc/docs/bus.md), [RTL interfaces](soc/docs/interfaces.md), [FPGA timing](soc/docs/timing.md), [RTL style](soc/docs/rtl_style.md) |
| Formal proofs, functional model, and Diamond flow | [Formal verification](soc/docs/formal.md), [Formal harnesses](soc/formal/README.md), [roco-model](soc/model/README.md), [Lattice Diamond](soc/diamond/README.md) |
| C compiler, optimizations, assembler, and linker | [roco_cc](cc/README.md), [Architecture](cc/docs/architecture.md), [Compiler](cc/docs/compiler.md), [Optimizations](cc/docs/optimizations.md), [Target profile](cc/docs/target.md), [Assembler](cc/docs/assembler.md), [Linker](cc/docs/linker.md), [Testing](cc/docs/testing.md) |
| Kernel, filesystem, syscalls, shell, and self-hosting | [roco_os](os/README.md) |
| Doxygen theme and regeneration | [Documentation theme](docs/theme.md) |

With Doxygen installed, `make docs` generates the top-level HTML site at
`docs/html/index.html`, and `make docs-all` builds all four sites (`docs/`,
`soc/build/docs/`, `cc/docs/`, and `os/build/docs/`).
