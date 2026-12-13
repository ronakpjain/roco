# Memory-clock benchmark: deterministic cache-miss workload with explicit
# cold/steady phases. It is closed-loop (verifies both checksums) so a clock
# ratio change cannot silently drop or duplicate work.
#
# Layout:
#   init       writes 32 KiB of 0..8191 into a data buffer.
#   cold       sequential read of the whole buffer (compulsory + capacity
#              misses), measured as phase0.
#   stream     strided read of eight 4 KiB-spaced lines; all eight map to one
#              D-cache set, so every load misses. The first round is the
#              preload round (CPI skip=8 covers it); phase1 measures the next
#              16 rounds.
#
# The outer loop reaches mem_stream at the same PC in every round, so the
# regular +cpi_pc/+cpi_skip=8 measurement starts after the preload round.
.section .text.init
.globl _start, bench_cold_start, bench_cold_end, bench_steady_start, bench_steady_end
.globl mem_stream
_start:
  li s11, 0x80001000
  la t0, fail
  csrw mtvec, t0

  # Initialise 8192 words with their index.
  la s0, buf
  li t0, 0
  li t3, 8192
init_loop:
  slli t1, t0, 2
  add t1, s0, t1
  sw t0, 0(t1)
  addi t0, t0, 1
  blt t0, t3, init_loop

  # Cold sequential read: sum 0..8191 = 0x01fff000.
  li s2, 0
  li t0, 0
  li t3, 8192
bench_cold_start:
cold_loop:
  slli t1, t0, 2
  add t1, s0, t1
  lw t2, 0(t1)
  add s2, s2, t2
  addi t0, t0, 1
  blt t0, t3, cold_loop
bench_cold_end:
  add s4, s2, zero

  # Strided conflict loop: 17 rounds, one preload + 16 measured.
  # Each round sums words 0,1024,...,7168 = 28672.
  li s2, 0
  li t6, 17
  li s5, 0
stride_outer:
  li t0, 0
  li t3, 8
mem_stream:
  slli t1, t0, 12
  add t1, s0, t1
  lw t2, 0(t1)
  add s2, s2, t2
  addi t0, t0, 1
  blt t0, t3, mem_stream
  addi s5, s5, 1
  li t3, 1
  bne s5, t3, stride_no_marker
bench_steady_start:
  nop
stride_no_marker:
  addi t6, t6, -1
  bnez t6, stride_outer
bench_steady_end:
  nop

  # Closed-loop result checks.
  li t3, 0x01fff000
  bne s4, t3, fail
  li t3, 487424
  bne s2, t3, fail

  # Expose both sums to the testbench before halting.
  li t3, 0x80000048
  sw s4, 0(t3)
  li t3, 0x8000004c
  sw s2, 0(t3)
  li a0, 1
  sw a0, 0(s11)
1:
  j 1b

fail:
  li a0, 11
  sw a0, 0(s11)
2:
  j 2b

.section .data
.balign 4096
buf:
  .zero 32768
