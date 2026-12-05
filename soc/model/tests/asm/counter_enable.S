# Counter CSRs: mcycle/minstret writes win over the retire increment, and
# cycle/instret reads are gated by mcounteren (S) and scounteren (U).

.section .text
.globl _start

_start:
  li s0, 0x80001000

  # mcycle is writable; the read observes the written value plus at most a
  # few steps of progress.
  li t0, 0x1000
  csrw mcycle, t0
  csrr t1, mcycle
  bltu t1, t0, fail1
  li t2, 0x2000
  bgeu t1, t2, fail2

  # A minstret write suppresses the retire increment for that instruction.
  li t0, 100
  csrw minstret, t0
  csrr t1, minstret
  li t2, 100
  bne t1, t2, fail3
  csrr t1, minstret
  beq t1, t2, fail4
  bltu t1, t2, fail4

  la t0, handler
  csrw mtvec, t0
  csrw mcounteren, x0

  # Enter S-mode with both user counters disabled.
  li t0, 0x880
  csrw mstatus, t0
  la t0, s_cycle_fault
  csrw mepc, t0
  li s1, 1
  mret

s_cycle_fault:
  csrr t0, cycle
s_after_c1:
  csrr t0, cycle
s_instret_fault:
  csrr t0, instret
s_after_c2:
  csrr t0, instret

  # Enter U-mode with scounteren clear; mcounteren has bits 0 and 2 set.
  csrw sstatus, x0
  la t0, u_cycle_fault
  csrw sepc, t0
  sret

u_cycle_fault:
  csrr t0, cycle
u_after_c1:
  csrr t0, cycle
u_instret_fault:
  csrr t0, instret
u_after_c2:
  csrr t0, instret
  j pass

handler:
  csrr t0, mcause
  li t1, 2
  bne t0, t1, failh
  li t1, 1
  beq s1, t1, phase_s_cycle
  li t1, 2
  beq s1, t1, phase_s_instret
  li t1, 3
  beq s1, t1, phase_u_cycle
  li t1, 4
  beq s1, t1, phase_u_instret
  j failh

phase_s_cycle:
  la t1, s_cycle_fault
  csrr t2, mepc
  bne t2, t1, failh
  csrr t2, mtval
  lw t3, 0(t1)
  bne t2, t3, failh
  csrsi mcounteren, 1
  la t1, s_after_c1
  csrw mepc, t1
  li s1, 2
  mret

phase_s_instret:
  la t1, s_instret_fault
  csrr t2, mepc
  bne t2, t1, failh
  csrr t2, mtval
  lw t3, 0(t1)
  bne t2, t3, failh
  csrsi mcounteren, 4
  la t1, s_after_c2
  csrw mepc, t1
  li s1, 3
  mret

phase_u_cycle:
  la t1, u_cycle_fault
  csrr t2, mepc
  bne t2, t1, failh
  csrr t2, mtval
  lw t3, 0(t1)
  bne t2, t3, failh
  csrsi scounteren, 1
  la t1, u_after_c1
  csrw mepc, t1
  li s1, 4
  mret

phase_u_instret:
  la t1, u_instret_fault
  csrr t2, mepc
  bne t2, t1, failh
  csrr t2, mtval
  lw t3, 0(t1)
  bne t2, t3, failh
  csrsi scounteren, 4
  la t1, u_after_c2
  csrw mepc, t1
  mret

failh:
  li t0, 0xEA00
  add t0, t0, s1
  sw t0, 0(s0)
1:
  j 1b

fail1:
  li t0, 0xEA01
  j report
fail2:
  li t0, 0xEA02
  j report
fail3:
  li t0, 0xEA03
  j report
fail4:
  li t0, 0xEA04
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
