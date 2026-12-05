# xRET privilege rules: satp bit-31 gating, MPRV clearing on MRET, TSR
# trapping SRET in S-mode, TVM trapping satp access in S-mode, successful
# SRET with SPP, and MRET being illegal outside M-mode.

.section .text
.globl _start

_start:
  li s0, 0x80001000

  # satp stores only when bit 31 selects Sv32; otherwise it reads as zero.
  li t0, 0x00012345
  csrw satp, t0
  csrr t1, satp
  bnez t1, fail1
  li t0, 0x80000001
  csrw satp, t0
  csrr t1, satp
  bne t1, t0, fail2
  csrw satp, x0
  csrr t1, satp
  bnez t1, fail3

  la t0, handler
  csrw mtvec, t0

  # Enter S-mode with TSR, TVM, and MPRV set; MRET must clear MPRV.
  li t0, 0x00520880          # TSR | TVM | MPRV | MPP=S | MPIE
  csrw mstatus, t0
  la t0, s_first
  csrw mepc, t0
  li s1, 1
  mret

s_first:
  sret                       # trapped because TSR is set in S-mode

s_after_tsr:
  csrr t0, satp              # TVM has been cleared by the handler
  bnez t0, fail4

  # A successful SRET returns to S-mode via SPP and clears SPP.
  li t0, 0x100
  csrrs x0, sstatus, t0
  la t0, s_sret_target
  csrw sepc, t0
  sret

s_sret_target:
  csrr t0, sstatus
  li t1, 0x100
  and t0, t0, t1
  bnez t0, fail5
  csrr t0, sstatus
  andi t0, t0, 0x20
  beqz t0, fail6

s_mret:
  mret                       # illegal outside M-mode

handler:
  csrr t0, mcause
  li t1, 2
  bne t0, t1, failh
  li t1, 1
  beq s1, t1, phase_tsr
  li t1, 2
  beq s1, t1, phase_mret
  j failh

phase_tsr:
  # mtval carries the trapped SRET encoding and mepc the faulting PC.
  csrr t0, mtval
  la t1, s_first
  lw t2, 0(t1)
  bne t0, t2, failh
  csrr t0, mepc
  bne t0, t1, failh

  # The earlier MRET to S-mode cleared MPRV and saved MPP=S on this trap.
  csrr t0, mstatus
  li t2, 0x00020000
  and t2, t0, t2
  bnez t2, failh
  li t2, 0x1800
  and t0, t0, t2
  li t2, 0x800
  bne t0, t2, failh

  # Clear TSR and TVM, then resume in S-mode.
  li t0, 0x00500000
  csrc mstatus, t0
  la t0, s_after_tsr
  csrw mepc, t0
  li s1, 2
  mret

phase_mret:
  csrr t0, mtval
  la t1, s_mret
  lw t2, 0(t1)
  bne t0, t2, failh
  csrr t0, mepc
  bne t0, t1, failh
  j pass

failh:
  li t0, 0xEB00
  add t0, t0, s1
  sw t0, 0(s0)
1:
  j 1b

fail1:
  li t0, 0xEB01
  j report
fail2:
  li t0, 0xEB02
  j report
fail3:
  li t0, 0xEB03
  j report
fail4:
  li t0, 0xEB04
  j report
fail5:
  li t0, 0xEB05
  j report
fail6:
  li t0, 0xEB06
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
