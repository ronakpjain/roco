# Calls from the boot and supervisor assembly into the kernel compiler's
# entry table at 0x10010000. Each table word is a tail jump to its C function.
.section .text
.balign 4
.globl kernel_init, supervisor_main, supervisor_trap, machine_fatal, worker_loop
kernel_init:
    li t0, 0x10010000
    jr t0
supervisor_main:
    li t0, 0x10010004
    jr t0
supervisor_trap:
    li t0, 0x10010008
    jr t0
machine_fatal:
    li t0, 0x1001000c
    jr t0
worker_loop:
    li t0, 0x10010010
    jr t0
