# RTL interfaces

This reference describes the handshakes and ownership rules at the system
boundaries. The SystemVerilog module declarations are authoritative for
port widths, types, and build-specific ports. See the [bus architecture](bus.md)
for address routing and [formal verification](formal.md) for the checks.

## Board top and clock domains

- `rtl/roco_top.sv` is the FPGA boundary: PLL, reset synchronization, and
  physical pins. It instantiates `rtl/roco_soc.sv`, which is also the boundary
  used by the full-system testbenches.
- `roco_soc.clk`/`rst` clock and reset the harts, caches, fabric and
  peripherals. `clk_mem`/`rst_mem` are for the SDRAM adapter and controller.
  Single-clock simulation and formal can tie the pairs together. In the
  board design, the AXI CDC bridge is the transaction boundary between them.
- The SoC exposes `sdram_dq_in`, `sdram_dq_out` and `sdram_dq_oe` separately.
  The board top owns the bidirectional DQ pin. The per-hart `trace*_valid`
  marks a retirement record; `halted` and `exit_code` expose the result of a
  `tohost` write, not the completion of any individual instruction.

## Core memory ports

The external memory ports are declared in `rtl/core/roco_cpu.sv`.
Fetch addresses and EX data lookup addresses pass through the hart's MMU
before reaching the SoC. The MMU walker uses a separate AXI read port
(`ptw_ar`, `ptw_r` and their handshake signals), not the data cache.

| Port family | Contract |
| --- | --- |
| `imem_*` | `imem_req` presents an instruction address. A response carries an address as well as data and is meaningful only with `imem_rsp_valid`. The fetch stage matches the address to the outstanding request and discards stale work after a redirect. |
| `dmem_lu_*` | Speculative EX-stage D-cache lookup. The word address, byte offset, and `funct3` carry enough information to select and align an early load result. A lookup does not commit a store or an MMIO side effect. |
| `dmem_*` (MEM) | The in-order MEM operation carries a byte address, data and byte enables. `dmem_valid` describes the operation; `dmem_req` is the ready-qualified commit strobe. A failed SC does not produce a valid memory operation. |
| `dmem_amo_*` | An AMO captures the old value before writing the result. A cached AMO can be retried if a snoop invalidates its operand line between phases. An uncached AMO uses an actual read followed by one write. |

`rtl/mem/dcache.sv` receives `lu_addr` and `cm_addr` as word addresses
within the SDRAM window, not full byte addresses. A peer probe can invalidate
the line between lookup and commit, so MEM must not use a registered EX hit
without checking that it still describes the live line. Early MEM-to-EX
forwarding is for cached reads; uncached load dependencies wait for WB.

## Ownership, flush, and boot restart

- A D-cache line is exclusive to one hart, even when clean. The fill arbiter
  probes the peer before granting a fill. The dirty peer must be allowed to
  write back without waiting for a fill grant.
- A fence request stalls its owner. The shared sequencer in `roco_soc.sv`
  writes back the requester's D-cache, waits for the SDRAM path to drain,
  pulses I-cache invalidation and peer TLB invalidation, then acknowledges
  the requester. A peer TLB flush must not be held for the whole fence: it
  would invalidate fresh translations and discard in-flight fetches.
- Boot restart is different from a hart fence. It parks hart 1 and maintains
  both D-caches before a replacement image can write SDRAM. Do not reuse
  boot's two-cache flush policy for ordinary fences: a peer EX lookup can
  collide with flush entry before that hart sees the busy signal.

## Tests by interface

Run these targets from `soc/`. The directed programs live in `sw/tests/`;
standalone and full-system benches live in `sim/`.

| Interface | Make targets |
| --- | --- |
| Fetch response and redirects | `test_if_queue`, `test_redirect`, `test_satp_fetch` |
| MMU translation and permissions | `test_mm`, `test_vm` |
| Cache commit, coherence, and atomics | `test_dcache`, `test_smp`, `test_atomic_order`, `test_atomic_mmio` |
| Fabric, SDRAM, and UART restart | `test_bus`, `test_sdram`, `test_boot_reload` |
