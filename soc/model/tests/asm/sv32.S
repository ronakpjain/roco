# Sv32 translation test for the fast Roco model.
#
# Builds page tables in SDRAM, enables Sv32, checks identity translation,
# user/supervisor permissions, SUM/MXR, MPRV, the 4 MiB superpage path, TLB
# retention and invalidation, and page-fault causes 12/13/15. The image
# reports 1 through tohost on success and 0x100 | test-id on failure.

.equ ROOT_PA,      0x10100000
.equ L0_USER_PA,   0x10101000
.equ L0_SUP_PA,    0x10102000
.equ L0_MISC_PA,   0x10103000
.equ L0_EXEC_PA,   0x10104000
.equ PAGE_USER_A,  0x10105000
.equ PAGE_USER_B,  0x10106000
.equ PAGE_SUP_A,   0x10107000
.equ PAGE_SUP_B,   0x10108000
.equ PAGE_EXEC,    0x10109000
.equ PAGE_A0,      0x1010A000
.equ PAGE_D0,      0x1010B000
.equ PAGE_WNR,     0x1010C000
.equ PAGE_USER_X,  0x1010D000
.equ SUPER_BASE,   0x10400000

.equ VA_USER,      0x40000000
.equ VA_USER_X,    0x40001000
.equ VA_SUP,       0x50000000
.equ VA_SUPPG,     0x60000000
.equ VA_EXEC,      0x70000000
.equ VA_A0,        0x71000000
.equ VA_D0,        0x71001000
.equ VA_WNR,       0x71002000
.equ VA_MISALIGN,  0x72000000
.equ VA_UNMAPPED,  0x90000000

.equ FLAGS_S,      0xCF       # V R W X A D, supervisor
.equ FLAGS_U,      0xDF       # V R W X A D, user
.equ FLAGS_X,      0x49       # V X A, supervisor execute-only
.equ FLAGS_A0,     0x87       # V R W D, A clear
.equ FLAGS_D0,     0x47       # V R W A, D clear
.equ FLAGS_WNR,    0xC5       # V W A D, R clear

.equ MSTATUS_MPRV, 0x00020000
.equ MSTATUS_SUM,  0x00040000
.equ MSTATUS_MXR,  0x00080000
.equ MSTATUS_MPP_S, 0x00000800

.macro TEST n
  li   t0, \n
  la   t1, test_id
  sw   t0, 0(t1)
.endm

.macro NOFAULT
  la   t1, expect_cause
  sw   zero, 0(t1)
  la   t1, recover_pc
  sw   zero, 0(t1)
  la   t1, expect_ok
  sw   zero, 0(t1)
.endm

.macro EXPECT cause, tval, rec
  li   t0, \cause
  la   t1, expect_cause
  sw   t0, 0(t1)
  li   t0, \tval
  la   t1, expect_tval
  sw   t0, 0(t1)
  la   t0, \rec
  la   t1, recover_pc
  sw   t0, 0(t1)
  la   t1, expect_ok
  sw   zero, 0(t1)
.endm

.macro CHECK
  la   t1, expect_ok
  lw   t0, 0(t1)
  bnez t0, 1f
  la   t1, failed
  la   t2, test_id
  lw   t0, 0(t2)
  ori  t0, t0, 0x40
  sw   t0, 0(t1)
1:
  la   t1, recover_pc
  sw   zero, 0(t1)
  la   t1, expect_ok
  sw   zero, 0(t1)
.endm

.section .text
.globl _start

_start:
  la   sp, stack_top
  la   t0, m_trap
  csrw mtvec, t0

  # Root page table.
  li   t0, ROOT_PA
  li   t1, 0x040000CF          # identity 4 MiB superpage at 0x10000000
  sw   t1, 256(t0)             # root[64]
  li   t1, ((L0_USER_PA >> 12) << 10) | 1
  sw   t1, 1024(t0)            # root[256] for 0x40000000
  li   t1, ((L0_SUP_PA >> 12) << 10) | 1
  sw   t1, 1280(t0)            # root[320] for 0x50000000
  li   t1, 0x041000CF          # 4 MiB leaf 0x60000000 -> 0x10400000
  sw   t1, 1536(t0)            # root[384]
  li   t1, ((L0_EXEC_PA >> 12) << 10) | 1
  sw   t1, 1792(t0)            # root[448] for 0x70000000
  li   t1, ((L0_MISC_PA >> 12) << 10) | 1
  sw   t1, 1808(t0)            # root[452] for 0x71000000
  li   t1, 0x040004CF          # misaligned 4 MiB leaf
  sw   t1, 1824(t0)            # root[456] for 0x72000000

  # Level-0 tables.
  li   t0, L0_USER_PA
  li   t1, ((PAGE_USER_A >> 12) << 10) | FLAGS_U
  sw   t1, 0(t0)
  la   t2, user_stub
  li   t3, 0xFFFFF000
  and  t2, t2, t3
  srli t2, t2, 12
  slli t2, t2, 10
  ori  t2, t2, FLAGS_U
  sw   t2, 4(t0)               # VA_USER_X -> user_stub page

  li   t0, L0_SUP_PA
  li   t1, ((PAGE_SUP_A >> 12) << 10) | FLAGS_S
  sw   t1, 0(t0)

  li   t0, L0_EXEC_PA
  li   t1, ((PAGE_EXEC >> 12) << 10) | FLAGS_X
  sw   t1, 0(t0)

  li   t0, L0_MISC_PA
  li   t1, ((PAGE_A0 >> 12) << 10) | FLAGS_A0
  sw   t1, 0(t0)
  li   t1, ((PAGE_D0 >> 12) << 10) | FLAGS_D0
  sw   t1, 4(t0)
  li   t1, ((PAGE_WNR >> 12) << 10) | FLAGS_WNR
  sw   t1, 8(t0)

  # Test data, written physically before translation is enabled.
  li   t0, PAGE_USER_A
  li   t1, 0x11111111
  sw   t1, 0(t0)
  li   t0, PAGE_USER_B
  li   t1, 0x22222222
  sw   t1, 0(t0)
  li   t0, PAGE_SUP_A
  li   t1, 0x33333333
  sw   t1, 0(t0)
  li   t0, PAGE_SUP_B
  li   t1, 0x44444444
  sw   t1, 0(t0)
  li   t0, PAGE_EXEC
  li   t1, 0x55555555
  sw   t1, 0(t0)
  li   t0, PAGE_A0
  li   t1, 0x66666666
  sw   t1, 0(t0)
  li   t0, PAGE_D0
  li   t1, 0x77777777
  sw   t1, 0(t0)
  li   t0, PAGE_WNR
  li   t1, 0x88888888
  sw   t1, 0(t0)
  li   t0, SUPER_BASE
  li   t1, 0xAAAAAAAA
  sw   t1, 0(t0)
  li   t0, SUPER_BASE + 0x1000
  li   t1, 0xBBBBBBBB
  sw   t1, 0(t0)

  # Enable Sv32 with ROOT_PA and keep it for the mode switch.
  li   s2, 0x80000000 | (ROOT_PA >> 12)
  csrw satp, s2

  # MPRV with MPP=U: a supervisor page is not user-accessible.
  li   t0, 0
  csrw mstatus, t0
  TEST 1
  EXPECT 13, VA_SUP, mprv_load_rec
  li   t0, MSTATUS_MPRV
  csrw mstatus, t0
  li   s0, VA_SUP
  lw   t2, 0(s0)
mprv_load_rec:
  csrw mstatus, zero
  CHECK

  # MPRV with MPP=S: the supervisor page is accessible.
  li   t0, 0
  csrw mstatus, t0
  TEST 2
  NOFAULT
  li   t0, MSTATUS_MPRV | MSTATUS_MPP_S
  csrw mstatus, t0
  li   s0, VA_SUP
  lw   t2, 0(s0)
  li   t3, 0x33333333
  bne  t2, t3, fail_2
  csrw mstatus, zero

  # MPRV with MPP=S and SUM clear: a user page rejects data access.
  TEST 3
  EXPECT 15, VA_USER, mprv_user_store_rec
  li   t0, MSTATUS_MPRV | MSTATUS_MPP_S
  csrw mstatus, t0
  li   s0, VA_USER
  li   t2, 0x99999999
  sw   t2, 0(s0)
mprv_user_store_rec:
  csrw mstatus, zero
  CHECK

  # MPRV with MPP=S and SUM set: the user page accepts data access.
  TEST 4
  NOFAULT
  li   t0, MSTATUS_MPRV | MSTATUS_MPP_S | MSTATUS_SUM
  csrw mstatus, t0
  li   s0, VA_USER
  li   t2, 0x99999999
  sw   t2, 0(s0)
  lw   t3, 0(s0)
  bne  t3, t2, fail_4
  csrw mstatus, zero

  # MPRV with MPP=U: the user page is accessible.
  TEST 5
  NOFAULT
  li   t0, MSTATUS_MPRV
  csrw mstatus, t0
  li   s0, VA_USER
  lw   t2, 0(s0)
  li   t3, 0x99999999
  bne  t2, t3, fail_5
  csrw mstatus, zero

  # Effective M bypasses translation even with a bogus SATP, and M-mode
  # fetch bypasses regardless of SATP.
  TEST 6
  NOFAULT
  li   t0, 0x80000000
  csrw satp, t0
  li   s0, VA_UNMAPPED
  lw   t2, 0(s0)
  csrw satp, s2

  # Enter S-mode through MRET.
  li   t0, MSTATUS_MPP_S
  csrw mstatus, t0
  la   t0, smode_entry
  csrw mepc, t0
  mret

fail_2:
  li   t0, 2
  j    set_fail
fail_4:
  li   t0, 4
  j    set_fail
fail_5:
  li   t0, 5
  j    set_fail

smode_entry:
  la   sp, stack_top
  la   t0, s_trap
  csrw stvec, t0

  # SUM clear: user data faults for both load and store.
  TEST 7
  csrw sstatus, zero
  EXPECT 13, VA_USER, sum_load_rec
  li   s0, VA_USER
  lw   t2, 0(s0)
sum_load_rec:
  CHECK

  TEST 8
  EXPECT 15, VA_USER, sum_store_rec
  li   s0, VA_USER
  li   t2, 0x55555555
  sw   t2, 0(s0)
sum_store_rec:
  CHECK

  # SUM clear: S-mode fetch from a U page faults.
  TEST 9
  EXPECT 12, VA_USER_X, user_fetch_rec
  li   s0, VA_USER_X
  jalr ra, 0(s0)
user_fetch_rec:
  CHECK

  # SUM set: user data is accessible.
  TEST 10
  NOFAULT
  li   t0, MSTATUS_SUM
  csrs sstatus, t0
  li   s0, VA_USER
  lw   t2, 0(s0)
  li   t3, 0x99999999
  bne  t2, t3, fail_10

  # SUM set does not permit execution from a user page.
  TEST 11
  EXPECT 12, VA_USER_X, user_fetch_sum_rec
  li   s0, VA_USER_X
  jalr ra, 0(s0)
user_fetch_sum_rec:
  CHECK

  # MXR clear: an execute-only page is not readable.
  TEST 12
  csrw sstatus, zero
  EXPECT 13, VA_EXEC, mxr_off_rec
  li   s0, VA_EXEC
  lw   t2, 0(s0)
mxr_off_rec:
  CHECK

  # MXR set: the execute-only page is readable.
  TEST 13
  NOFAULT
  li   t0, MSTATUS_MXR
  csrs sstatus, t0
  li   s0, VA_EXEC
  lw   t2, 0(s0)
  li   t3, 0x55555555
  bne  t2, t3, fail_13
  csrw sstatus, zero

  # A clear faults both loads and stores.
  TEST 14
  EXPECT 13, VA_A0, a0_load_rec
  li   s0, VA_A0
  lw   t2, 0(s0)
a0_load_rec:
  CHECK

  TEST 15
  EXPECT 15, VA_A0, a0_store_rec
  li   s0, VA_A0
  li   t2, 0x12345678
  sw   t2, 0(s0)
a0_store_rec:
  CHECK

  # D clear permits loads but faults stores.
  TEST 16
  NOFAULT
  li   s0, VA_D0
  lw   t2, 0(s0)
  li   t3, 0x77777777
  bne  t2, t3, fail_16

  TEST 17
  EXPECT 15, VA_D0, d0_store_rec
  li   s0, VA_D0
  li   t2, 0x12345678
  sw   t2, 0(s0)
d0_store_rec:
  CHECK

  # W without R is an invalid PTE.
  TEST 18
  EXPECT 13, VA_WNR, wnr_load_rec
  li   s0, VA_WNR
  lw   t2, 0(s0)
wnr_load_rec:
  CHECK

  # A misaligned 4 MiB leaf faults.
  TEST 19
  EXPECT 13, VA_MISALIGN, misalign_rec
  li   s0, VA_MISALIGN
  lw   t2, 0(s0)
misalign_rec:
  CHECK

  # Unmapped accesses report causes 13, 15, and 12 with the faulting VA.
  TEST 20
  EXPECT 13, VA_UNMAPPED, unmapped_load_rec
  li   s0, VA_UNMAPPED
  lw   t2, 0(s0)
unmapped_load_rec:
  CHECK

  TEST 21
  EXPECT 15, VA_UNMAPPED, unmapped_store_rec
  li   s0, VA_UNMAPPED
  li   t2, 1
  sw   t2, 0(s0)
unmapped_store_rec:
  CHECK

  TEST 22
  EXPECT 12, VA_UNMAPPED, unmapped_fetch_rec
  li   s0, VA_UNMAPPED
  jalr ra, 0(s0)
unmapped_fetch_rec:
  CHECK

  # A 4 MiB superpage caches the two 4 KiB translations separately.
  TEST 23
  NOFAULT
  li   s0, VA_SUPPG
  lw   t2, 0(s0)
  li   t3, 0xAAAAAAAA
  bne  t2, t3, fail_23
  li   s0, VA_SUPPG + 0x1000
  lw   t2, 0(s0)
  li   t3, 0xBBBBBBBB
  bne  t2, t3, fail_23

  # A TLB hit keeps the old PTE until SFENCE.VMA or a satp write.
  TEST 24
  NOFAULT
  li   s0, VA_SUP
  lw   t2, 0(s0)
  li   t3, 0x33333333
  bne  t2, t3, fail_24

  li   t0, L0_SUP_PA
  li   t1, ((PAGE_SUP_B >> 12) << 10) | FLAGS_S
  sw   t1, 0(t0)
  .word 0x0000100F             # fence.i
  li   s0, VA_SUP
  lw   t2, 0(s0)
  li   t3, 0x33333333
  bne  t2, t3, fail_24

  sfence.vma zero, zero
  li   s0, VA_SUP
  lw   t2, 0(s0)
  li   t3, 0x44444444
  bne  t2, t3, fail_24

  TEST 25
  NOFAULT
  li   t0, L0_SUP_PA
  li   t1, ((PAGE_SUP_A >> 12) << 10) | FLAGS_S
  sw   t1, 0(t0)
  csrw satp, s2
  li   s0, VA_SUP
  lw   t2, 0(s0)
  li   t3, 0x33333333
  bne  t2, t3, fail_25

  j    report

fail_10:
  li   t0, 10
  j    set_fail
fail_13:
  li   t0, 13
  j    set_fail
fail_16:
  li   t0, 16
  j    set_fail
fail_23:
  li   t0, 23
  j    set_fail
fail_24:
  li   t0, 24
  j    set_fail
fail_25:
  li   t0, 25
  j    set_fail

set_fail:
  la   t1, failed
  sw   t0, 0(t1)

report:
  la   t0, failed
  lw   t1, 0(t0)
  bnez t1, report_fail
  li   t1, 1
  j    report_write
report_fail:
  ori  t1, t1, 0x100
report_write:
  csrw satp, zero
  li   t0, 0x80001000
  sw   t1, 0(t0)
1:
  j    1b

# S-mode trap handler.
s_trap:
  csrr t0, scause
  la   t1, expect_cause
  lw   t2, 0(t1)
  bne  t0, t2, s_bad
  csrr t0, stval
  la   t1, expect_tval
  lw   t2, 0(t1)
  bne  t0, t2, s_bad
  la   t1, expect_ok
  li   t0, 1
  sw   t0, 0(t1)
  la   t1, recover_pc
  lw   t0, 0(t1)
  bnez t0, 1f
  csrr t0, sepc
  addi t0, t0, 4
1:
  csrw sepc, t0
  sret
s_bad:
  la   t1, failed
  la   t2, test_id
  lw   t0, 0(t2)
  ori  t0, t0, 0x80
  sw   t0, 0(t1)
  la   t1, recover_pc
  lw   t0, 0(t1)
  bnez t0, 2f
  csrr t0, sepc
  addi t0, t0, 4
2:
  csrw sepc, t0
  sret

# M-mode trap handler.
m_trap:
  csrr t0, mcause
  la   t1, expect_cause
  lw   t2, 0(t1)
  bne  t0, t2, m_bad
  csrr t0, mtval
  la   t1, expect_tval
  lw   t2, 0(t1)
  bne  t0, t2, m_bad
  la   t1, expect_ok
  li   t0, 1
  sw   t0, 0(t1)
  la   t1, recover_pc
  lw   t0, 0(t1)
  bnez t0, 1f
  csrr t0, mepc
  addi t0, t0, 4
1:
  csrw mepc, t0
  mret
m_bad:
  la   t1, failed
  la   t2, test_id
  lw   t0, 0(t2)
  ori  t0, t0, 0x80
  sw   t0, 0(t1)
  la   t1, recover_pc
  lw   t0, 0(t1)
  bnez t0, 2f
  csrr t0, mepc
  addi t0, t0, 4
2:
  csrw mepc, t0
  mret

.align 12
user_stub:
  ret

.align 2
test_id:      .word 0
failed:       .word 0
expect_cause: .word 0
expect_tval:  .word 0
expect_ok:    .word 0
recover_pc:   .word 0

.align 4
stack:    .space 4096
stack_top:
