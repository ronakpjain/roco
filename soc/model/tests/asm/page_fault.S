# Page-fault trap values: causes 13 and 15 report the faulting virtual
# address in stval and enter S-mode when delegated.

.section .text
.globl _start

_start:
  li s0, 0x80001000
  la t0, s_handler
  csrw stvec, t0
  la t0, m_handler
  csrw mtvec, t0

  # Identity-map the 4 MiB region containing the image and page tables.
  li t0, 0x10100000
  li t1, 0x040000CF            # 4 MiB leaf at PA 0x10000000, V R W X A D
  sw t1, 256(t0)

  # Enable Sv32 and delegate load/store page faults to S-mode.
  li t0, 0x80010100
  csrw satp, t0
  li t0, 0xB000                # medeleg bits 12, 13, and 15
  csrw medeleg, t0

  li t0, 0x880                 # MPIE | MPP=S
  csrw mstatus, t0
  la t0, s_load
  csrw mepc, t0
  li s1, 1
  mret

s_load:
  li t0, 0x90000000
fault_load:
  lw t1, 0(t0)
s_store:
  li t0, 0x90000004
fault_store:
  sw t1, 0(t0)
  j fail2

s_handler:
  li t1, 1
  beq s1, t1, phase_load
  li t1, 2
  beq s1, t1, phase_store
  li t1, 3
  beq s1, t1, phase_fetch
  j failh

phase_load:
  csrr t0, scause
  li t1, 13
  bne t0, t1, failh
  csrr t2, stval
  li t3, 0x90000000
  bne t2, t3, failh
  csrr t2, sepc
  la t3, fault_load
  bne t2, t3, failh
  la t3, s_store
  csrw sepc, t3
  li s1, 2
  sret

phase_store:
  csrr t0, scause
  li t1, 15
  bne t0, t1, failh
  csrr t2, stval
  li t3, 0x90000004
  bne t2, t3, failh
  csrr t2, sepc
  la t3, fault_store
  bne t2, t3, failh
  li t3, 0x90000000
  csrw sepc, t3
  li s1, 3
  sret

phase_fetch:
  csrr t0, scause
  li t1, 12
  bne t0, t1, failh
  csrr t2, stval
  li t3, 0x90000000
  bne t2, t3, failh
  csrr t2, sepc
  bne t2, t3, failh
  csrw satp, x0
  j pass

m_handler:
  j failh

failh:
  li t0, 0xE800
  add t0, t0, s1
  sw t0, 0(s0)
1:
  j 1b

fail2:
  li t0, 0xE802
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
