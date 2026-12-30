# Formal verification

From `soc/`, install Yosys, `yosys-smtbmc`, and Bitwuzla. The core harness uses
reference instruction models from [riscv-formal](https://github.com/YosysHQ/riscv-formal):

```sh
git clone https://github.com/YosysHQ/riscv-formal /tmp/riscv-formal
git -C /tmp/riscv-formal checkout c992aa61fdfe0846c5ed90324c596202a1c69b76
export RISCV_FORMAL_DIR=/tmp/riscv-formal
bash formal/run.sh core bmc
bash formal/run.sh core cover
```

`DEPTH` sets the number of solver time steps; `SOLVER` selects another
SMT solver. Logs,
SMT models, and counterexample/cover VCDs are under
`build/formal/<job>/<mode>/` by default.
BMC checks the selected number of steps from reset, not arbitrary execution
length. Cover checks that interesting cases are reachable; it does not prove
correctness. With SymbiYosys installed, `bmc-fast` runs the same bounded
assertions via ABC's bit-level `bmc3` engine; use `DEPTH` to set the bound.

### Runner and harness layout

`formal/jobs.py` is the single source of truth for every job: top module,
sources, preprocessor defines, parameters, bounds and CI coverage.
`formal/runner.py` turns a job into an `sby` configuration or a direct
Yosys/SMTBMC invocation. `formal/run.py` is the CLI and `formal/run.sh` is a
compatibility wrapper. Use `python3 formal/run.py --list` to inspect jobs,
`--check` to validate the manifest, `--ci-matrix` for the individual cases,
`--ci --parallel 4` to replay exactly the gated jobs, `--local --parallel 4`
for the documented local-only set, and `--all --parallel 4` to sweep every
job. A job can set its own `proof_timeout`; `PROOF_TIMEOUT` still overrides it
for a local run.

Standalone tops live in `formal/harness/<domain>/` as `.sv` modules. Monitor
fragments live in `formal/checks/<domain>/` as `.svh` files and are included
inside an RTL module under an `ROCO_*_FORMAL` define, because they observe
internal signals that are not part of the module ports. See
[`formal/README.md`](../formal/README.md) for the model and for the checklist
to add a job or a checker. This keeps the job table declarative and stops
checker names, include paths and CI entries from drifting apart.

### Continuous integration

The [SoC formal verification workflow](https://github.com/ronakpjain/roco/blob/master/.github/workflows/formal.yml)
checks SoC changes on pull requests and pushes to `master` and `ci/**`. Each
case uses `prove` (unbounded safety), `bmc` or `bmc-fast`
(bounded, with an explicit depth), or `cover` (reachability of the states its
assertions need). CI pins OSS CAD Suite and the upstream ISA model revision,
and uploads solver logs and any counterexample VCDs.

The automatic gate is the `CI_CASES` table in `soc/formal/jobs.py`. A planning
job runs `python3 soc/formal/run.py --ci-batches` and feeds that JSON to the
verification matrix. Short cases share a runner and tool installation; the
longest checks run independently. To replay a batch from `soc/`, use
`python3 formal/run.py --ci-batch NAME`. The gate runs component proofs,
bounded core checks, and selected covers.
Whole-SoC `soc-*` formal jobs are local-only while their harnesses are updated
for SMP and the SDRAM clock crossing. `xbar prove` and `bridge-invariant prove`
close locally but are not gated. `core-gpr` and `core-gpr-storage` are gated
`smtbmc bitwuzla` k-induction proofs, not PDR. The gated `xbar cover`,
`core-atomic bmc-fast`, and `core bmc-fast` checks remain bounded checks, not
replacements for unbounded proofs. Recent MMIO work did remove the owner-aware
`psel`/master-ready assertion because it is not inductive with the registered
crossbar state; that relation is currently unverified. Use the commands below
to reproduce the gated set.

The simulation regressions share a single build directory for `test_core`,
`test_soc`, `test_boot`, `test_dcache` and `test_atomic_mmio`, using the
toolchain built from the same commit. `test_boot` includes parser restart and two-image
cache-coherence reload. `test_soc` includes the cached/uncached
instruction-fetch boundary regression. `test_atomic_mmio` checks that an
uncached atomic returns the peripheral's old value and writes exactly once.
Program failures, timeouts and SDRAM model errors fail the test process and
the CI job. Compiler-only changes need the simulation regressions, not the
RTL proofs.

### Local-only status

`python3 formal/run.py --local --mode prove --parallel N` runs the documented
local obligations. The core-domain whole-SoC jobs (`soc-control`, `soc-fence`,
`soc-gpr`, `soc-gpr-forward`, `soc-trap`, `soc-a`, `soc-v`, `soc-m`, `soc-pc`,
`soc-ram`) are green. `soc-mmio-bmc` is a bounded, asserted MMIO run that
forces the GPIO/exit program to retire; full `soc-mmio prove` remains a local
experiment. The D-cache caller-ownership job and the `soc-*-memory`
data-coherence family remain local experiments. The mem-side AXI and pin
checkers now sample `clk_mem`/`rst_mem` in integrated jobs, but SymbiYosys's
`formalff -clk2ff` pass assumes one implicit global clock and collapses all
clocked flip-flops onto it. The SoC model therefore still does not compose two
independent clock domains: a minimal two-counter BMC test cannot distinguish
`clk` from `clk_mem` under this flow. The integrated SDRAM checker uses the
single-clock `tb_soc` reset contract: `rst_mem == rst` on every step.
Either input can initiate a new shared epoch at any time. This excludes
the artificial core-only reset that cleared the native memory model while
the pin model retained a previous write. The board's separate synchronizers
and their relative release timing still need multi-clock verification.
The cache data/coherence watchers are enabled only on hart 0. The backing
model observes both harts' writebacks but does not track private dirty data
inside hart 1. These jobs stay out of the automatic gate
until those boundaries are modeled.

### Unbounded safety proofs

Install [SymbiYosys](https://github.com/YosysHQ/sby) and Yosys's ABC executable.
The APB bridge and AXI crossbar contracts use ABC's property-directed
reachability (PDR). The crossbar job has a 900-second local budget and closes
in a few minutes on the development machine; it remains outside the automatic
gate to preserve CI margin:

```sh
bash formal/run.sh bridge prove
bash formal/run.sh xbar prove
```

The core's retirement-accounting contract also passed unbounded:

```sh
bash formal/run.sh core-accounting prove
```

This uses the same RV32I environment as `core`, but only checks that normal
retirement and synchronous exceptions are mutually exclusive, the normal RVFI
instruction and PC match the commit trace, exceptions have no reported register
or memory writes, and the 64-bit order counter starts at zero and advances
exactly once per event. It also checks that a pending synchronous trap cannot
have a valid EX/MEM packet. It does not compare architectural values against the
ISA model. Use `core-isa prove` for the unbounded scalar ISA check: it adds
invariants that the original `core prove` PDR job lacks. PDR is not limited by
`DEPTH`. `PROOF_TIMEOUT` defaults to 300 seconds; a timeout is inconclusive.
Proof logs and any counterexample are under the job's `prove/`
directory. `SOLVER` selects the SMT solver for k-induction or witness
reconstruction for PDR, not the PDR engine itself. `SBY` can override the SymbiYosys executable path.

A `PASS` proves the harness assertions for all reachable states under its
assumptions. It does not widen the instruction or protocol scope, or prove
forward progress under arbitrary stalls.

### Cover reachability

Every job has a `cover` mode, and the workflow gates it wherever the search
finishes quickly. A `cover` statement sits next to the assertion it motivates
and names the state that assertion needs: an owned lookup, the watched word
crossing the fabric, a fence phase, a rejected burst, a diverted fetch. A
cover run fails when any statement is unreached, so an antecedent that has
quietly become contradictory or unreachable breaks CI instead of leaving a
proof that passes vacuously. Cover runs prove reachability only, never
correctness, and they assume nothing: an unreached statement is either a real
gap in the property or a bound that is too small.

The larger RVFI cover searches are the same trade-off: `core-memory`,
`core-atomic`, `core-m-stream`, `core-irq` and `core-isa-stall` reach their
witnesses only past the bound a shared runner can afford, so their cover runs
stay local (`bash formal/run.sh <job> cover`, with `DEPTH` when the default is
short).

The whole-SoC k-induction jobs are the bigger exception: their traffic needs
the SDRAM power-up sequence and a boot image, and the unrolled whole-SoC model
is too large for a word-level solver to search that deep. Their checks stay
available at full depth from the command line:

```sh
DEPTH=600 bash formal/run.sh soc-fence cover
COVER_FAST=1 DEPTH=80 bash formal/run.sh soc-fence cover
```

The second form skips the boot image, shortens SDRAM power-up and uses
two-line caches, which brings the same CPU traffic inside a bound the solver
can unroll.

`soc-mmio-memory` checks the SoC-level data path locally. Its `bmc-fast`
assertions require the CPU store at the pins, the refetch and refill
after FENCE.I, and the halt within the 420-cycle deadline, so those states
are reachable rather than assumed. Its own cover run witnesses the same
events explicitly and takes a few minutes:

```sh
bash formal/run.sh soc-mmio-memory cover
```

UART boot, restart and cache maintenance remain covered by the simulation
matrices.

## Whole-SoC control safety (unbounded)

```sh
bash formal/run.sh soc-control prove
```

K-induction passes on `roco_soc` with its default parameters, no internal
cutpoints, an initially asserted reset, and otherwise unconstrained external
inputs and subsequent resets. The assertions cover CPU release after boot,
retirement suppression during halt or core reset, APB setup/access sequencing
and stalled payload stability, UART MMIO FIFO side effects, and syscon
exit-code byte merges, halt and restart ordering.
`make test_atomic_mmio` holds the bench contract that an uncached atomic reads
the old value and writes exactly once. The small induction depth is not an
execution bound. These are selected control invariants, not an architectural
refinement proof of every path through the SoC.

## Whole-SoC FENCE.I ordering (unbounded)

```sh
bash formal/run.sh soc-fence prove
```

On the actual `roco_soc` at default parameters, with only initial reset
assumed, a retiring FENCE.I must have reached the real fence-completion
signal. Independent history tracks the ordering from the request through
D-cache flush completion, SDRAM controller readiness, and I-cache
invalidation. A pending fence request blocks retirement and both CPU data
lookup and commit. Every D-cache dirty bit is clear when flush completes;
every I-cache line is invalid and no cache hit is delivered after the
invalidation, including while an old refill drains. Checks of the live
pipeline flags connect the instruction encoding to the handshake.

The same sequencer handles UART boot restart. Unbounded assertions check that
the CPU stays in reset and boot writes are blocked during maintenance, dirty
flush completes before the controller drain and I-cache invalidation, and the
D-cache is idle before its metadata reset. Old I-cache refills drain using
the invalidation protocol; their stalled requests are not canceled. Boot
writes after a restart require completed cleaning and invalidation history.
These checks also run in `soc-ram` and `soc-sdram-memory`.

`make test_boot_reload` (also part of `make test_boot`) uploads two different
images at the same address. The first leaves dirty data and restarts without
FENCE.I. The second checks replacement instruction/data visibility and
preservation of a dirty word outside the upload. It reproduced stale first-
image instruction execution before the restart-maintenance fix.

This job isolates control and cache metadata. `soc-fence-memory` below
composes the stored data through the actual I-cache response. Extending that
result through the fetch queue and architectural instruction retirement
remains a separate obligation.

## Whole-SoC SDRAM AXI ingress (unbounded)

```sh
bash formal/run.sh soc-ram prove
```

The actual `roco_soc` with normal boot and default geometry checks the
SDRAM slave-side ingress composition. The internal I-cache, D-cache, boot and
PTW channel shapes and the crossbar slave-port owner/stability contracts are
assumed at this boundary; they are discharged by the cache unit jobs, the
`xbar` proof and the adapter/controller jobs. Under those contracts the job
asserts that the real AR/AW wires carry aligned, 32-bit INCR bursts inside the
SDRAM window and one row, that boot restart cannot overlap a boot write, and
that instruction responses keep the address and region of the preceding
lookup. WLAST and downstream beat counts are owned by the crossbar and
`sdram-*` contracts; caller ownership is the next section.

The CPU packet-ownership assertions, including the physical word address and
the SDRAM/MMIO selection retained across a live MEM packet, run in
`soc-dcache-client` below. They discharge the AXI input assumptions of
`sdram-memory` on the real slave wires. The complete CPU data-port contract is
composed in `soc-dcache-memory`.

Physical instruction responses retain the address and region selection of
the preceding lookup, even when the next speculative request crosses out of
SDRAM. Validity and data must come from that earlier request's cached or
uncached response path. `sw/tests/fetch_boundary.S`, run by `make test_soc`,
stores and fences an instruction at `0x11fffffc`, executes it, then checks the
illegal-instruction trap at `0x12000000`. It reproduced a dropped final cached
instruction when the response mux used the current request's region.

## Whole-SoC SDRAM memory coherence (unbounded)

```sh
bash formal/run.sh axi-cdc-writes prove
bash formal/run.sh axi-cdc-writes cover
bash formal/run.sh soc-sdram-memory prove
```

`axi-cdc-writes` checks the actual bridge with independent address and data
backpressure. It compares the accepted payloads with the request toggles and
downstream outputs. The cover cases stall each channel while the other drains.

`soc-sdram-memory` runs the SDRAM memory checker on the actual default `roco_soc`, with
normal UART boot, every CPU/cache/page-walk master, and no internal cutpoints.
The two external resets start asserted and remain paired. The model uses
an ideal sparse BL2/CL3 memory device at the external SDRAM data pins.
An arbitrary word tracks accepted AXI writes independently
from the actual WRITE pins and byte masks; AXI reads of that word must return
the resulting value, and B cannot precede completion at the pins.

The standalone `sdram-memory` job and this job share the handshake scoreboard,
pin-cell model and induction assertions. The mem-side checkers sample
`clk_mem`/`rst_mem` in this integrated job; the standalone harness keeps its
single `clk`/`rst`. SymbiYosys still runs `formalff -clk2ff`, which assumes
one implicit global clock, so the SoC job does not formally model two
independent clock domains. The paired reset contract is described above;
`soc-sdram-memory` passed k-induction with the direct controller interface. The standalone `sdram-link`
and `sdram-memory` jobs remain green. The adapter's upstream AXI contract
(stability, WLAST and burst shape) is assumed at the CDC composition boundary,
just as in the standalone job; `xbar` proves the core-side routing and payload
preservation. The SoC job focuses on pin data, coherence and cache ownership.
Independent native-port address counters follow accepted I-cache and D-cache
bursts through routing and AXI response conversion. Every refill of the
tracked word must match memory at the time of the adapter response. The
native model updates on D-cache and boot-loader writes, including byte
enables. It must equal the AXI copy with up to three pending writes applied
in order (two crossbar slots and one bridge slot). Each adapter write must
match the oldest pending address, data and mask.
Together these assertions connect native cache/boot traffic to the SDRAM pins;
they do not assume the cache's backing-read data contract internally.
Reset starts a new memory epoch. This proves native memory traffic through
the fabric and SDRAM boundary;
it does not yet prove coherent CPU loads or instruction fetch against CPU
stores, or coherence between dirty cache lines and UART boot writes.

## D-cache caller ownership (unbounded)

```sh
bash formal/run.sh soc-dcache-client prove
```

On the actual default SoC, the job checks that each SDRAM lookup owns a live
MEM packet until its ready-qualified commit, with the original word address.
A new lookup may overlap the older packet only on its commit edge. The job
retains the `soc-ram` ingress assertions. It uses `smtbmc bitwuzla` k-induction,
and passed induction with the current ownership assertions. `soc-ram` does not define
`ROCO_SOC_DC_CLIENT_FORMAL`, so it does not include this ownership set.

Beat counts, `LAST`, alignment and native-port stability are checked in the
cache unit jobs and in the memory-composition checker, not by
`soc-dcache-client`: this job only maintains the independent counters. The
`soc-ram` assumptions on native request stability are not discharged inside
this job.

The ownership scoreboard starts a new epoch on CPU reset. UART boot restart
immediately resets the CPU, then drains and cleans the D-cache before resetting
its metadata and admitting boot writes, as checked by `soc-fence`. This job
checks ownership and transport; `soc-dcache-memory` below composes the data
contract, flush exclusion and cancellation across restart. Inactive lookup
inputs may change freely; the cache retains the accepted address and format.

## Whole-SoC CPU data-port memory coherence (bounded verification)

```sh
bash formal/run.sh soc-dcache-memory prove
```

On the actual default SoC, the D-cache checker runs together with the real
CPU, AXI fabric, SDRAM controller and sparse pin-level memory device. One
arbitrary physical word has a reference updated by hart 0 CPU stores, peer
writebacks and native boot writes. Ready CPU reads must return that word on both the raw
and formatted forwarding ports. The checker follows both physical cache
copies through hits, byte stores, refills, conflicts and dirty writeback;
flush completion requires the reference to equal backing memory.

The D-cache caller and backing-read constraints are checked as assertions,
with an explicit canceled-lookup state for CPU reset.
Independent cache and fabric scoreboards agree on each beat and address;
the backing shadow is related to the independent pin-level memory copy,
including write halfwords still in flight.
This job inherits the paired external reset, sparse BL2/CL3 device and AXI
protocol assumptions described above. It does not check independent reset
release between the core and memory domains.

CPU reset can abandon a lookup while the cache finishes its outstanding
work. The checker retains that lookup until the maintenance reset, prohibits
its commit, and checks normal ownership again when the CPU resumes. Before
a maintenance reset discards metadata, the CPU-port reference must already
equal backing memory. Boot writes are admitted only with invalid cache lines
and update the memory references with their actual byte enables. Global reset
alone begins a fresh memory epoch.

The eight-step BMC passed. Induction remains open. The checker follows
the SDRAM data path from the CPU's physical memory port through
the cache and pins, including boot replacement. It does not compare the
CPU's addresses, store values or instruction results against an ISA model,
or prove Sv32 architectural permissions. The I-cache response is composed
with this data reference in `soc-fence-memory`; the remaining architectural
compositions are listed below.

## Whole-SoC instruction-cache data after FENCE.I (unbounded)

```sh
bash formal/run.sh soc-fence-memory prove
```

At default geometry, the actual SoC composes the CPU data-port reference,
both caches, AXI fabric and sparse SDRAM pin model. For an arbitrary physical
word, a CPU store ends its instruction-coherent interval. The real I-cache
invalidation handshake starts a new interval, and asserts that the latest
CPU-port value has reached backing memory. During that interval, every
I-cache response for the word must equal the CPU store history, until the
next store to that word. This includes byte stores, dirty evictions, FENCE.I
writeback, instruction refills and boot replacement.

The checker tracks the actual cache RAM, tags, partial fills, synchronous
lookup data and responses. An old refill invalidated by a fence is allowed
to drain but cannot install stale instruction bytes. Boot writes require
invalid cache lines and no outstanding lookup. The standalone I-cache
protocol checker is reused, with its refill assumptions replaced by
assertions on the actual native memory port. D-cache cleaning also proves
CPU-reference/backing equality during the drain and invalidation phases of
ordinary fences as well as boot maintenance.

Only initial global reset and the external ideal BL2/CL3 memory device are
assumed; no cache, CPU or internal bus state is constrained. This is a cache
response data proof. `soc-fetch-memory` below carries it through the MMU and
the fetch queue; `soc-retire-memory` extends provenance through retirement.
Complete ISA semantics with this memory system remain open.

## Whole-SoC instruction fetch after FENCE.I (unbounded)

```sh
bash formal/run.sh soc-fetch-memory prove
```

This retains the complete `soc-fence-memory` harness and adds the CPU's own
instruction port and fetch queue. For the same arbitrary physical word, a
store from the CPU data port ends the instruction-coherent interval, the real
FENCE.I invalidation handshake starts the next one, and the CPU's own fetch
path must deliver the stored bytes in between.

The MMU forwards a response's virtual and physical tags together, so the
checker relates the physical response address to the fetch request that
generated it and back to the virtual PC of the pipeline. A valid response
must present the address of its own request and reach the CPU unchanged.
The CPU's coherent interval closes on a store to the word and reopens only
on the fence redirect, so the redirect and every response it admits agree
with the SoC-level flag.

Fetch-queue payloads are tagged per slot at the actual queue-RAM write,
including speculative writes into an unoccupied tail slot; only occupied
slots are checked. Every slot that captured a response for the word must hold
the CPU-port value while the interval is coherent, and consuming the head
must deliver that value rather than an instruction-page fault. Fault entries
and tagged slots stay mutually exclusive, so fence completion clears the
queue and a pre-fence entry cannot survive into the new interval.

Only initial global reset and the external ideal BL2/CL3 memory device are
assumed. This proves the bytes offered to the decoder, not their decode or
architectural effect. The retirement provenance extension below follows those
bytes through the pipeline; the ISA model remains open.

## Whole-SoC instruction retirement provenance (unbounded)

```sh
bash formal/run.sh soc-retire-memory prove
COVER_FAST=1 DEPTH=80 bash formal/run.sh soc-retire-memory cover
```

This extends `soc-fetch-memory` with watched tags following the actual ID/EX
and EX/MEM update enables. During an instruction-coherent interval, valid
watched packets retain the fetched instruction bytes and virtual PC through
normal retirement, trace output and RVFI. Synchronous exception capture and
its pending RVFI report retain the same instruction and PC. Normal retirement
and synchronous exception reporting cannot occur together.

The proof retains production parameters, normal boot and the external memory
model, with no added internal assumptions. It checks instruction provenance,
not architectural results or next-PC semantics, and does not associate deferred
divide writeback with its issuing instruction.

Both modes are available locally. The cover command uses the existing fast
configuration (boot override, shortened SDRAM startup and two-line caches),
and external memory initialized with either NOP or an illegal zero instruction
at the reset word (all other halfwords zero), with witnesses for a watched
ID/EX packet, normal retirement and synchronous exception reporting. This job selects these three new witnesses; inherited
unit covers include burst shapes the connected caches never issue and retain
their own standalone cover jobs. A cover run must reach every witness to
pass; proof success alone does not establish reachability. The fast cover configuration does not replace the production
configuration safety proof. The focused cover run reaches ID/EX at cycle 43
and both retirement and synchronous exception reporting at cycle 44.

## Whole-SoC RV32I retirement effects

```sh
RISCV_FORMAL_DIR=/path/to/riscv-formal bash formal/run.sh soc-isa-memory prove
COVER_FAST=1 DEPTH=80 RISCV_FORMAL_DIR=/path/to/riscv-formal bash formal/run.sh soc-isa-memory cover
```

This extends `soc-retire-memory` with the upstream RV32I instruction model.
For every normal retirement recognized by that model, the reported source
indices, destination and result, next PC, aligned memory address, byte masks
and stored bytes must match the specification. Held MEM packets retain the
same semantic relation even before a retirement strobe, including virtual
address calculation and preservation of the physical byte offset across
translation. All assertions from the underlying cache, memory and instruction
provenance jobs remain enabled. The induction flow maps read-only tables to
combinational logic so inferred decoder ROM contents are fixed even when
induction starts outside reset; writable memories stay symbolic arrays.

There is no fetched-instruction filter and no new assumption in prove mode:
other instruction sets, privilege transitions, interrupts, translation,
external halt and cache maintenance remain available. These checks use the
reported operand values; relating those values to architectural register
history and proving the sequence of retired PCs remain separate obligations.
Instructions outside the upstream RV32I model are also still open.

Trap classification matches the model in both directions for supported
RV32I instructions: a model trap forces a DUT trap, and a non-page-fault
DUT trap forces a model trap. VM page faults are exempt on the DUT side
(the bare model cannot see translation), and a branch or jump at a
misaligned fetch PC is exempt the same way. All trap-relevant ID/EX decode
is linked to a replay decoder so induction cannot forge CSR accesses on
plain jumps or clear illegal flags. A trap-cause output next to the IRQ
metadata exposes the synchronous cause to the checkers.

The focused fast cover job retains the three provenance witnesses and adds
one normal-retirement witness for each of OP-IMM, OP, LUI, AUIPC, JAL, JALR,
BRANCH, LOAD and STORE, plus a trap witness that fetches the reset zero
word. Its external memory chooses one concrete instruction
from each family at the reset word, or zero for the illegal-instruction
witness, with other halfwords zero. All thirteen witnesses must be reached.
This cover program restriction is absent from the production safety proof.

## Whole-SoC MMIO safety (unbounded)

```sh
bash formal/run.sh soc-mmio prove
bash formal/run.sh soc-mmio cover
```

The proof uses the production `roco_soc` with no internal cutpoints. It
assumes initial reset plus the ingress contract from `soc-ram`; the bridge's
internal single-beat state invariants are discharged by the local
`bridge-invariant prove` job, and the SoC checker re-asserts that peripheral
requests are single-beat and stay out of the SDRAM window. It checks GPIO reads
and LED writes, UART enqueue/RX-pop/overflow-clear qualification, and CPU-side
response data against a per-hart scoreboard that follows the registered
crossbar return slice. The owner-aware `psel`/master-ready relation is not
inductive and is currently unchecked. D-cache caller ownership is the separate
`soc-dcache-client` job. The inherited control assertions cover byte-masked
syscon exit-code writes and halt ordering.

The 160-step cover run reuses the pin-level harness below with a five-instruction
GPIO/exit program and shorter SDRAM startup. The checker observes three witnesses:
a GPIO buttons value of 3 returned to the CPU, an APB LED write setting 3,
and syscon halt with a nonzero exit code. The program and short startup are
cover-only and are not assumptions of the safety proof.

## Whole-SoC scalar register storage (unbounded)

```sh
bash formal/run.sh soc-gpr prove
bash formal/run.sh soc-gpr cover
```

The production SoC proof watches an arbitrary GPR. It derives pending scalar
writes from normal RVFI retirement, accounts for independently timed divider
writebacks, and compares the resulting history with the physical register file.
The check spans halt, reset, cache and fence stalls, and vector-memory element
commits. It also checks that synchronous exception reporting cannot coincide
with normal retirement and that scalar and divider write ports are exclusive.
The cover runs a short external GPIO program and witnesses a read of buttons
with value 3 reaching `x2`. The program is not used in prove mode.

The storage job alone does not establish operand forwarding or divider arithmetic.

## Whole-SoC scalar operand forwarding (unbounded)

```sh
bash formal/run.sh soc-gpr-forward prove
bash formal/run.sh soc-gpr-forward cover
```

This extends `soc-gpr` on the production SoC. For an arbitrary GPR, ID/EX
must use either the latest retired value (including a pending WB slot and
completed divider writes) or the matching older EX/MEM producer's result.
Prepared scalar memory, vector arithmetic and vector memory operands retain
that value after the producer drains. The assertions follow the operands
through EX/MEM and the normal and synchronous-trap RVFI reports, including
reads of `x0`. A pending divider cannot be bypassed by a dependent read or
write or a second divide. This does not check non-RV32I arithmetic or the
complete ISA source-register decode of every extension.

The pin-level covers witness live MEM bypass, a held store operand, a saved
vector scalar operand and a vector load element with its original base.

## Whole-SoC synchronous trap entry and retirement order (unbounded)

```sh
bash formal/run.sh soc-trap prove
bash formal/run.sh soc-trap cover
```

On the production SoC, the checker retains the original synchronous EX
exception and verifies that the retimed trap-entry logic preserves its
instruction, PC, cause and trap value. The faulting instruction cannot
enter MEM; at trap entry there is no concurrent normal retirement, scalar
RVFI destination or memory access, and the registered redirect goes to the
trap vector. An older syscon halt can suppress entry. RVFI order advances once
per normal retirement or synchronous exception; interrupt entry itself does
not consume an order number.

Cover uses short external SDRAM programs for ECALL, EBREAK, a misaligned JALR,
and a Sv32 load page fault. It does not constrain the safety run. The proof
checks propagation and event order, not whether every exception should be
raised according to the ISA, interrupt EPC precision, or the full sequence of
normal retirement PCs.

## Whole-SoC retirement PC and interrupt entry (unbounded)

```sh
bash formal/run.sh soc-pc prove
bash formal/run.sh soc-pc cover
```

`soc-pc` checks the architectural PC from the boot address through every
normal retirement, synchronous exception, and IRQ entry. It relates that
PC to the oldest live pipeline instruction and checks the prediction and
PC chain through occupied fetch slots, cache misses, Sv32 faults and
retries, redirects, and fences. It accounts for vector element commits
that do not retire and for the final vector element still owning EX. The
prove job has an 1800-second budget and closes in about 16 minutes on the
16-core reference machine. It assumes the architectural reset vector is
word-aligned: `uart_boot` checks hart 0, while the hart-1 boot mailbox is a
software contract (the RTL does not mask its low bits).

IRQ entry saves the first unretired PC and atomically redirects to the
selected handler, with the appropriate machine or supervisor EPC, cause,
and saved status. An older scalar instruction can retire on the IRQ entry
edge. Outstanding memory, fence or divider effects cannot cross entry.
Covers use the real SoC timer and a short external program: entry with and
without a concurrent retirement, the first handler event, and deferral
when FENCE.I is in EX. This is a sequencing proof, not a comprehensive ISA
exception classifier or a proof that an IRQ is eventually taken.

## Whole-SoC RV32A effects (unbounded)

```sh
bash formal/run.sh soc-a prove
bash formal/run.sh soc-a cover
```

`soc-a` checks every normally retired atomic on the production SoC: LR/SC
and all nine AMO operations. It connects decoded operands and virtual
addresses to the real MEM packet, then independently computes the physical
reservation and AMO result from the accepted transaction and its read data.
Reservations are physical, so aliases in different virtual pages reserve the
same word, and any committed store (including a vector element or a peer
hart's store through the coherence hub) can invalidate them. A cached AMO
consumes its EX lookup; an uncached AMO samples the old read value and retries
only while its read window is active. A failed SC retires locally without
starting a bus transaction, so an uncached SC cannot side-effect a peripheral.
Misaligned atomics trap with the access address, and LR.W with a nonzero
reserved `rs2` field is illegal and raises no lookup. The short pin-level
cover program witnesses LR, successful and failed SC (including a
reservation-less SC that stays off the bus), AMO, and the illegal LR.W
encoding. This is an effect and reservation safety proof, not a multicore
ordering or liveness proof.

## Whole-SoC vector memory effects (unbounded)

```sh
bash formal/run.sh soc-v prove
bash formal/run.sh soc-v cover
```

`soc-v` checks vector unit-stride loads and stores on the production SoC at
all three EEWs. It roots an element cursor in the prepared scalar base and
counts translated lookups, then links each EX/MEM packet back to its held
instruction, virtual and physical address, byte mask, element index, and
SEW. Reservations and AMO are out of scope; the byte shadow tracks retired
whole-register writes and accepted load beats at commit time. At LMUL=1 a
nonzero operation with EEW different from SEW traps as illegal, while
VL=0 retires as a no-op. Misaligned elements trap with the access address.
The pin-level cover program witnesses the second element, the empty
operation, the EEW/SEW group trap, a first-element load, and a
nonzero-byte store. Committed store bytes must equal the live source bytes
once the packet has been stable, which verifies the forwarding path end to
end; induction phantoms that never retire are skipped by construction.
Whole-register arithmetic results are recomposed from an independent lane
model and reduction reference driven by the same captured operands, so the
pipeline must transport operands correctly and route the result. This is a
safety proof, not a liveness proof.

## Whole-SoC RV32M effects (unbounded)

```sh
bash formal/run.sh mul-prod prove
bash formal/run.sh mul-recombine prove
bash formal/run.sh soc-m prove
bash formal/run.sh soc-m cover
```

On the production SoC, `soc-m` composes the scalar forwarding assertions
with the real multiplier and divider. The two multiplier component proofs
establish signed partial products and carry-save recombination. The SoC
proof connects those units to decoded operands, the EX/MEM terms, and the
retired destination, result and PC. The real divider is checked against the
radix-2 reference at each phase, with an in-order RVFI instruction event and
a separately arbitrated write to the destination captured at launch. The
proof excludes younger dependent reads, writes and a second divide until
completion. It is a safety result, not a guarantee of progress across halt
or arbitrary external stalls.

The short pin-level cover program witnesses all four multiply retirements,
all four deferred divide/remainder writes, a blocked dependent instruction,
and the dependent read after divider completion.

## Whole-system proof suite

```sh
RISCV_FORMAL_DIR=/path/to/riscv-formal bash formal/run.sh soc-system prove
RISCV_FORMAL_DIR=/path/to/riscv-formal bash formal/run.sh soc-system cover
```

This runs the RV32I retirement/memory, scalar register storage and operand
forwarding, synchronous trap entry, retirement PC/IRQ, RV32A, vector memory,
RV32M and MMIO jobs, plus the bridge,
crossbar, Sv32, D-cache, AXI memory master, SDRAM memory and multiplier
component jobs. It runs all jobs even if one fails, and returns failure if
any obligation is unproved or any witness is unreached. `prove` checks
unbounded safety; `cover` finds finite witnesses and is not a liveness proof.
The suite does not cover page-fault classification (the bare ISA model has
no translation), multicore ordering, UART wire behavior, or hardware-level
timing.

## Whole-SoC memory and MMIO integration (bounded)

```sh
bash formal/run.sh soc-mmio-memory bmc-fast
```

This 422-step local check instantiates the actual `roco_soc`, with no internal bus
cutpoints. A fixed ten-instruction program reads symbolic GPIO buttons through
AXI/APB, stores them to one byte in a symbolically initialized SDRAM word, and
runs FENCE.I. The harness checks the byte merge at the SDRAM pins before the
fence retires and observes an instruction refetch after the fence. A conflicting
load evicts the clean data line; the next load must refill it from SDRAM and
return the merged word. The program writes the buttons to the LEDs and the
merged word to syscon. The checker verifies the retirement sequence, output
values, and that halt takes effect on retirement of the exit store, with a
420-cycle completion deadline to catch deadlocks.

The external model implements BL2/CL3 reads and tracks writes to one word,
including the two DQM lanes on each beat. The check uses boot override, two
lines per cache, a reduced clock parameter to shorten SDRAM startup, and an
idle serial input. This is a bounded integration check of one program, not a
full SDRAM timing model or an unbounded proof of the SoC. It does not cover
arbitrary traffic, UART boot/restart, page-walk contention, or interrupts end
to end.

## Core

Define `ROCO_RVFI` to expose the single-channel, 32-bit RVFI ports on `roco_cpu`.
They report the architectural instruction at MEM commit, or at synchronous trap
entry. Interrupt entry does not consume an order number; the first handler
instruction carries `rvfi_intr`. The existing simulation trace is unchanged.
Memory uses the `RISCV_FORMAL_ALIGNED_MEM` convention (aligned virtual address,
native little-endian byte lanes). External `halt` is a pause, not `rvfi_halt`.

`formal/harness/core/rvfi_rv32i.sv` checks RV32I instruction results against the upstream
model, plus GPR consistency, PC continuity, order, and synchronous traps.
The default `core` job assumes one-cycle fetch replies, always-ready data memory
with unconstrained read data, M-mode, and no interrupts. It limits fetched words
to instructions recognized by the upstream RV32I model, ordinary FENCE (`fm=0`),
ECALL, EBREAK, and the all-zero illegal encoding. FENCE is checked as a scalar
no-op in this in-order, single-hart harness, not as a system ordering guarantee.
FENCE.I, privilege returns, and CSR instructions are not in this fetch set. The
`core` job is not a memory coherence check.

### Whole-core data-port refinement

```sh
bash formal/run.sh core-memory bmc
bash formal/run.sh core-memory cover
bash formal/run.sh core-memory-port prove
```

`core-memory` runs the RV32I architectural assertions on the actual `roco_cpu`
with a sparse memory model. The solver chooses an arbitrary word address and
initial value. Only that word is stateful; reads elsewhere may vary. A physical
copy updates from the real data-port writes, and a separate architectural copy
updates from RVFI. The check compares address, direction, byte enables, and
active data lanes, and checks reads after writes at the tracked address. The
cover job asks for a store that changes the word followed by a read of a written
byte. `core-memory-port` isolates the data-port and retirement-accounting checks
using the same inputs, without the instruction semantics comparisons.

Neither job models coherent instruction fetch, the caches, or Sv32. The
unbounded `core-isa` job includes this same data-port contract together with the
RV32I semantics checks.

The interface is not sufficient to verify the entire implemented ISA: divides
write back independently of in-order retirement, and vector memory operations
can have multiple accesses or partial completion. Those need more trace support
before enabling general end-to-end checkers. The bounded `core-atomic` job
checks the LR/SC and AMO fields; separate jobs below cover selected CSR, trap,
interrupt and vector contracts.

### Scalar register and forwarding checks

```sh
DEPTH=12 bash formal/run.sh core-gpr bmc-fast
bash formal/run.sh core-gpr prove
```

This isolates the whole-core architectural operand scoreboard and checks that a
non-x0 retired write arrives at the physical scalar write port, with the same
destination and data, on the next cycle. It also checks that the divider
cannot write in this RV32I environment. The bounded run passed at 12 steps. `core-forward` and `core-isa` prove these
register relations unbounded in their respective fetch environments.

### RV32M divide and remainder

```sh
bash formal/run.sh divider prove
bash formal/run.sh divider cover
```

The standalone divider passes unbounded k-induction against an independent
radix-2 restoring-division model for `DIV`, `DIVU`, `REM`, and `REMU`. It checks
all operand values, divide by zero, signed overflow, completion timing in active
cycles, and arbitrary `halt` pauses. The caller must only start a supported
operation when not busy. This job does not need `riscv-formal`; the core jobs
continue to use it. This unit proof does not cover core forwarding, scoreboard
hazards, or placing the deferred GPR write in the right RVFI retirement record.

```sh
bash formal/run.sh core-divide-cutpoint bmc-fast
DEPTH=45 bash formal/run.sh core-divide-interlock bmc
```

The cutpoint job passed 45 bounded steps for a fixed program on the core: two
loads, divide, an independent instruction, then a dependent read and a younger
overwrite. Operands and the divide operation are arbitrary. It substitutes a
divider with the proved busy/done timing and an arbitrary 32-bit result, then
checks the forwarded launch operands, deferred write destination and data seen
by the dependents. It also asserts that the program completes in the
always-ready environment, so the interlock checks cannot pass by hanging.
`core-divide-interlock` keeps the real divider and compares its writeback with
an instance driven by the independently checked launch operands. The SMT job
passed 45 bounded steps with Bitwuzla, including the completion deadline.
At the same depth, cover reached program completion for all four divide and
remainder variants. Neither job proves the interlock for arbitrary instruction
sequences.

```sh
bash formal/run.sh core-m-stream prove
bash formal/run.sh core-m-stream cover
```

`core-m-stream` passed unbounded k-induction on arbitrary scalar streams
including all eight M operations, one-cycle fetch and arbitrary data-port
backpressure. The independent radix-2 divider checker runs on the actual
pipeline-launched divider. The core checks the launch's decoded operands,
its in-order RVFI instruction event, and the separate destination-tagged
GPR completion. The operand scoreboard checks forwarding and prevents a
younger dependent read, overwrite or second divide from issuing early.
Multiplication composes the separately proved product/recombination units
with checks of operand selection, EX/MEM transfer and GPR commit. Covers
reach a nonzero multiply, divide launch and deferred write, and a blocked
second divide. This job is bare M-mode without IRQs; it does not claim
that every non-M instruction's semantics are checked in this mixed stream.

`core-multiply` extends the mixed RV32I program stream and semantic checks
with the upstream `MUL`, `MULH`, `MULHSU`, and `MULHU` models using their real
arithmetic, not `RISCV_FORMAL_ALTOPS`. The cover job reached a nonzero GPR
result for all four operations. The full arithmetic equivalence run timed out.
`bash formal/run.sh mul-recombine prove` passed ABC PDR for the combinational
carry-save recombination and low/high selection on arbitrary signed cross
terms and arbitrary low/high partial products. Both selection covers passed.
This unit proof does not check the DSP inputs or the pipeline.
`bash formal/run.sh mul-prod prove` closes that input half: the four DSP
partial products equal the signed/unsigned half-word decomposition for all
multiply variants, with all four sign-combination covers reached. Together
the two jobs fix the full low/high product for arbitrary operands.
`core-m-stream` checks the composition through EX/MEM and writeback;
it does not need a monolithic 32×32 arithmetic equivalence run.

### A and the implemented vector subset

```sh
bash formal/run.sh atomic-mem prove
bash formal/run.sh vector-regs prove
```

Both jobs passed unbounded. `atomic-mem` checks the actual MEM stage against a
coherent two-word model: all nine word AMO operations, LR/SC success and
failure, same-address invalidation, traps between operations, and arbitrary
memory backpressure. It models upstream serialization (a new lookup is
launched only when no older operation is pending); it does not verify that the
core enforces that contract or that its AXI/cache path implements it.

The contract includes the uncached read window: while `dmem_amo_read` is
asserted the stage publishes the write direction but neither commit validity
nor a commit request, so the SoC can read the old value from a peripheral
before the single write. `make test_atomic_mmio` checks the peripheral side,
including that exactly one write reaches the register.

`vector-regs` checks all three read ports against an arbitrary tracked register
and byte, including whole-register writes, legal 8/16/32-bit element writes,
write priority, bypass, and reset during an in-flight write. It does not check
arithmetic, configuration, or vector memory sequencing.

For the end-to-end A checks on `roco_cpu`:

```sh
DEPTH=12 bash formal/run.sh core-atomic bmc-fast
bash formal/run.sh core-atomic cover
```

This mixes RV32I and supported A encodings, keeps riscv-formal for the base
instructions, and compares atomic retirements with a separate reservation and
RMW model. It reuses the symbolic coherent word at the data port and checks
that SC lookups don't race older reservation updates. Failed SC can cause a
cache-side access, but must not write memory. The 12-step bounded run passed;
cover reached successful SC, failed SC, AMO and misaligned atomics.

```sh
bash formal/run.sh core-atomic-stream prove
```

`core-atomic-stream` passed unbounded k-induction for arbitrary mixed RV32I
and supported A instruction streams in bare M-mode with one-cycle fetch,
always-ready data memory, and no interrupts. It checks PC continuity, GPR
operands and writeback, AMO and LR/SC results, the reservation history and
lookup interlock, and the actual byte-lane writes and coherent reads at an
arbitrary address. The separate `atomic-mem` proof covers backpressure at
MEM; this whole-core proof does not cover data stalls, MMIO, DMA, or
multicore ordering.

For vector, a fixed whole-core program sets VL=2, loads two elements, and
stores them back at a different address. The source data and element width are
symbolic and the data port can stall arbitrarily. `core-vector-copy` checks
addresses, store byte lanes and data, the `vsetivli` result, and retirement
only on the last element. It passed 20 bounded steps and reached completion at
all three widths. It does not prove arbitrary vector programs.

```sh
DEPTH=20 bash formal/run.sh core-vector-copy bmc-fast
bash formal/run.sh core-vector-copy cover
```

### Whole-core vector memory streams

```sh
bash formal/run.sh core-vector-mem-stream prove
bash formal/run.sh core-vector-mem-stream cover
DEPTH=24 bash formal/run.sh core-vector-mem-stream bmc-fast
```

`core-vector-mem-stream` proves unmasked unit-stride loads and stores mixed
with `vsetivli`, `ADDI`, and `LUI`, with one element width per stream. It uses
bare M-mode, one-cycle fetch, no interrupts, and arbitrary data backpressure.

The checker verifies element addresses from the EX base operand, byte enables,
stall stability, final-element and zero-VL retirement, and misalignment detection
in EX. A reference byte updated from accepted loads checks vector-register state
and store payloads. `vsetivli` checks include VL and the stored GPR result.
Scalar base-operand computation and external memory coherence are out of scope.

The implementation supports a subset (128-bit VLEN, LMUL=1, and 8/16/32-bit
element widths), not all of RVV. A complete checker needs vector register
and `vl`/`vtype`/`vstart` state, plus per-element memory events to verify partial
completion and restart after a trap. A single scalar RVFI memory event cannot
express those effects. Use a separate vector reference/checker alongside the
scalar `riscv-formal` jobs.

### Vector execution datapath

```sh
bash formal/run.sh vector-execute prove
bash formal/run.sh vector-execute cover
```

`vector-execute` proves the combinational vector lane arithmetic, moves,
result selection, and byte-level active/undisturbed/agnostic merge for
arbitrary operands at all three widths. The reduction proof checks that
each carry-save group conserves the sum modulo SEW, that ungrouped
terms pass through, and that the final two terms produce the result.
This does not prove how the core decodes an instruction or generates its
lane masks.

### CSR trap and interrupt contract

```sh
bash formal/run.sh csr-trap prove
bash formal/run.sh csr-trap cover
bash formal/run.sh core-csr-trap bmc-fast
bash formal/run.sh core-csr-trap cover
```

`csr-trap` passed unbounded ABC PDR on the actual CSR file against a separate
M/S/U trap-state model. It checks interrupt enable and delegation, target
privilege before interrupt cause priority, direct/vectored trap addresses,
EPC/cause/tval, status save/restore, and clearing MPRV when xRET returns below
M-mode. The harness supplies accepted CSR writes, synchronous trap events,
interrupt inputs, and legal returns. It does not prove EX's CSR instruction
checks, when the pipeline takes an interrupt, or general CSR behavior outside
that state. Covers reach a delegated exception, a vectored supervisor interrupt,
competing interrupt priorities, and both return paths.

This fixed program writes and reads back a symbolic `mscratch` value, enters
an `ECALL` trap at `mtvec`, reads `mepc` and `mcause` in the handler, rewrites
`mepc`, and checks that `MRET` resumes at the right instruction. It checks the
RVFI handler marker, faulting versus normal retirements, PC and writeback data,
and bounded completion in the always-ready environment. It passed 48 bounded
steps and reached the post-return instruction. This is not a general CSR,
interrupt, or privilege-delegation proof.

### Pipeline interrupt precision

```sh
bash formal/run.sh core-irq prove
bash formal/run.sh core-irq cover
```

`core-irq` passed unbounded k-induction on the real pipeline. The fetch
set mixes scalar I/M/A, CSR accesses and MRET. IRQ inputs and data-port
backpressure are arbitrary. A retirement-driven PC scoreboard checks
that interrupt entry saves the next unretired PC, redirects to the
correct direct or vectored M-mode entry, and flags the first handler
report without consuming an extra RVFI order number. The proof forbids
entry with unfinished memory operations or deferred divide writes, or
capture against stale CSR interrupt enables. Covers reach entry after a
MEM hold and after a divide, capture both in EX and in an EX bubble, and
the first handler event. The job uses bare addressing, M-target traps
with delegation disabled, no external halt, and no vector instructions.
Delegation arbitration is checked by `csr-trap`, not by this pipeline job.

### Sv32 walker and TLBs

```sh
bash formal/run.sh sv32 prove
bash formal/run.sh sv32 cover
```

`sv32` passed unbounded k-induction on the production MMU. The reference
checks the root and second-level PTE addresses, SDRAM bounds, single-beat
AXI ownership and stall stability, 4 KiB and 4 MiB leaf decoding, reserved
non-leaf bits, U/S permissions (including SUM and MXR), software-managed
A/D bits, fault results, and cancellation/draining on flush or redirect.
It tracks an arbitrary TLB row in each TLB and checks the hot instruction
translation against the installed entry. A full flush invalidates both
TLBs and the hot slot. Covers reach both page sizes, translated fetch and
store hits, a second-level fault, and cancellation before and after AR.
The reference uses the SoC's documented 32-bit physical address subset
and arbitrarily delayed AXI responses. This is not a proof of the CPU's
SFENCE.VMA decode, trap retirement, or the coherence of page-table stores.

### Sv32 load integration

```sh
bash formal/run.sh core-sv32-load bmc-fast
bash formal/run.sh core-sv32-load cover
```

This MPRV program leaves instruction fetch in M mode, and runs a real Sv32
page walk for a load with U-mode permissions. The harness chooses one of two
4 MiB leaf PTEs. For a readable page it checks the PTW address and AXI size,
physical data address, virtual RVFI address, and symbolic load value. For an
execute-only page with MXR off it checks that no data transaction commits and
that the handler reads the expected `mcause` and `mtval`. Both paths passed 55
bounded steps and reached both cover statements. This does not cover
two-level walks, TLB invalidation, or all permission combinations.

### Scalar writeback correspondence

```sh
bash formal/run.sh core-gpr-writeback prove
DEPTH=12 bash formal/run.sh core-gpr bmc-fast
```

`core-gpr-writeback` passed unbounded ABC PDR on the actual core in the
always-ready RV32I environment. In both directions, nonzero scalar WB-stage
writes correspond to RVFI register updates on the previous cycle, with the
same destination and data. The divider and scalar writers cannot contend
for the shared GPR port. The stronger `core-gpr` job still checks the
architectural operand scoreboard and absence of deferred writes; it passed
12 bounded steps, not an unbounded proof.

`bash formal/run.sh core-no-divide prove` discharges the deferred-write
exclusion in the RV32I environment by k-induction. It asserts that accepted
instruction responses, occupied fetch slots, and valid ID/EX packets never
carry a divide encoding, and that the divider stays idle. It does not assume
anything about internal pipeline state.

`core-gpr-storage` exposes one arbitrary physical GPR to check its stored
value against the RVFI write history, allowing the one-cycle delay before
scalar WB lands. `core-gpr` also asserts this relation while checking both
retired operands. The combined assertions passed 12 bounded steps in that
job; `core-forward` and `core-isa` close the register relations by induction.

`bash formal/run.sh scalar-regs prove` separately proved the physical GPR
file by SMT k-induction. The one-register reference checks x0, reset,
stored data, both read ports, scalar bypass, and divider priority for
simultaneous requests. All four covers passed. This does not check the
pipeline's operand muxes against architectural state.

### Operand forwarding on the whole core

```sh
bash formal/run.sh core-forward prove
bash formal/run.sh core-forward cover
```

`core-forward` proved unbounded by SMT k-induction: every RVFI operand read
(`rs1`/`rs2`) at retirement or synchronous-trap report equals the value the
architectural scoreboard holds for that register, for arbitrary programs over
the fetch set (syntactically restricted scalar RV32I opcodes, including OP-IMM,
plus CSR accesses outside the excluded addresses, ECALL/EBREAK/FENCE). The
proof checks operands, not the legality or behavior of every word this
syntactic filter admits. It carries an asserted invariant set, never
assumed: a two-deep per-register retirement history aligned with the WB port,
the stored register file one retirement behind it, the EX capture muxes
matched to that history (plain, EX/MEM-forwarded, and held lookup operands),
the EX/MEM and exception report registers, the presence of the forwarded
producer in MEM, and reachability facts excluding trap returns, interrupts, translation,
divider completion, and encodings for M, A, vector, SFENCE, FENCE.I and
CSR accesses that could enable translation or interrupts.
Each fact was needed inductively; the queue-slot and stage exclusions match
the restricted fetch set exactly. BitWuzla closes the induction step in
seconds. This covers operand capture and reporting only:
the ALU results, memory effects, and branch resolution that consume the
operands are checked by the semantic jobs.

### Whole-core RV32I semantics

```sh
bash formal/run.sh core-isa prove
bash formal/run.sh core-isa-stall prove
bash formal/run.sh core-isa-stall cover
```

`core-isa` passed unbounded k-induction with Bitwuzla on the actual core. It
checks retirement results, GPR operands and writeback, PC continuity, selected
synchronous traps, and physical data-port effects against the RV32I model in
the fetch environment above. It uses the sparse memory model: the solver can
pick any word to verify reads after writes and byte-lane updates there.

The proof asserts the instruction-set restriction at every occupied fetch
slot, ID/EX, EX/MEM, and the pending exception. It tracks the next PC through
BTB predictions, queue entries, EX redirection, and synchronous trap restarts.
The proof does not assume that a word fetched at a given address is stable
across visits; the core must recover if an old taken prediction now refers to
an ordinary instruction.

`core-isa-stall` also passed unbounded k-induction, with the same assertions
and arbitrary data-port backpressure. The additional invariants check decoded
operands and effects even while EX or MEM is held, so an indefinitely stalled
packet cannot hide incorrect state from induction. The harness also checks
that a stalled transaction holds its address, direction and store payload
until ready. Cover reached a store stalled on a stale-prediction redirect
that later committed. These are safety proofs, not liveness guarantees or
proofs of fetch coherence, I-cache misses, or Sv32.

### Instruction-cache refill and lookup

```sh
bash formal/run.sh icache prove
bash formal/run.sh icache cover
```

`icache` passed unbounded k-induction at the production geometry (128
lines, four words per line). It checks one-cycle hit/miss reporting and
response addresses, aligned refill requests, busy and request acceptance,
refill beat placement, tag/valid installation, and invalidation during an
outstanding refill. One arbitrary row and word are tracked, so the check
applies to every row and lane. The backing bus may stall indefinitely and
supply arbitrary data, but must return exactly four ordered beats for each
accepted request. Covers reach a hit, a stalled address request and a fill
discarded by invalidation. This job checks the cache, not the fetch queue,
D-cache coherence, or when `FENCE.I` signals completion.

```sh
bash formal/run.sh if-cache prove
bash formal/run.sh if-cache cover
```

`if-cache` connects the real four-entry IF queue to the production I-cache
in a bare-address environment. Unbounded k-induction checks the PC stream
from boot through arbitrarily delayed misses, retries, prediction bubbles,
redirects, backpressure from ID, invalidation and temporary halt. Every queued
copy of a symbolic, immutable backing word must match memory. The harness
checks prediction metadata and treats redirects as the resolved target input;
it does not prove EX's branch decision or the SoC's D-cache writeback and
`FENCE.I` handshake. Covers include misses coincident with a prediction or a
redirect, a hit arriving during halt, a backed-up queue, and consumption of
the tracked word.

### Write-back D-cache coherence (unbounded)

```sh
bash formal/run.sh dcache-memory prove
bash formal/run.sh dcache-memory cover
bash formal/run.sh dcache-snoop prove
```

K-induction proves the actual D-cache at the default SoC geometry (128 lines,
eight words per line). For one arbitrary word, a CPU-side shadow updates on
ready-qualified stores and a backing-store shadow updates on accepted write
beats. Assertions track the word across hits, byte stores, both physical data
copies, conflicts, dirty evictions and partial refills. A ready load must
return the architectural word on the raw port and the correctly formatted
value on the forwarding port, including a lookup alongside an older store to
the same word. Dirty writebacks must present the latest value, and flush
completion must leave backing memory coherent. The native memory request and
write channels also hold valid payloads during stalls.

The caller has one lookup outstanding and may issue the next lookup on the
commit edge. Inactive lookup address and format inputs are unconstrained;
the cache retains the accepted fields through hits, stalls and refill
recovery. The caller starts and holds flush only when no demand is pending. The backing port may
stall indefinitely and supplies exactly a line's worth of ordered responses
if it completes a read, with coherent data only at the tracked word. Each
reset starts a fresh memory epoch. Cover mode uses four lines to reach dirty
eviction, changed data surviving flush, and same-cycle store/load forwarding.
The memory job models a single cache with no coherent peer. The separate
`dcache-snoop` job leaves snoops and bus stalls unconstrained and checks
local metadata safety: a ready response has a live exact tag, dirty implies
valid, and an accepted AMO operand cannot outlive its cache line. The
cross-hart protocol itself is exercised by `test_smp_amorace` and
`test_smp_hammer`. `soc-dcache-memory` checks the connected CPU and
backing-port constraints, including boot replacement.

### Remaining whole-core proof obligations

- Extend the scalar proof to the actual fetch/cache protocol, including
  instruction misses, retries, coherent fetch, FENCE.I and external halt.
- Extend end-to-end retirement checks to M and A. In particular, associate
  deferred divide writes and actual atomic completions with the issuing
  instruction, and check that the upstream contracts of the unit proofs hold.
- Compose the CSR trap/interrupt unit result with precise EX entry, CSR
  instruction legality and return behavior. Prove Sv32 permissions, page walks
  and fence effects against an architectural model.
- Extend vector verification to arithmetic streams, masking and tails, and
  partial effects and restart across mid-stream traps.

## AXI4-to-APB4 bridge

This job uses only the local RTL, with no riscv-formal dependency:

```sh
bash formal/run.sh bridge bmc
bash formal/run.sh bridge cover
```

`formal/harness/bus/axi_apb_contract.sv` assumes the master holds AXI AR/AW/W payloads
and `VALID` stable while stalled; it asserts the same for the bridge's R/B
channels. APB can stall and return arbitrary data or errors. The harness checks
setup/access sequencing and payload stability, then uses an independent
handshake scoreboard to check address alignment, byte strobes, IDs, response
data/status, rejected bursts, and response beat counts. It also exercises a
missing final `WLAST`. No fairness assumptions are imposed, so this is safety
checking, not a promise that an unresponsive peripheral will complete.

## AXI4 crossbar

```sh
bash formal/run.sh xbar bmc
bash formal/run.sh xbar cover
```

`formal/harness/bus/axi_xbar_contract.sv` checks all five master ports and both slave ports.
It assumes upstream requests and downstream responses are held stable under
backpressure, and asserts that on the corresponding crossbar outputs. It
checks address decode, payload preservation, and one-to-one handshakes on all
five channels. A per-master scoreboard checks that each data or response
transfer uses the destination of the accepted address and that writes return
only after `WLAST`. Cover checks include both destinations accepting addresses
in the same cycle, and concurrent read and write responses.

This checks routing, not whether endpoints generate correct `LAST`, IDs, or
burst lengths. It does not prove arbitration fairness.

## AXI4 memory master (unbounded)

```sh
bash formal/run.sh axi-mem-master prove
bash formal/run.sh axi-mem-master cover
```

ABC PDR proves the actual memory master against a public-handshake scoreboard.
The contract checks AR/AW attributes and payload, W data/strobes and `LAST`,
read data and error conversion, and that the client port stays reserved until
B after a write. The source holds the request and each write payload stable
until accepted; AXI stalls and subsequent resets are unconstrained. The job
checks how the master handles the response it sees, not whether the slave
sends a legal number of read beats. Both covers reached: a stalled next
request held behind B, and an error read response.

## AXI4-to-SDRAM adapter (unbounded)

```sh
bash formal/run.sh sdram-adapter prove
COVER_DEEP=1 bash formal/run.sh sdram-adapter cover
```

K-induction proves the actual adapter against a separate handshake scoreboard.
It checks request direction, word address and burst length, write payload and
strobes, read data and `LAST`, response IDs and status, and that a successful
write waits for controller drain before returning B. A symbolic beat index
checks each entry of the read buffer, including a full 16-word burst arriving
while AXI R is stalled. Unsupported addresses, alignment, sizes and burst
shapes return `SLVERR` without a controller request; even rejected 256-beat
transactions are counted to completion. The gated cover run reaches the 16-beat
read and write transfers; `COVER_DEEP=1` also reaches both maximum-length
rejected transaction cases.

The environment holds AXI request channels stable during backpressure, uses
`WLAST` consistent with AWLEN, and sends controller read beats only after an
accepted read, at most as many as requested. There is no progress assumption:
AXI and controller stalls may be indefinite, and reset may recur. This does not
prove that the actual SoC endpoints satisfy all of the assumptions.

## SDRAM controller pins (unbounded)

```sh
bash formal/run.sh sdram-pins prove
bash formal/run.sh sdram-pins cover
```

K-induction checks the actual controller at its default parameters, starting
in reset, with arbitrary subsequent resets, request and write stalls, and
arbitrary SDRAM input data. An independent pin monitor checks row ownership,
closed rows on refresh, BL2/CL3 mode setup, successive burst columns, the two
write halfwords and DQM masks, and sampling and assembly of both read
halfwords with `RLAST` on the final word. A new command cannot be accepted
while a previous burst is still issuing reads or driving its write data.
The caller must not submit a burst crossing a 256-word row; the adapter
contract checks that condition on requests it forwards. Cover mode alone
shortens the power-up and refresh intervals to reach maximum-length reads,
writes and operational refresh quickly.

This is not an SDRAM device model. It does not establish all JEDEC timing
constraints, a refresh deadline during arbitrary write stalls, pin-to-cell
coherence, or unbounded end-to-end memory correctness through the caches.

## AXI-to-SDRAM pin composition (unbounded)

```sh
bash formal/run.sh sdram-link prove
```

This connects the actual AXI adapter to the actual SDRAM controller at default
parameters. Both blocks' assertions run together. The controller contract's
row-boundary assumption and the adapter contract's incoming-read-beat
assumption become assertions on the connected wires. The proof checks that
controller responses belong to the currently issued AXI burst and match its
address and beat count, and that a successful B reply cannot precede the final
write at the pins. AXI masters must still hold payloads stable while stalled
and use `WLAST` consistent with AWLEN; reset and pin input data remain arbitrary.
This proves preservation and ordering up to the pins, not a coherent SDRAM
cell model or an end-to-end proof through the rest of the SoC.

## AXI-to-SDRAM memory coherence (unbounded)

```sh
bash formal/run.sh sdram-memory prove
bash formal/run.sh sdram-memory cover
```

The connected adapter and controller now drive a sparse BL2/CL3 memory model.
The proof checks an arbitrary word in the entire SDRAM window: one copy
updates from actual WRITE pins and DQM, and the other updates independently
from accepted AXI W beats and strobes. Inductive assertions allow the two
copies to differ only for the halfwords still in flight, and check that they
agree at B. READ commands snapshot the pin copy and return the two halfwords
through the CAS-latency pipeline. The corresponding AXI R beat must report
the architectural copy, including when the adapter buffers it under stalls.
Checking an arbitrary word and an arbitrary buffer index covers every
address and beat. All other word data may vary without restriction.

The proof retains the link contract's AXI assumptions and uses default
controller timing. The checker models reset as starting a new memory epoch
with the same arbitrary word; it does not prove contents across reset. Cover
mode alone shortens power-up and reaches a write that changes the word followed
by an AXI read of it. This still assumes an ideal memory device, not physical
SDRAM timing or retention, and does not include the crossbar or caches.
