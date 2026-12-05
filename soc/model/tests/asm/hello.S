# Milestone-1 fixture for the fast Roco model.
#
# Transmit "HI\n" through the memory-mapped UART, then write 1 to the
# tohost register. The model reports PASS exit=1 when the tohost write
# halts both harts.

.section .text
.globl _start

_start:
  li t0, 0x80000000        # UART data register
  li t1, 'H'
  sw t1, 0(t0)
  li t1, 'I'
  sw t1, 0(t0)
  li t1, 10
  sw t1, 0(t0)

  li t0, 0x80001000        # tohost register
  li t1, 1
  sw t1, 0(t0)

done:
  j done
