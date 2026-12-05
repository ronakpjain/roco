# Wired interrupt lines and priority: MTIP comes from the timer, MSIP from
# the software mailbox and mip, and the machine set always wins. Within the
# winning set the order is MSI, MTI, SSI.

.section .text
.globl _start

_start:
  li s0, 0x80001000
  la t0, handler
  csrw mtvec, t0

  # MTIP is wired from the timer comparison (mtimecmp resets to zero).
  csrr t0, mip
  andi t0, t0, 0x80
  beqz t0, fail_timer

  # MSIP is wired from the per-hart software mailbox register.
  li t1, 0x80000050
  li t2, 1
  sw t2, 0(t1)
  csrr t0, mip
  andi t0, t0, 8
  beqz t0, fail_swip
  sw x0, 0(t1)
  csrr t0, mip
  andi t0, t0, 8
  bnez t0, fail_swip

  # Publish MSIP and SSIP, enable MSI/MTI/SSI, then enter M-mode interrupts.
  li t0, 0x0000000A           # MSIP | SSIP
  csrw mip, t0
  li t0, 0x0000008A           # MSIE | MTIE | SSIE
  csrw mie, t0
  csrsi mstatus, 8
after_enable:
  nop

  # All three interrupts have been handled by this point.
  li t0, 0
  csrw mip, t0
wfi_site:
  wfi                          # retires as a no-op with nothing pending
after_wfi:
  li s1, 3
  li t0, 8
  csrw mip, t0
after_wfi_enable:
  csrsi mstatus, 8
  j fail_state

handler:
  csrr t0, mcause
  csrr t2, mepc

  beqz s1, phase_msi
  li t1, 1
  beq s1, t1, phase_mti
  li t1, 2
  beq s1, t1, phase_ssi
  li t1, 3
  beq s1, t1, phase_wfi
  j failh

phase_msi:
  li t1, 0x80000003
  bne t0, t1, failh
  la t1, after_enable
  bne t2, t1, failh
  csrr t1, mtval
  bnez t1, failh
  li t1, 2                   # keep SSIP, clear MSIP
  csrw mip, t1
  li s1, 1
  mret

phase_mti:
  li t1, 0x80000007
  bne t0, t1, failh
  la t1, after_enable
  bne t2, t1, failh
  csrr t1, mtval
  bnez t1, failh
  # Clear the timer pending condition.
  li t1, 0x80000020
  li t3, 0xFFFFFFFF
  sw t3, 0(t1)
  sw t3, 4(t1)
  li s1, 2
  mret

phase_ssi:
  li t1, 0x80000001
  bne t0, t1, failh
  la t1, after_enable
  bne t2, t1, failh
  csrw mip, x0
  li s1, 2                   # retain phase for the SSI check
  j phase_ssi_done

phase_ssi_done:
  mret

phase_wfi:
  li t1, 0x80000003
  bne t0, t1, failh
  la t1, after_wfi_enable
  bne t2, t1, failh
  csrw mip, x0
  j pass

failh:
  li t0, 0xED00
  add t0, t0, s1
  sw t0, 0(s0)
1:
  j 1b

fail_timer:
  li t0, 0xED80
  j report
fail_swip:
  li t0, 0xED81
  j report
fail_state:
  li t0, 0xED82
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
