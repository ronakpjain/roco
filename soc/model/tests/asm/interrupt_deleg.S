# Interrupt delegation: a nondelegated machine interrupt wins even while
# executing in S-mode; a delegated supervisor interrupt enters S-mode and is
# cleared through the sip view.

.section .text
.globl _start

_start:
  li s0, 0x80001000
  la t0, m_handler
  csrw mtvec, t0
  la t0, s_handler
  csrw stvec, t0

  li t0, 0x2                  # delegate SSIP only
  csrw mideleg, t0
  li t0, 0x0000000A           # MSIP | SSIP pending
  csrw mip, t0
  li t0, 0x0000000A           # MSIE | SSIE
  csrw mie, t0
  li t0, 0x00000882           # SIE | MPIE | MPP=S
  csrw mstatus, t0
  la t0, s_entry
  csrw mepc, t0
  li s1, 1
  mret

s_entry:
  nop
  j fail2

m_handler:
  csrr t0, mcause
  li t1, 0x80000003
  bne t0, t1, failh
  csrr t0, mepc
  la t1, s_entry
  bne t0, t1, failh
  li t0, 0x2                  # clear MSIP, keep SSIP
  csrw mip, t0
  li s1, 2
  mret

s_handler:
  csrr t0, scause
  li t1, 0x80000001
  bne t0, t1, failh
  csrr t0, sepc
  la t1, s_entry
  bne t0, t1, failh
  csrr t0, stval
  bnez t0, failh
  csrw sip, x0                # clear the delegated pending bit
  csrr t0, sip
  bnez t0, failh
  j pass

failh:
  li t0, 0xE900
  add t0, t0, s1
  sw t0, 0(s0)
1:
  j 1b

fail2:
  li t0, 0xE902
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
