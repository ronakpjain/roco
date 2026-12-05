# ECALL delegation: machine-mode ECALL always enters M-mode, supervisor-mode
# ECALL enters S-mode when medeleg[9] is set. Also checks the medeleg write
# mask and the S-mode status save stack.

.section .text
.globl _start

_start:
  li s0, 0x80001000
  la t0, m_handler
  csrw mtvec, t0
  la t0, s_handler
  csrw stvec, t0

  # medeleg is WARL with mask 0xB35D; cause 11 can never be delegated.
  li t0, 0xFFFFFFFF
  csrw medeleg, t0
  csrr t1, medeleg
  li t2, 0xB35D
  bne t1, t2, fail1
  li t2, 0x800
  and t1, t1, t2
  bnez t1, fail2

  # Phase 1: ECALL from M-mode is not delegated.
  li s1, 1
fault_m_ecall:
  ecall
  li s1, 0

  # Drop to S-mode with SIE set.
  li t0, 0x882                 # MPIE | SIE | MPP=S
  csrw mstatus, t0
  la t0, s_entry
  csrw mepc, t0
  mret

s_entry:
  csrsi sstatus, 2             # SIE = 1
fault_s_ecall:
  ecall
  j fail3

m_handler:
  li t1, 1
  bne s1, t1, failh
  csrr t0, mcause
  li t1, 11
  bne t0, t1, failh
  csrr t0, mtval
  bnez t0, failh
  csrr t0, mepc
  la t1, fault_m_ecall
  bne t0, t1, failh
  addi t1, t1, 4
  csrw mepc, t1
  mret

s_handler:
  csrr t0, scause
  li t1, 9
  bne t0, t1, failh
  csrr t0, stval
  bnez t0, failh
  csrr t0, sepc
  la t1, fault_s_ecall
  bne t0, t1, failh

  # SPIE captured SIE=1, SIE cleared, SPP records the S-mode source.
  csrr t0, sstatus
  li t1, 0x122
  and t0, t0, t1
  li t1, 0x120
  bne t0, t1, failh

  j pass

failh:
  li t0, 0xEE00
  add t0, t0, s1
  sw t0, 0(s0)
1:
  j 1b

fail1:
  li t0, 0xEE01
  j report
fail2:
  li t0, 0xEE02
  j report
fail3:
  li t0, 0xEE03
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
