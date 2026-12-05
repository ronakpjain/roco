# CSR access rules: reset values, WARL, sstatus view, write intent,
# read-only registers, nonexistent registers, and EPC/vector masking.

.section .text
.globl _start

_start:
  li s0, 0x80001000
  li s1, 0

  # Reset state: M-mode, mstatus.MPP = U, every implemented bit clear.
  csrr t0, mstatus
  bnez t0, fail1

  # Trap-vector mode 2/3 collapses to direct, base low bits clear.
  li t0, 0x10000006
  csrw mtvec, t0
  csrr t1, mtvec
  li t2, 0x10000004
  bne t1, t2, fail2

  li t0, 0x10000003
  csrw stvec, t0
  csrr t1, stvec
  li t2, 0x10000000
  bne t1, t2, fail3

  # MPP is WARL: encoding 2 reads back as U.
  li t0, 0x1000
  csrw mstatus, t0
  csrr t1, mstatus
  li t2, 0x1800
  and t1, t1, t2
  bnez t1, fail4

  # MPP = M reads back as M.
  li t0, 0x1800
  csrw mstatus, t0
  csrr t1, mstatus
  and t1, t1, t2
  bne t1, t2, fail5
  csrw mstatus, x0

  # CSRRS/CSRRC with the x0 field suppress the write.
  li t3, 0x12345678
  csrw mscratch, t3
  csrrs t1, mscratch, x0
  bne t1, t3, fail6
  csrrc x0, mscratch, x0
  csrr t1, mscratch
  bne t1, t3, fail7

  # A non-x0 source writes the read/modify/write result.
  li t4, 1
  csrrs x0, mscratch, t4
  csrr t1, mscratch
  li t2, 0x12345679
  bne t1, t2, fail8
  csrrc t1, mscratch, t4
  bne t1, t2, fail9
  csrr t1, mscratch
  bne t1, t3, fail10

  # Immediate forms suppress on zero and write on a nonzero field.
  csrrsi x0, mscratch, 0
  csrr t1, mscratch
  bne t1, t3, fail11
  csrrsi x0, mscratch, 2
  csrr t1, mscratch
  li t2, 0x1234567A
  bne t1, t2, fail12
  csrrci x0, mscratch, 2
  csrr t1, mscratch
  bne t1, t3, fail13
  csrrwi x0, mscratch, 0
  csrr t1, mscratch
  bnez t1, fail14

  # CSRRW always writes, including a zero source.
  li t3, 0xDEADBEEF
  csrrw x0, mscratch, t3
  csrr t1, mscratch
  bne t1, t3, fail15

  # mepc/sepc writes clear the low two bits.
  li t0, 0x10000007
  csrw mepc, t0
  csrr t1, mepc
  li t2, 0x10000004
  bne t1, t2, fail16
  csrw sepc, t0
  csrr t1, sepc
  bne t1, t2, fail17

  # sstatus is the SIE/SPIE/SPP/SUM/MXR view of mstatus.
  li t0, 0x000C0122
  csrw sstatus, t0
  csrr t1, sstatus
  bne t1, t0, fail18
  csrr t1, mstatus
  li t2, 0x000C0122
  and t1, t1, t2
  bne t1, t2, fail19

  # MPRV is not part of the supervisor view.
  li t0, 0x00020000
  csrrs x0, mstatus, t0
  csrr t1, sstatus
  and t1, t1, t0
  bnez t1, fail20
  csrw mstatus, x0

  # mie, mideleg, and mip write masks.
  li t0, 0xFFFFFFFF
  csrw mie, t0
  csrr t1, mie
  li t2, 0x00000AAA
  bne t1, t2, fail25
  csrw mie, x0

  li t0, 0xFFFFFFFF
  csrw mideleg, t0
  csrr t1, mideleg
  li t2, 0x00000222
  bne t1, t2, fail26
  csrw mideleg, x0

  li t0, 0xFFFFFFFF
  csrw mip, t0
  csrr t1, mip
  li t2, 0xFFFFFF55          # every implemented bit except the pending set
  and t1, t1, t2
  bnez t1, fail27
  csrw mip, x0

  # STIP is software-writable through mip and the delegated sip view.
  li t0, 0x20
  csrw mideleg, t0
  csrw sip, t0
  csrr t1, sip
  bne t1, t0, fail22
  csrr t1, mip
  and t1, t1, t0
  bne t1, t0, fail23
  csrw sip, x0
  csrr t1, sip
  bnez t1, fail24
  csrw mideleg, x0

  # A write to a read-only CSR raises illegal instruction with tval=insn.
  la t0, handler
  csrw mtvec, t0
  li s1, 1
fault_misa:
  csrrw x0, misa, x0
  li s1, 0

  # An implemented read of misa is fine.
  csrr t0, misa
  li t1, 0x40341101
  bne t0, t1, fail21

  # A nonexistent CSR raises illegal instruction.
  li s1, 2
fault_nonexist:
  csrr t0, 0x123
  li s1, 0

  j pass

handler:
  csrr t0, mcause
  li t1, 2
  bne t0, t1, failh
  li t1, 1
  beq s1, t1, check_misa
  j skip

check_misa:
  csrr t0, mtval
  la t1, fault_misa
  lw t2, 0(t1)
  bne t0, t2, failh
  csrr t0, mepc
  bne t0, t1, failh

skip:
  csrr t0, mepc
  addi t0, t0, 4
  csrw mepc, t0
  mret

failh:
  li t0, 0xEF00
  add t0, t0, s1
  sw t0, 0(s0)
1:
  j 1b

fail1:  li t0, 0xE001
  j report
fail2:  li t0, 0xE002
  j report
fail3:  li t0, 0xE003
  j report
fail4:  li t0, 0xE004
  j report
fail5:  li t0, 0xE005
  j report
fail6:  li t0, 0xE006
  j report
fail7:  li t0, 0xE007
  j report
fail8:  li t0, 0xE008
  j report
fail9:  li t0, 0xE009
  j report
fail10: li t0, 0xE00A
  j report
fail11: li t0, 0xE00B
  j report
fail12: li t0, 0xE00C
  j report
fail13: li t0, 0xE00D
  j report
fail14: li t0, 0xE00E
  j report
fail15: li t0, 0xE00F
  j report
fail16: li t0, 0xE010
  j report
fail17: li t0, 0xE011
  j report
fail18: li t0, 0xE012
  j report
fail19: li t0, 0xE013
  j report
fail20: li t0, 0xE014
  j report
fail21: li t0, 0xE015
  j report
fail22: li t0, 0xE016
  j report
fail23: li t0, 0xE017
  j report
fail24: li t0, 0xE018
  j report
fail25: li t0, 0xE019
  j report
fail26: li t0, 0xE01A
  j report
fail27: li t0, 0xE01B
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
