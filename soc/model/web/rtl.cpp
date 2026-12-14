#include <emscripten.h>
#include "Vrtl.h"

// Emscripten declares Linux affinity APIs but has no host CPU topology.
extern "C" int pthread_getaffinity_np(pthread_t, size_t, cpu_set_t *set) {
  CPU_ZERO(set);
  CPU_SET(0, set);
  return 0;
}
extern "C" int pthread_setaffinity_np(pthread_t, size_t, const cpu_set_t *) {
  return ENOTSUP;
}
extern "C" int sched_getcpu() { return 0; }

static Vrtl *top;
static uint32_t sample[16];

static void memory_edge() {
  top->mem_clk = 1;
  top->eval();
  sample[12] |= top->signals[12] & 1;
  top->mem_clk = 0;
  top->eval();
}

extern "C" EMSCRIPTEN_KEEPALIVE uint32_t *cycle() {
  // Sample core handshakes before the rising edge and both memory beats.
  for (int i = 0; i < 16; ++i) sample[i] = top->signals[i];
  top->clk = 1;
  top->eval();
  memory_edge();
  top->clk = 0;
  top->eval();
  memory_edge();
  return sample;
}

extern "C" EMSCRIPTEN_KEEPALIVE void boot(const uint32_t *data, int words) {
  delete top;
  Verilated::threadContextp()->threads(1);
  top = new Vrtl;
  top->rst = 1;
  top->load = 1;
  top->eval();
  for (int i = 0; i < words; ++i) {
    top->index = i;
    top->word = data[i];
    memory_edge();
  }
  top->load = 0;
  for (int i = 0; i < 8; ++i) cycle();
  top->rst = 0;
  top->eval();
}
