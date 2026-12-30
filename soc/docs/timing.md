# FPGA timing and validation

The performance profile runs SDRAM at 96 MHz and the dual-core SoC fabric at
48 MHz, both generated from the 24 MHz input. Routing targets the
LFE5U-85F, CABGA381 package, speed grade 6, and the pin and clock
constraints in `constraints/roco.lpf`, whose balls follow
`../pcb/docs/pin_plan.csv`.

## Reproduce

Run `make bitstream` for a timing-enforced build. It produces
`build/roco.bit`, `build/roco_timing.json`, and `build/roco_route.log`.
A timing failure stops the build before the configuration is packaged.
`make timing` is diagnostic: it permits timing failures and writes
`build/timing_seed98.json` by default. A successful diagnostic command does
not establish timing closure. Both targets share `PNR_SEED` and `PNR_FLAGS`.
Defaults are seed 98 and
`--router router2 --placer-heap-timingweight 50 --placer-heap-critexp 3`.
To reproduce explicitly, use
`make bitstream PNR_SEED=98 PNR_FLAGS="--router router2 --placer-heap-timingweight 50 --placer-heap-critexp 3"`.

Use `make bringup` for first hardware. It builds `build/bringup/roco.bit`
with both domains at 48 MHz. `make test_bringup` boots flash and UART
images through a behavioral model of the two launch stages, forwarded
clock and DQ capture register. `make test_sdram` also tests the 96 MHz
interface and the direct controller. The registered path adds two cycles
to FIRST_DQ. DQ capture registers sit in fabric on the forwarded clock
(nextpnr will not pack a second clock into the output IOLOGICs), pinned
beside their pads by `scripts/place_dq_capture.py`; the same placement
script runs for both profiles.

With OSS CAD Suite Yosys 0.71+230 and seed 98 the registered interface
reached 108.03 MHz memory and 51.38 MHz core. The bring-up image reached
107.61 and 55.62 MHz respectively. See the [external timing budget](../../pcb/docs/si.md)
before using either image. The following historical evaluations predate
the registered interface.

## Fixed-seed evaluation

`make timing_eval` routes the existing `build/roco.json` with seeds 1, 7, 42,
77 and 96 only. Every run uses `--router router2`,
`--placer-heap-timingweight 100`, `--placer-heap-critexp 4` and no
`--tmg-ripup`. Parallel routes (`TIMING_EVAL_JOBS`, default 2) and the
per-seed timeout (`TIMING_EVAL_TIMEOUT`, default 1800 s) are bounded.

The script copies `constraints/roco.lpf` and raises only the `clk_core`
constraint to the 64 MHz probe target. `clk_mem` stays at its real 96 MHz PLL
constraint. The distinction matters: the board PLL still generates 48 MHz on
CLKOS, so passing at 64 MHz means the routed design could meet 64 MHz if the
PLL were reconfigured, not that the shipped bitstream runs at 64 MHz. The
memory result is the real 96 MHz PLL CLKOP domain.

Each run writes a detailed timing report. The netlist is snapshotted into
the run directory once, and every worker reads that snapshot so all seeds
route identical bytes.

Routed reports and logs stay under
`build/timing-eval/sweep/<UTC>/seed<N>/`, with `summary.json` and
`provenance.json` in the run directory. `--out` must be fresh so stale
artifacts are never mixed in. The summary records the arithmetic mean and
worst achieved frequency, but every one of the five seeds must meet 64 MHz
(core probe) and 96 MHz (memory PLL). Missing, timed-out, nonzero, stale,
nonfinite, mixed or unparseable inputs fail closed with no partial average.
`make timing_eval_test` runs the parser and fail-closed tests. To evaluate
retained reports without routing, pass a fresh `--out`:

```sh
RUN=build/timing-eval/sweep/20260101T000000Z  # printed by make timing_eval
python3 scripts/timing_eval.py --out build/timing-eval/reports \
  --report 1=$RUN/seed1/report.json \
  --report 7=$RUN/seed7/report.json \
  --report 42=$RUN/seed42/report.json \
  --report 77=$RUN/seed77/report.json \
  --report 96=$RUN/seed96/report.json
```

Report mode accepts only the core-64/memory-96 probe and rejects duplicate
paths or duplicate contents. Imported reports keep their own hashes; the
provenance leaves nextpnr unset instead of attributing the local version to
their producer.

## Placement and routing

`PNR_FLOORPLAN` defaults to empty in the Makefile (an override hook
remains available if a custom `--pre-place` script is needed). The old
prefix-based `floorplan.py` was removed: Yosys flattens and runs
`autoname` across the SoC, so thousands of cells acquire peer-hart or
center prefixes; bounding cells by name pulled tightly coupled intra-hart
cones into opposite halves of the die, blowing up initial wirelength and
stalling HeAP placement. Unconstrained placement with `router2` and
higher HeAP timing weight / criticality exponent places and routes
cleanly without manual regions.

`make synth` reads RTL sources from the checked-in `rtl/synth.f` list
instead of `find` order. Yosys `autoname` assigns generated cell names in
elaboration order, and those names feed nextpnr packing and placement, so
the read order changes the mapped netlist even when the RTL is identical.
The list keeps the order the netlist was validated with, which came from
macOS locale collation: `rtl/bus/axi_cdc_bridge.sv` precedes the
`rtl/bus/axi4_*.sv` files and `rtl/core/roco_cpu_wb_stage.sv` precedes
`rtl/core/roco_cpu.sv`. A plain `LC_ALL=C sort` would invert both pairs,
and GNU make's `sort` function would too, so do not "tidy" the list.

One parse of `rtl/synth.f` feeds both the guard and `read_verilog`: whole
line and trailing `#` comments and blank lines are dropped, and the remaining
words keep their file order. `synth_check` compares the sorted words against
the sorted result of the `rtl/` discovery used by lint, format and the
simulations, and the raw word counts catch duplicates that sorting would
hide; a missing, extra or repeated entry is an error before Yosys runs. The
guard is a prerequisite of `make synth` itself and an order-only prerequisite
of the netlist, so `make synth` re-checks the list even when `build/roco.json`
is already current — deleting an RTL file removes it from discovery without
making the cached netlist stale — and a rebuild can never start Yosys before
the guard passes. The netlist target depends on the manifest, this Makefile
and the RTL headers, so editing any of them cannot leave an old
`build/roco.json` in place. New RTL has to be added to `rtl/synth.f`
explicitly.

## Registered AXI fabric

`rtl/bus/axi4_register_slice.sv` is a 2-deep skid buffer (VALID/READY
both flopped, one beat per cycle, +1 cycle of forward latency). The
`axi4_xbar` instantiates 24 of them: AR/AW/W slice at each of the two
slave ports (cutting the 9:1 owner muxes), R/B sliced per master
(keeping beat->owner pairing when the owner changes with beats still
in flight). Cost is ~2 core cycles per cache-line miss; MMIO/PTW
transactions are unaffected in practice. `make test_bus` covers
decode/bursts/stalls/concurrency/ownership/round-robin through the
sliced fabric, and `sim/tb_soc.sv` tolerates the extra retire bubbles.

## Status and next steps

The open-source Yosys + nextpnr-ecp5 flow closes the 48 MHz core and
96 MHz SDRAM targets on the default seed (`PNR_SEED=98`, unconstrained
placement, `router2`). Key critical-path cuts on `dcache.sv` and
`icache.sv`:

- `(* no_rw_check *)` on the `DP16KD` data lanes removes redundant
  Yosys-synthesized read-during-write collision bypass trees (`dcache`
  already handles same-cycle store-to-load forwarding explicitly via
  `store_compare_q` and `prev_store_data`, and `icache` only writes
  during `S_FILL`).
- Registering `read_live_q` alongside `read_addr_q` removes the 256-way
  combinational `valid_ram[read_idx_q]` mux from `cm_ready` (a
  same-cycle invalidation already blocks `cm_ready` through
  `read_probed`, while `snoop_drop` clears `read_live_q` on the edge).
- Gating `S_FILL_REQ` `mem_req` on the registered
  `probe_writeback_pending` flag instead of combinational snoop
  tag/valid/dirty decode cuts the cross-chip `coherence_hub -> dcache ->
  axi4_xbar` path.
- Hoisting the flop-to-flop `eq_cm`/`eq_lu` address compares and
  `base_ready` ahead of late `demand` shortens the `dmem_valid ->
  cm_ready -> mem_wait` loop.

These cuts are zero-latency, formally verified (`dcache-snoop`,
`icache`, `soc-fence`, `soc-ram`, and the full formal CI suite), and
improve margin for both nextpnr and Lattice Diamond. Pushing `clk_core`
significantly higher (toward 96 MHz on ECP5 speed grade 6) would require
deeper pipeline stages rather than combinational trimming, since the
5-stage memory/stall loop (`dcache` BRAM read + alignment + forwarding,
`cm_ready -> mem_wait -> stall`, 64-bit `mul_sum`, and Sv32 TLB/EX
paths) spans more logic and routing delay than a 10.4 ns period allows.

Lattice Diamond remains supported for proprietary A/B builds and higher
timing margin; it runs headless in a container on a separate x86 host
(see `soc/diamond/README.md`). `make diamond-bitstream` syncs the
sources, runs `synthesis -> Map -> PAR -> Export(Bitgen)` and fetches
the bitstream back. Two flow rules matter:

- Timing is reported and gated against the **LPF-derived** preference
  file (`constraints/roco.lpf`), never PAR's internal `.pt`. The `.pt`
  is not delivered with the build and its derived clock relations
  disagree with the LPF on the same NCD, so it is kept only as
  `roco_diamond_par.twr` for comparison. `roco_diamond.twr` is
  reproduced exactly by re-running TRACE on the delivered
  `.ncd`/`.prf`, and a failing preference fails the build.
- Both `clk_core` (48 MHz) and `clk_mem` (96 MHz) are constrained as
  nets, and the PLL input net (`clk_24_c`, the post-buffer name Diamond
  uses — a `FREQUENCY PORT` scores zero items) is constrained too, so
  the PLL's derived output periods are correct instead of defaulting.

Cross-domain transfers between `clk_core` and `clk_mem` are timed, not
blocked: the two clocks are related outputs of one PLL, and Lattice's
own constraint reference warns that blanket `BLOCK INTERCLOCKDOMAIN
PATHS` is unsafe. Every such crossing in this SoC is a two-flop
synchronizer or toggle-handshake payload (`axi_cdc_bridge`, plus the
`c_ready`/`init_done` synchronizers in `roco_soc`), so the design is
correct under either clock relationship rather than relying on
single-cycle closure across the boundary.

The cache pipelining above still helps Diamond (same cones, more
margin) and stays regardless.

## CI

The `FPGA timing` GitHub Actions workflow runs this diagnostic route for
changes under `soc/`. It writes the per-clock achieved and constraint
frequencies to the job summary and attaches the complete `soc/build`
directory as a `fpga-build.tar.gz` archive in the `fpga-build-<run-id>`
artifact. A manually dispatched run can override the nextpnr seed.

## Reset

Every clocked process uses an active-high asynchronous reset,
`always_ff @(posedge clk or posedge rst)` with `if (rst)` as the first
branch. Yosys maps that to the flip-flop's dedicated LSR pin, so reset costs
no look-up table and the reset net is excluded from the routed timing report
by `BLOCK ASYNCPATHS` in `constraints/roco.lpf`. A synchronous reset instead
has to meet setup at every flip-flop through general routing, which made the
reset distribution net the longest path in the design.

Two rules keep that mapping intact:

- The asynchronous branch must be guarded by the reset signal alone. A
  combined test such as `if (rst || flush)` is rejected by Yosys, so the
  clear is repeated in a separate `else if` branch.
- Only constant values may be loaded by the asynchronous branch. State that
  must take a non-constant value after reset is loaded on the first cycle
  instead; `roco_cpu_if_stage` does this for the boot address. Memory arrays
  with no reset value must be written from a separate process that does not
  mention `rst`, otherwise Yosys cannot map them to block or distributed RAM
  and expands them into flip-flops.

Reset is asserted asynchronously and released synchronously by the
`rst_sync` shift register in `roco_top`.

## Multiply pipeline

Multiplication is split across EX and MEM. `roco_cpu_mul_prod` forms four
signed DSP products in EX and `roco_cpu_mul_term` compresses them to two
carry-save terms; those two 64-bit terms are registered at EX/MEM. The final
carry-propagating sum and the low/high word selection then run in MEM through
`roco_cpu_mul_sum`.

Splitting here rather than after the DSPs is deliberate: an ECP5 carry chain
cannot cross a PFU column, so the 64-bit carry-propagate sum is the expensive
part of the operation, not the compression. A dependent instruction costs one
bubble (`mul_conflict`) and then reads the result from the MEM-stage forwarding
path. `make test_cpi` reports the resulting cycles per instruction as
information only.

## Regression coverage

`make all` checks formatting, syntax, and structural lint. Unit tests cover
scalar/vector register reset and write collisions, randomized register
updates, cache refill/eviction/forwarding, MMU permissions and canceled
walks, and multiply/divide arithmetic. Directed core and cached-SoC programs
cover vector memory/reduction, interrupts, FENCE redirects, canceled
younger redirect side effects, atomics including MMIO and acquire/release
ordering under cache conflicts, and CSR write intent. The official ISA
suites run 41 RV32UI, 8 RV32UM, and 10 RV32UA tests on each of the core
and SoC testbenches (118 total).
The SDRAM and UART boot paths have separate simulations.

Every gated formal job also runs `cover` mode, so a witness state that becomes
unreachable fails CI rather than leaving a proof that passes vacuously; see
[formal verification](formal.md).

CSRRS/CSRRC write intent follows the encoded source register, including a
nonzero register containing zero, as specified by
[Zicsr](https://docs.riscv.org/reference/isa/unpriv/zicsr.html).
These checks are simulation and FPGA routing validation; they do not
constitute a board test.

`make test_cpi` exercises warmed core and cached-SoC dependency loops.
`make test_vector_reduce` compares 3,000 randomized reductions with a
sequential arithmetic reference, including zero length, partial VL, full
VL and overflow.

Vector memory retires exactly once on its final element; VL zero retires
one no-op without accessing memory. `make test_vector_retire` checks both
cases through minstret on the core and SoC. Counter reads include the older
instruction committing in MEM, keeping the observed count independent of
fetch/cache stalls. `make test_trap_pipeline` checks trap PC/cause/value,
reservation clearing and cancellation of younger stores, scalar, CSR and
vector writes. The cache unit test compares the forwarding mirror against
committed data across refills, byte writes, forwarding and eviction.
