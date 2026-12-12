# roco_cc

A C toolchain for the roco_cpu RV32 CPU in `../soc`, written from scratch
in C++20. The host programs build with a normal desktop compiler;
everything they emit targets the FPGA CPU. No binutils, GCC runtime, or
external assembler is required.

```text
hello.c   -> roco_cc -> hello.s
hello.s   -> roco_as -> hello.o
hello.o   -> roco_ld -> hello.elf + hello.bin + hello.hex
```

## Status

| Component | State |
| --- | --- |
| RV32 instruction encoder | complete |
| `roco_as` assembler | RV32IMA, Zicsr, Zifencei, and roco's vector subset |
| ELF32 objects | reader and writer complete |
| `roco_ld` linker | fixed-layout ELF executable, binary, and hex output |
| `roco_cc` C compiler | preprocessor, typedefs, types, pointers, arrays, functions, control flow; `-O0`/`-O1`/`-O2` with leaf frames, peepholes, inlining, small-loop unrolling, cost-model selection, and Zve32x auto-vectorization |

The assembler accepts the standard RV32 encodings and rejects instructions
the roco RTL does not implement. See the [target profile](docs/target.md)
for the exact support boundary and RTL behavior.

## Build

Requires CMake 3.20+, a C++20 compiler, and system GoogleTest for tests.
Doxygen is optional and only needed for documentation.

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
cmake --build build --target docs   # docs/html/index.html
cmake --build build --target cycles # C e2e cycle counts
```

On macOS: `brew install googletest doxygen`.

## Usage

```bash
./build/roco_cc -E -o hello.i hello.c   # preprocessed source
./build/roco_cc -S -o hello.s hello.c   # default -O0
./build/roco_cc -O2 -S -o hello.s hello.c
./build/roco_cc -O2 --cost-model targets/roco_soc.costs -S -o hello.s hello.c
./build/roco_as -o hello.o hello.s
./build/roco_ld -o hello.elf --hex hello.hex hello.o
```

`-O0` is the default and keeps hardware-directed tests predictable.
`-O1` adds local scalar cleanups, leaf parameter temporaries, frame
elision, loop rotation, local register allocation to `s2`-`s11`,
cache-aware global layout, and the peephole/liveness pass. `-O2` uses the
configurable [target cost model](targets/roco_soc.costs) to choose shift/add
sequences instead of multiply/divide for constants, address scaling, and
pointer differences, then adds tiny-leaf inlining, small constant-loop
unrolling, nested constant-index folding, and auto-vectorization of counted
add and reduction loops with the roco Zve32x subset. See the
[optimization reference](docs/optimizations.md).

The assembler accepts labels, numeric local labels, data directives,
pseudoinstructions, ELF sections, and the relocation forms needed by the
compiler. See the [compiler reference](docs/compiler.md), the
[assembler reference](docs/assembler.md), and the
[linker reference](docs/linker.md).

## Layout

| Path | Contents |
| --- | --- |
| `include/roco/` | public object, ELF, ISA, and assembler interfaces |
| `src/compiler/` | C lexer, parser, types, AST, and code generator |
| `src/assembler/` | assembly lexer, instruction table, sections, and parser |
| `src/elf/` | ELF32 reader and writer |
| `src/linker/` | linker layout, symbols, and relocations |
| `src/` | public entry points and command-line drivers |
| `targets/` | Target cost model files for `-O2` |
| `tests/` | GoogleTest unit tests |
| `docs/` | architecture, target, assembler, linker, hardware, optimization, and testing notes |
| `Doxyfile` | documentation build |

## Design

The pipeline keeps a narrow, inspectable object format between stages:

1. The assembler parses one source file into sections, symbols, and
   relocations.
2. The ELF writer emits a standard ELF32 little-endian RISC-V object.
3. The linker resolves symbols, applies relocations, places sections at the
   roco SDRAM load address, and emits ELF, flat, and hex images.

The assembler does not silently accept unsupported instructions or
relocations. Unimplemented vector forms and 64-bit atomics fail with a
diagnostic instead of producing code that traps on hardware.

See [architecture](docs/architecture.md) for the component view and
[testing](docs/testing.md) for the verification strategy.

## Documentation

| Topic | Reference |
| --- | --- |
| Pipeline stages and component boundaries | [Architecture](docs/architecture.md) |
| Supported C subset and code generation | [Compiler](docs/compiler.md), [Optimizations](docs/optimizations.md) |
| RV32 support boundary and hardware costs | [Target profile](docs/target.md) |
| Assembly syntax, relocations, and ELF layout | [Assembler](docs/assembler.md), [Linker](docs/linker.md) |
| Unit tests, e2e suites, and cycle benchmarks | [Testing](docs/testing.md) |

With Doxygen installed, `cmake --build build --target docs` generates the HTML
reference in `docs/html/index.html`.
