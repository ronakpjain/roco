# Trap-cause coverage for the fast model.
#
# Each phase stores a phase number in s1 and executes one faulting
# instruction. The machine-mode handler checks mcause, mtval, and mepc, then
# skips the faulting instruction. A failure writes 0xF000 + phase to tohost;
# success writes 1.

.section .text
.globl _start

_start:
  li s0, 0x80001000             # tohost
  la t0, handler
  csrw mtvec, t0
  csrsi mstatus, 8             # MIE=1; no enabled interrupts pending

  # Phase 1: misaligned load, cause 4, mtval = data address.
  li s1, 1
  li a1, 0x10000001
fault_load:
  lw t0, 0(a1)

  # Phase 2: misaligned store, cause 6, mtval = data address.
  li s1, 2
  li a1, 0x10000000
fault_store:
  sw t0, 2(a1)

  # Phase 3: breakpoint, cause 3, mtval = 0.
  li s1, 3
fault_ebreak:
  ebreak

  # Phase 4: illegal instruction, cause 2, mtval = instruction word.
  li s1, 4
fault_illegal:
  .word 0x00000000

  # Phase 5: misaligned jump target, cause 0, mtval = faulting PC.
  li s1, 5
fault_jal:
  .word 0x0020006f              # jal x0, .+2

  # Phase 6: environment call from M-mode, cause 11, mtval = 0.
  li s1, 6
fault_ecall:
  ecall

  j pass

handler:
  csrr t0, mcause
  li t1, 1
  beq s1, t1, check_load
  li t1, 2
  beq s1, t1, check_store
  li t1, 3
  beq s1, t1, check_ebreak
  li t1, 4
  beq s1, t1, check_illegal
  li t1, 5
  beq s1, t1, check_jal
  li t1, 6
  beq s1, t1, check_ecall
  j failh

check_load:
  li t1, 4
  bne t0, t1, failh
  li t3, 0x10000001
  la t5, fault_load
  j check_tval

check_store:
  li t1, 6
  bne t0, t1, failh
  li t3, 0x10000002
  la t5, fault_store
  j check_tval

check_ebreak:
  li t1, 3
  bne t0, t1, failh
  li t3, 0
  la t5, fault_ebreak

  # Trap entry saved MPP=M and MPIE=MIE=1, and cleared MIE.
  csrr t2, mstatus
  li t4, 0x1800
  and t4, t2, t4
  li t2, 0x1800
  bne t4, t2, failh
  csrr t2, mstatus
  li t4, 0x88
  and t4, t2, t4
  li t2, 0x80
  bne t4, t2, failh
  j check_tval

check_illegal:
  li t1, 2
  bne t0, t1, failh
  li t3, 0
  la t5, fault_illegal
  j check_tval

check_jal:
  li t1, 0
  bne t0, t1, failh
  la t5, fault_jal
  mv t3, t5
  j check_tval

check_ecall:
  li t1, 11
  bne t0, t1, failh
  li t3, 0
  la t5, fault_ecall

check_tval:
  csrr t2, mtval
  bne t2, t3, failh
  csrr t2, mepc
  bne t2, t5, failh
  addi t5, t5, 4
  csrw mepc, t5
  mret

failh:
  li t0, 0xF000
  add t0, t0, s1
  sw t0, 0(s0)
1:
  j 1b

pass:
  li t0, 1
  sw t0, 0(s0)
1:
  j 1b
