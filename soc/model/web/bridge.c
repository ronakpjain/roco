#include <emscripten.h>
#include "roco_model/machine.h"

static machine_t soc;
static struct step_event {
  uint32_t hart, pc, fetched, word, translated, trap, cause;
  uint32_t read, write, address, value, size, tx;
} event;

void web_translation(void) { event.translated = 1; }
void web_trap(uint32_t cause) {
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
}

EMSCRIPTEN_KEEPALIVE uint8_t *reset_model(void) {
  if (soc.ram) machine_free(&soc);
  machine_init(&soc);
  machine_set_image(&soc, ROCO_SDRAM_BASE);
  uart_set_tx_sink(&soc, transmit, NULL);
  uart_set_rx_script(&soc, "");
  return soc.ram;
}

EMSCRIPTEN_KEEPALIVE void *advance(void) {
  event = (struct step_event){.hart = soc.current, .pc = soc.harts[soc.current].pc};
  machine_step(&soc);
  return &event;
}

EMSCRIPTEN_KEEPALIVE uint32_t reg(int id, int index) {
  hart_t *h = &soc.harts[id];
  if (index == 32) return h->pc;
  if (index == 33) return h->halted;
  if (index == 34) return soc.exit_code;
  return h->x[index];
}
