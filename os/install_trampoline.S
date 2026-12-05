# Position-independent SDRAM trampoline copied to 0x10681000 by
# install_kernel().  The device commit resets both harts and starts hart 0
# here in M mode.  This code uses only absolute constant loads and local
# branches, keeps no stack, copies the staged payload over the kernel load
# address, then fences and jumps to the new image.
#
# Staging contract:
#   0x10600000  payload
#   0x10680000  payload byte count
#   0x10681000  this trampoline

.section .text
.balign 4
.globl install_trampoline_start
.globl install_trampoline_end
.type install_trampoline_start, @function

install_trampoline_start:
  li t0, 0x10680000
  lw t1, 0(t0)
  li t2, 0x10600000
  li t3, 0x10000000
  li t4, 4

install_trampoline_words:
  bltu t1, t4, install_trampoline_tail
  lw t5, 0(t2)
  sw t5, 0(t3)
  addi t2, t2, 4
  addi t3, t3, 4
  addi t1, t1, -4
  j install_trampoline_words

install_trampoline_tail:
  beqz t1, install_trampoline_done
  lbu t5, 0(t2)
  sb t5, 0(t3)
  addi t2, t2, 1
  addi t3, t3, 1
  addi t1, t1, -1
  j install_trampoline_tail

install_trampoline_done:
  fence.i
  li t0, 0x10000000
  jr t0

install_trampoline_end:
.size install_trampoline_start, . - install_trampoline_start
