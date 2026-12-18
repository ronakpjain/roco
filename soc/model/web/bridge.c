#include <string.h>
#include "roco_model/machine.h"

#define WASM_EXPORT(name) __attribute__((export_name(name)))

static machine_t soc;
static uint8_t console_output[4096];
static unsigned console_count;
static uint64_t mode_steps[2][4];
static uint64_t traps[2];
static struct step_event {
  uint32_t hart, pc, fetched, word, translated, trap, cause;
  uint32_t read, write, address, value, size, tx;
} event;

void web_translation(void) { event.translated = 1; }
void web_trap(uint32_t cause) {
  traps[soc.current]++;
  event.trap = 1;
  event.cause = cause;
}

uint32_t __real_bus_fetch(machine_t *, uint32_t);
uint32_t __real_bus_read(machine_t *, uint32_t, unsigned);
void __real_bus_write(machine_t *, uint32_t, unsigned, uint32_t);

uint32_t __wrap_bus_fetch(machine_t *m, uint32_t addr) {
  event.fetched = 1;
  return event.word = __real_bus_fetch(m, addr);
}

uint32_t __wrap_bus_read(machine_t *m, uint32_t addr, unsigned size) {
  event.read = 1;
  event.address = addr;
  event.size = size;
  return event.value = __real_bus_read(m, addr, size);
}

void __wrap_bus_write(machine_t *m, uint32_t addr, unsigned size, uint32_t value) {
  event.write = 1;
  event.address = addr;
  event.size = size;
  event.value = value;
  __real_bus_write(m, addr, size, value);
}

static void transmit(void *ctx, uint8_t byte) {
  (void)ctx;
  event.tx = byte + 1u;
  if (console_count < sizeof console_output) console_output[console_count++] = byte;
}

WASM_EXPORT("reset_model") uint8_t *reset_model(void) {
  console_count = 0;
  memset(mode_steps, 0, sizeof mode_steps);
  memset(traps, 0, sizeof traps);
  if (soc.ram) machine_free(&soc);
  machine_init(&soc);
  machine_set_image(&soc, ROCO_SDRAM_BASE);
  uart_set_tx_sink(&soc, transmit, NULL);
  uart_set_rx_script(&soc, "");
  return soc.ram;
}

// The OS console has its own module instance. Stop each batch before the
// transmit buffer can overflow and let the browser drain it between calls.
WASM_EXPORT("run_console") unsigned run_console(unsigned budget) {
  console_count = 0;
  while (budget-- && console_count < sizeof console_output) {
    const int id = soc.current;
    const hart_t *h = &soc.harts[id];
    if (machine_all_halted(&soc)) break;
    mode_steps[id][h->mcycle == 0 ? ROCO_PRIV_M : h->priv]++;
    if (machine_step(&soc)) break;
  }
  return console_count;
}

WASM_EXPORT("console_bytes") uint8_t *console_bytes(void) { return console_output; }

WASM_EXPORT("input_byte") int input_byte(uint8_t byte) {
  if (soc.uart.count >= ROCO_UART_FIFO_SIZE) return 0;
  uart_rx_feed(&soc, byte);
  return 1;
}

WASM_EXPORT("ticks") double ticks(void) { return (double)soc.mtime; }
WASM_EXPORT("os_counter") double os_counter(int id, int index) {
  const hart_t *h = &soc.harts[id];
  if (index == 4) return (double)traps[id];
  if (index == 5) return (double)h->minstret;
  return (double)mode_steps[id][index];
}

WASM_EXPORT("advance") void *advance(void) {
  event = (struct step_event){.hart = soc.current, .pc = soc.harts[soc.current].pc};
  machine_step(&soc);
  return &event;
}

WASM_EXPORT("reg") uint32_t reg(int id, int index) {
  hart_t *h = &soc.harts[id];
  if (index == 32) return h->pc;
  if (index == 33) return h->halted;
  if (index == 34) return soc.exit_code;
  if (index == 35) return h->priv;
  if (index == 36) return h->satp;
  if (index == 37) return h->minstret;
  if (index == 38) return machine_all_halted(&soc);
  if (index == 39) return h->mstatus;
  if (index == 40) return h->mepc;
  if (index == 41) return h->mcause;
  if (index == 42) return h->mtval;
  if (index == 43) return h->sepc;
  if (index == 44) return h->scause;
  if (index == 45) return h->stval;
  if (index == 46 || index == 47) {
    const roco_tlb_t *tlb = index == 46 ? &h->mmu.itlb : &h->mmu.dtlb;
    unsigned valid = 0;
    for (unsigned n = 0; n < ROCO_TLB_ENTRIES; n++) valid += !!tlb->valid[n];
    return valid;
  }
  return h->x[index];
}
