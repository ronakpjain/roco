# Testing

Unit tests use GoogleTest and require no simulator. They cover the encoder,
the ELF object layer, assembler behavior, linker placement and relocation
handling, and the C frontend and backend.

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

## Current coverage

| Suite | Focus |
| --- | --- |
| `isa_test` | register/CSR parsing, encodings, immediate patching, ranges |
| `elf_test` | object round trips, executable program headers, malformed input |
| `assembler_test` | instructions, pseudoinstructions, labels, data, atomics, vectors, errors |
| `linker_test` | cross-object symbols, absolute and PC-relative relocations, bss bounds, call pairs, errors |
| `compiler_test` | preprocessing, typedefs, expression/control-flow codegen, globals, arrays, strings, diagnostics, `-O1`/`-O2` transformations, local register allocation, volatile/address-taken storage, cache-line global alignment, cost-model selection, generated assembly assembling cleanly |
| `sequence_cost_test` | instruction classification, minimum issue cost, and pseudo-instruction expansion |
| `target_test` | default costs, `key=value` cost files, cache geometry, overrides, and compiling at every optimization level |

Assembler tests check exact machine words against LLVM `llvm-mc` encodings
for the supported forms, including the roco vector subset. Rejection tests
cover unsupported vector configurations, masked operations, 64-bit
atomics, bad immediates, duplicate labels, and unresolved local symbols.

## Cycle benchmark

Cycle count is the primary compiler performance metric. The `cycles` target
compiles the C end-to-end programs at `-O0`, `-O1`, and `-O2`, runs each one on
the real core testbench, checks for `tb_core: PASS`, and prints the measured
cycles:

```bash
cmake --build build --target cycles
```

Like the CPU integration tests, this target is registered at CMake
configure time and needs `vvp` and a built core testbench.

## CPU integration

The `tests/e2e` program exercises startup, `.bss` clearing, loads,
stores, branches, and the `tohost` halt path through the real core
testbench. The sequence is:

1. assemble `start.S` and `main.S` with `roco_as`;
2. link with `roco_ld` and emit a word image;
3. run `soc/build/tb_core.vvp +hex=...` and require `PASS`.

CMake registers `cpu_smoke`, `cpu_smoke_c`, and `cpu_smoke_c_o2` only
when `vvp` and the Icarus testbench exist at configure time. From `cc/`,
build the testbench first and reconfigure even if the host tools are
already built:

```sh
make -C ../soc build/tb_core.vvp
cmake -S . -B build
cmake --build build
ctest --test-dir build -L cpu --output-on-failure
```

`ctest --test-dir build -N` lists the registered tests.

`cpu_smoke_c` does the same from a C source file: `roco_cc` emits
assembly, `roco_as` creates an object, `roco_ld` links it with the C
startup, and the core testbench must print `PASS`. It compiles at `-O0`;
`cpu_smoke_c_o2` repeats the run at `-O2` with arithmetic, unrolled, inlined,
and auto-vectorized workloads. The end-to-end sources are `main.c`,
`features.c`, `optimized.c`, `counted.c`, and `vector.c`. The counted-loop
test checks aliased dot products, subtraction, bitwise operations and tail
sentinels. The vector source runs as
scalar code at `-O0`/`-O1` and uses the Zve32x add/reduction loops at `-O2`. The CPU's `test_vector_c`,
`test_boot`, and `test_hello` targets use the same compiler, assembler, and
linker path. The SoC Makefile defaults `ROCO_CCFLAGS` to `-O0` so directed
hardware tests exercise the exact unoptimized instruction pattern; pass
`ROCO_CCFLAGS=-O2` to build an optimized variant. Directed core/SoC tests
and the full UART boot simulation default to Verilator. The official ISA
suites and several unit tests use Icarus. `test_boot` uses a minimal UART
image for a fast bootloader check; `test_hello` runs the full demo.

## Documentation

```bash
cmake --build build --target docs
```

The generated HTML lands in `docs/html/index.html`. Doxygen warnings are
written to `docs/doxygen-warnings.log`; the build intentionally does not
fail on warnings so local documentation work stays fast.
