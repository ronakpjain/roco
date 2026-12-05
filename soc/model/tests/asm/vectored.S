# Vectored trap entry: mode 1 mtvec adds 4 * cause for interrupts. Mode 2
# and 3 writes collapse to direct mode (covered in csr_intent.S).

.section .text
.globl _start

_start:
  li s0, 0x80001000

  la t0, vector_base
  ori t1, t0, 1
  csrw mtvec, t1
  csrr t2, mtvec
  bne t1, t2, fail1

  li t0, 8                    # MSIP
  csrw mip, t0
  li t0, 8                    # MSIE
  csrw mie, t0
  csrsi mstatus, 8            # MIE
after_enable:
  nop
  j fail2

  .align 4
vector_base:
  .word 0                     # cause 0 vector, never taken
  .word 0                     # cause 1
  .word 0                     # cause 2
vector_msi:
  csrr t0, mcause
  li t1, 0x80000003
  bne t0, t1, failh
  csrr t0, mepc
  la t1, after_enable
  bne t0, t1, failh
  csrr t0, mtval
  bnez t0, failh
  csrw mip, x0
  j pass

failh:
  li t0, 0xEC01
  j report
fail1:
  li t0, 0xEC02
  j report
fail2:
  li t0, 0xEC03
  j report

report:
  sw t0, 0(s0)
1:
  j 1b

pass:
  li t0, 1
  sw t0, 0(s0)
1:
  j 1b
