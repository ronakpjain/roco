# roco-model

`roco-model` is a fast, dependency-free C11 model of the Roco SoC. It is a
functional model of the software-visible machine, intended for quick
bring-up and high-volume differential testing against the Verilator RTL.
It boots bare-metal programs and Roco OS from flat SDRAM images and runs
until the image writes `tohost`.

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
  bits, boot status/base/restart, the hart 1 mailbox, and `tohost`.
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
make check           # assembles and runs the hello fixture
./roco-model --bin hello.bin
```

Command line:

```text
roco-model --bin FILE [--base ADDR] [--max-steps N] [--trace]
```

- `--bin FILE` is required and names a raw flat binary.
- `--base ADDR` is the SDRAM load address (default `0x10000000`).
- `--max-steps N` stops after `N` attempted instructions (default unlimited).
- `--trace` prints `pc`, instruction word, `mtime`, and hart per step to
  stderr.

The process exits 0 on a `tohost` PASS and 1 otherwise. Results are printed
to stderr, so guest UART output on stdout stays clean.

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
  `src/machine.c`, `src/main.c` - the machine side.
- `src/hart.c`, `src/decode.c`, `src/exec_*.c`, `src/mmu.c` - instruction
  execution, traps, and translation.

This directory is standalone; it does not modify or depend on
`soc/Makefile` or `os/Makefile`.
