# Hart 0 prints the sequence computed by hart 1 in shared SDRAM.
  lui t0, 0x80000
  lui t1, 0x10001
  lla t2, worker
  sw t2, 0x110(t0)
  li t2, 1
  sw t2, 0x114(t0)
  li a0, 0
wait:
  lw a1, 0(t1)
  beq a1, a0, wait
  mv a0, a1
  addi a1, a1, 48
  sw a1, 0(t0)
  sw a0, 8(t1)
  li a2, 9
  bne a0, a2, wait
  li a1, 10
  sw a1, 0(t0)
  lui t0, 0x80001
  sw t2, 0(t0)
worker:
  lui t1, 0x10001
  li a0, 1
next:
  amoadd.w a1, a0, (t1)
  mul a2, a1, a1
  sw a2, 4(t1)
  addi a3, a1, 1
delay:
  lw a4, 8(t1)
  bne a4, a3, delay
  j next
