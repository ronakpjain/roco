# roco-model

`roco-model` is a fast, dependency-free C11 model of the Roco SoC. It is a
functional model of the software-visible machine, intended for quick
bring-up and high-volume differential testing against the Verilator RTL.
It boots bare-metal programs and Roco OS from flat SDRAM images or from a
validated ROCO packet in an optional SPI NOR slot image, and runs until the
image writes `tohost`.

## Browser explorer

Run `make -C soc/model standalone` to freeze the current build into
`soc/model/roco.html`. Double-click that one file in a modern browser,
or copy it to another machine. The engines, programs, styles and diagram
are embedded. Rebuild after changing the RTL or web sources.

In Verilator mode **SoC fabric** shows both harts and all nine crossbar
masters and two targets. Each AXI channel lights on valid: green for a
transfer, purple for backpressure. Click a port or block to browse its
instance. **Signals** searches the whole elaborated hierarchy, including
packed bus fields and indexed memories. Select **+ Pin** to record up to
64 core samples from that point. Hover the waveform to read the values.
The probe reads Verilator storage immediately before the core rising
edge; it does not capture subcycle transitions or both memory clock edges.
The catalog excludes parameters, pointers and optimized-away nets.

**Core datapath** shows a single cycle of the selected
hart. Switch harts with the hart button, or use **Next
retirement** to advance both cores until the selected hart retires an
instruction (up to 10,000 cycles per click). The stage headers show fetch
PC, valid decode/execute/memory packets, and integer writeback. The
drawing groups related signals: unit and wire highlights use control
probes and instruction classes, not individual electrical transitions.
The five paged signal banks below the drawing contain the selected hart's
signal catalog. Select a wire to trace its inputs and destinations, or
use **Wiring** to search across both cores, memory and the SoC fabric.
`web/topology.py` derives static dependencies from Verilator's elaborated
JSON tree. It follows port bindings, assignments and conditional guards,
not runtime sensitization. Arrays and packed fields may share a parent
dependency or have no mapped edge; the signal viewer provides indexed
reads. The drawing shows the lowest array element by default.

**Roco OS** runs the console image in the functional engine and connects
its UART to an embedded xterm.js terminal, so the shell, editor, compiler
and bundled programs are interactive. Its overview samples privilege modes
per hart, process-slot states, trap CSRs and TLB occupancy, and walks Sv32
tables for the current PC or an entered virtual address. The walker reads
guest SDRAM directly; inspection does not fault, fill a TLB entry or update
page-table access bits.

From the repository root, run `make -C soc/model serve` and open
http://127.0.0.1:8080. The web build needs Clang with the `wasm32` target,
`wasm-ld` (LLD), Verilator 5 (tested with 5.054), RISC-V `riscv64-elf` binutils
and Python 3.
`make -C soc/model web` writes a static site to `soc/model/build/web/`.
`make -C soc/model check-web` uses Node to run both WASM engines on the
hello and dual-hart images and check UART, exit codes and SDRAM errors. It
also boots the Roco OS console image and checks the shell, `ps`, `ls` and
`exit` path.

- **Verilator** runs `rtl/roco_soc.sv` with the behavioral SDRAM model
  configured for all 32 MiB. One step clocks the core once and memory
  twice (48/96 MHz ratio). Reset skips the initial SDRAM wait; the cycle
  counter includes it. The stage tiles show fetch request, decode valid,
  ID/EX valid, EX/MEM valid and MEM/WB valid. A stalled stage can stay
  lit. Register values follow the retirement trace.
- **Functional** runs the same C sources as the native model with bus,
  trap and translation probes. One step attempts one instruction. Dashed
  blocks are RTL only. The data panel shows the last bus access in a step.
- In functional mode click a block to see its activity count and last
  active step. This view combines activity across each display frame; pause
  and step for a single sample. Speed sets a target, not simulated MHz.
- Load a flat image linked at `0x10000000` (up to 32 MiB). Both engines
  preload RAM. RTL uses `BOOT_OVERRIDE`, idle UART RX, inactive buttons,
  the board cache geometry, and `sim/spi_nor_model.sv` with a volatile
  1 MiB flash slot. It bypasses cold boot and the board PLL.
  UART displays bytes accepted for transmission, not serial line
  timing. The page runs locally and does not upload binaries.

## What it runs

- One or two RV32 harts with integer registers, `pc`, and a halted flag.
  Hart 0 starts at the loaded image base; hart 1 stays parked until software
  writes its entry address to `0x8000_0110` and releases it at
  `0x8000_0114`.
- A flat binary loaded at `0x1000_0000` by default.
- RV32IMA with M/S/U privilege, CSRs, traps and interrupts, and Sv32 address
  translation with 4 KiB pages and 4 MiB superpages.
- Instruction fetch from SDRAM and byte/half-word/word loads and stores
  through the SDRAM/APB split.
- The APB register bank at `0x8000_0000`, aliased by the low 16 address
  bits: UART, timer compare/pending registers, software interrupt pending
  bits, boot status/base/restart, the hart 1 mailbox, SPI flash, and `tohost`.
- An optional W25Q128 OS-slot model at `0x8000_0200`, backed by a host file
  representing exactly `0x00f0_0000..0x00ff_ffff`. It answers capability
  `0x5246_4c31`, chip select/busy, JEDEC ID (`0x9f`, `ef 40 18`), read
  status (`0x05`), write enable (`0x06`), 4 KiB sector erase (`0x20`),
  page program (`0x02`), and read data (`0x03`). Addresses outside the slot
  are rejected; erase and program complete instantly.
- Shared `mtime`, advanced by exactly one tick per `machine_step()`,
  independent of which hart executed.
- Nonblocking UART input from stdin (with a single EOT at end of input) or
  from a script string, and UART output through a settable sink that defaults
  to stdout. Transmit bytes are never dropped, including NUL.

`tohost` accumulates the exit code by byte strobe and halts both harts.
Code 1 reports `roco-model: PASS exit=1`; any other value reports failure.
Restarting via `0x8000_0108` clears halt/exit state and re-parks hart 1.

## What it deliberately skips

- Instruction and data caches, cache maintenance, and cache hit/miss
  counters.
- AXI4, the crossbar, register slices, and the AXI-to-APB bridge.
- SDRAM controller timing, refresh, bank/row behavior, and clock-domain
  crossing. SDRAM is a flat zero-filled array.
- UART baud timing and FIFO drain timing. `tx_ready` is always set and
  emitted bytes go straight to the sink.
- The UART boot loader, ELF loading, and boot-status sequencing.
- The other 15 MiB of the W25Q128, SPI timing, and erase/program latency.
  The flash controller busy bit and status WIP are always clear. Saving the
  slot file is an ordinary atomic replacement, not a model of NOR power-loss
  behaviour; the hardware remains responsible for publishing its header last.
- Vector instructions.

## Fidelity gate

The model is only as good as its agreement with the RTL. Differential
testing against the Verilator SoC simulation is the fidelity gate for every
functional change: run the same image on both, compare architectural
effects, UART output, timer reads, `tohost` exit codes, and hart scheduling.
The fast model is not a replacement for the RTL simulation; it is a search
and regression engine that the RTL result validates.

## Build, run, and test

```sh
make                 # builds ./roco-model
make check           # runs the hello fixture and the flash unit test
./roco-model --bin hello.bin
```

Command line:

```text
roco-model [--bin FILE] [--flash FILE] [--base ADDR] [--max-steps N]
           [--trace] [--uart-boot]
```

- `--bin FILE` names a raw flat binary.
- `--flash FILE` attaches a raw 1 MiB flash OS-slot image. A missing file
  starts erased and is only created when an erase or program changes it.
- `--base ADDR` is the flat-binary SDRAM load address (default
  `0x10000000`).
- `--uart-boot` bypasses the flash cold-boot attempt and uses `--bin`.
- `--max-steps N` stops after `N` attempted instructions (default unlimited).
- `--trace` prints `pc`, instruction word, `mtime`, and hart per step to
  stderr.

At least one of `--bin` and `--flash` is required. Without `--uart-boot`, a
present `--flash` slot is tried first: the ROCO header at slot offset zero
must declare base `0x10000000`, a payload of at most `0x80000` bytes, and a
matching CRC-32. A blank or invalid slot falls back to `--bin`. With only
`--flash`, a valid installed slot boots without any other artifact, which
exercises the persistent `install -f` then cold-restart path.

The process exits 0 on a `tohost` PASS and 1 otherwise. A changed flash slot
is saved to its backing file before exit. Results are printed to stderr, so
guest UART output on stdout stays clean.

The fixture is `tests/asm/hello.S`. `make check` assembles it
with `riscv64-elf-as` when available, otherwise writes the same instruction
stream directly, then runs:

```sh
./roco-model --bin hello.bin --max-steps 10000
```

Expected guest output is `HI` followed by a newline; stderr ends with
`roco-model: PASS exit=1`.

## Layout

- `include/roco_model/arch.h` - `misa`, trap causes, CSR numbers, memory map.
- `include/roco_model/hart.h` - per-hart registers, CSRs, and TLB state.
- `include/roco_model/machine.h` - `machine_t`, bus/devices, and the model's
  internal interfaces.
- `src/ram.c`, `src/bus.c`, `src/uart.c`, `src/timer.c`, `src/boot.c`,
  `src/flash.c`, `src/machine.c`, `src/main.c` - the machine side.
- `src/hart.c`, `src/decode.c`, `src/exec_*.c`, `src/mmu.c` - instruction
  execution, traps, and translation.
- `tests/flash_test.c` - directed flash MMIO, save/reload, and cold-boot
  checks, run by `make check`.

This directory is standalone; it does not modify or depend on
`soc/Makefile` or `os/Makefile`.
