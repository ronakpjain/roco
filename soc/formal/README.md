# Formal verification harnesses

This directory contains the SymbiYosys/Yosys jobs for the SoC. The executable
stack is intentionally split into small pieces:

| Path | Role |
|---|---|
| `jobs.py` | The job table: top module, sources, defines, bounds and CI coverage. |
| `runner.py` | Resolves a job for a mode and builds the `sby`/Yosys commands. |
| `run.py` | CLI: run a job, list jobs, validate the manifest, emit the CI matrix. |
| `run.sh` | Compatibility wrapper for the documented `bash formal/run.sh ...` form. |
| `harness/<domain>/*.sv` | Standalone top modules read directly by Yosys. |
| `checks/<domain>/*.svh` | Monitor fragments textually included inside an RTL module. |
| `checks/common/*.svh` | Shared filters, decoders and state helpers. |

## Two kinds of source files

A **harness** (`harness/.../*.sv`) is a normal SystemVerilog module. It is the
`sby` top, instantiates the real RTL, and drives the environment. Some harnesses
also include checker fragments and contain their own assertions or covers,
especially for fixed program traces; others use only RTL-internal checkers.

A **checker** (`checks/.../*.svh`) is a fragment, not a module. It is included
inside an RTL module under an `ROCO_*_FORMAL` define, for example:

```systemverilog
`ifdef ROCO_SOC_FENCE_FORMAL
  `include "checks/soc/fence.svh"
`endif
```

This is deliberate: the checks need unqualified access to internal DUT signals
(pipeline registers, cache tags, handshake wires). A `bind` module or a
standalone monitor would only see ports, so it could not express the same
property without adding observation ports to production RTL.

The `.svh` name is a reminder that the file is not compiled on its own. Do not
add it to a source list or instantiate it. If a checker only needs another
checker's helpers, include it by its path under `checks/`.

## Adding a job

1. Pick or add a harness under `harness/<domain>/`.
2. Add the checker fragment to an RTL module under a new `ROCO_*_FORMAL`
   define, or reuse an existing group of defines.
3. Add one `Job` entry to `jobs.py`. State the shared sources, the defines,
   the bound, and any `cover`/`prove` overrides. Do not add a branch to the
   runner.
4. Add the job to `CI_CASES` in `jobs.py` if it must gate pull requests. The
   workflow matrix is generated from that table.
5. Run `python3 formal/run.py --check` and at least `bmc`/`prove` for the new
   job. Add a cover witness next to the assertion it motivates.

`python3 formal/run.py --list` prints every job, its top and its CI modes.
`python3 formal/run.py --ci-matrix` lists the individual gated cases.
`python3 formal/run.py --ci-batches` lists the GitHub Actions batches.
Use `python3 formal/run.py --ci-batch NAME` to replay one of them.

## Common commands

```sh
bash formal/run.sh bridge prove
bash formal/run.sh core bmc
COVER_FAST=1 DEPTH=80 bash formal/run.sh soc-fence cover
python3 formal/run.py --list
python3 formal/run.py --check
python3 formal/run.py --ci --mode prove --parallel 4
python3 formal/run.py --local --mode prove --parallel 4
python3 formal/run.py --all --mode prove --parallel 4
```

Modes are `bmc`, `bmc-fast`, `cover` and `prove`. `DEPTH` overrides bounded
runs; `SOLVER` selects the SMT solver; `PROOF_TIMEOUT` bounds `sby`. For
iteration, `ROCO_NO_TRACE=1` suppresses VCD/witness/SMT-C/testbench dumps, so a
failed induction returns at the assertion instead of spending an hour writing
counterexample traces. See [`docs/formal.md`](../docs/formal.md) for the
verification scope and the full job descriptions.

Logs and counterexamples are written under `build/formal/<job>/<mode>/`.
