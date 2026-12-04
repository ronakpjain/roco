# Common user-mode startup for the roco demos.
#
# Each demo is linked independently at 0x00400000 with its own copy of
# this file and syscall.S. The kernel jumps to _start with:
#   pc = 0x00400000 (inside .text)
#   sp = 0x00410000 (top of the mapped user stack)
#   gp unset, all other registers zeroed
#
# The loader is responsible for loading .data and zeroing .bss; startup
# deliberately does not clear .bss so the worker demo can verify the
# loader's handling of both sections. The kernel seeds a0 = argc and
# a1 = argv before entering _start; both registers pass through to main.
# main() follows the usual C convention: zero means success. Returning
# from main calls exit(), which makes SYS_EXIT and never returns.

.section .text.init
.globl _start
.type _start, @function

_start:
  la gp, __global_pointer$
  call main
  tail exit             # status remains in a0
.size _start, . - _start
