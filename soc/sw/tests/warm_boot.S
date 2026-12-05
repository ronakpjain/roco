# Warm boot: a committed SDRAM entry resets both harts and starts hart0.
#
# The first image stages a payload word and two copied code blobs in SDRAM,
# poisons CSRs, pre-releases hart1 at an old entry, then writes the warm
# entry register. The copied trampoline checks the capability magic, the
# effective status/base registers, the cleared halt/exit and hart1 release,
# CSR reset, payload and timer retention, then releases hart1 from the
# ordinary mailbox. Any failure writes a nonzero tohost code.

.equ TOHOST, 0x80001000
.equ BOOT_STATUS, 0x80000100
.equ BOOT_BASE, 0x80000104
.equ BOOT_RESTART, 0x80000108
.equ WARM_BOOT, 0x8000010c
.equ HART1_ADDR, 0x80000110
.equ HART1_RELEASE, 0x80000114
.equ MTIME_LO, 0x80000118
.equ WARM_MAGIC, 0x52425731
.equ STAGE2_BASE, 0x10680000
.equ HART1_ENTRY, 0x10681000

.section .text.init
.globl _start
_start:
  li x31, TOHOST

  # The capability must be readable before any warm request.
  li s0, WARM_BOOT
  lw t0, 0(s0)
  li t1, WARM_MAGIC
  bne t0, t1, fail_init

  # Poison architectural state that a warm restart must reset.
  li t0, 0x8
  csrw mstatus, t0
  la t0, init_trap
  csrw mtvec, t0
  li t0, 0xdeadbeef
  csrw mscratch, t0

  # Stage a dirty payload word and a timer snapshot. The payload is only
  # safe if the boot maintenance path writes back both D-caches first.
  li s0, 0x10600000
  li t0, 0x5a5a5a5a
  sw t0, 0(s0)
  sw zero, 4(s0)
  li s0, MTIME_LO
  lw t0, 0(s0)
  li s1, 0x10600008
  sw t0, 0(s1)

  # Copy the position-independent stage2 and hart1 blobs into SDRAM.
  la s0, stage2_blob
  la s2, stage2_blob_end
  li s1, STAGE2_BASE
copy_stage2:
  bgeu s0, s2, copy_stage2_done
  lw t0, 0(s0)
  sw t0, 0(s1)
  addi s0, s0, 4
  addi s1, s1, 4
  j copy_stage2
copy_stage2_done:
  la s0, hart1_blob
  la s2, hart1_blob_end
  li s1, HART1_ENTRY
copy_hart1:
  bgeu s0, s2, copy_hart1_done
  lw t0, 0(s0)
  sw t0, 0(s1)
  addi s0, s0, 4
  addi s1, s1, 4
  j copy_hart1
copy_hart1_done:

  # Release hart1 at an old entry so the warm restart must clear it.
  la t0, old_hart1
  li s0, HART1_ADDR
  sw t0, 0(s0)
  li t0, 1
  li s0, HART1_RELEASE
  sw t0, 0(s0)

  # Full-word committed write of a word-aligned SDRAM entry.
  li s0, WARM_BOOT
  li t0, STAGE2_BASE
  sw t0, 0(s0)
  j fail_init_no_warm

init_trap:
  j fail_init
old_hart1:
  j old_hart1

fail_init_no_warm:
  li a0, 2
  sw a0, 0(x31)
1: j 1b
fail_init:
  li a0, 3
  sw a0, 0(x31)
1: j 1b

# Copied to STAGE2_BASE. All data addresses are absolute and the internal
# branches move with the blob, so this code does not depend on its link
# address.
.balign 4
stage2_blob:
  li s0, WARM_BOOT
  lw t0, 0(s0)
  li t1, WARM_MAGIC
  bne t0, t1, fail_s2_magic

  csrr t0, mhartid
  bnez t0, fail_s2_hart
  csrr t0, mtvec
  bnez t0, fail_s2_csr
  csrr t0, mstatus
  bnez t0, fail_s2_csr
  csrr t0, mscratch
  bnez t0, fail_s2_csr

  li s0, BOOT_STATUS
  lw t0, 0(s0)
  andi t0, t0, 1
  beqz t0, fail_s2_status
  li s0, BOOT_BASE
  lw t0, 0(s0)
  li t1, STAGE2_BASE
  bne t0, t1, fail_s2_base
  li s0, HART1_RELEASE
  lw t0, 0(s0)
  bnez t0, fail_s2_release
  li s0, TOHOST
  lw t0, 0(s0)
  bnez t0, fail_s2_tohost

  li s0, 0x10600000
  lw t0, 0(s0)
  li t1, 0x5a5a5a5a
  bne t0, t1, fail_s2_payload
  li s0, 0x10600008
  lw t0, 0(s0)
  li s0, MTIME_LO
  lw t1, 0(s0)
  bltu t1, t0, fail_s2_timer

  li t0, HART1_ENTRY
  li s0, HART1_ADDR
  sw t0, 0(s0)
  li t0, 1
  li s0, HART1_RELEASE
  sw t0, 0(s0)

  li s0, 0x10600004
  li t2, 100000
poll_hart1:
  lw t0, 0(s0)
  li t1, 0x1234abcd
  beq t0, t1, pass_s2
  addi t2, t2, -1
  bnez t2, poll_hart1
  j fail_s2_peer

pass_s2:
  li a0, 1
  li s0, TOHOST
  sw a0, 0(s0)
1: j 1b

fail_s2_magic:
  li a0, 10
  j halt_fail_s2
fail_s2_hart:
  li a0, 11
  j halt_fail_s2
fail_s2_csr:
  li a0, 12
  j halt_fail_s2
fail_s2_status:
  li a0, 13
  j halt_fail_s2
fail_s2_base:
  li a0, 14
  j halt_fail_s2
fail_s2_release:
  li a0, 15
  j halt_fail_s2
fail_s2_tohost:
  li a0, 16
  j halt_fail_s2
fail_s2_payload:
  li a0, 17
  j halt_fail_s2
fail_s2_timer:
  li a0, 18
  j halt_fail_s2
fail_s2_peer:
  li a0, 19
halt_fail_s2:
  li s0, TOHOST
  sw a0, 0(s0)
1: j 1b
stage2_blob_end:

# Copied to HART1_ENTRY and released through the ordinary mailbox.
.balign 4
hart1_blob:
  csrr t0, mhartid
  li t1, 1
  bne t0, t1, fail_h1
  csrr t0, mtvec
  bnez t0, fail_h1
  csrr t0, mstatus
  bnez t0, fail_h1
  li s0, 0x10600004
  li t0, 0x1234abcd
  sw t0, 0(s0)
1: j 1b
fail_h1:
  li a0, 20
  li s0, TOHOST
  sw a0, 0(s0)
1: j 1b
hart1_blob_end:
