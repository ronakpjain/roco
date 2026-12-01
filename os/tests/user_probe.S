# Isolation probe for the probe image.
#
# Runs as U mode on hart 1 and deliberately loads from 0x10000000, which is
# identity-mapped for supervisor access only. The expected result is a load
# page fault (cause 13), a panic report, and testbench exit code 1293.
.section .text
.globl main

# A U-mode load from an identity-mapped, S-only kernel page must trap to S.
# Reaching the epilogue is a test failure, not the expected path.
main:
    li t0, 0x10000000
    lw t1, 0(t0)
    li a0, 1  # Reaching this point is a test failure, not the expected trap.
    ret
