#include <emscripten.h>
#include "Vrtl.h"
#include "verilated_syms.h"
#include <sstream>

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
static uint32_t sample[32];
static bool pending;

// Export descriptors once per boot. Read the selected nets in place instead
// of serializing the whole hierarchy (including SDRAM) every cycle.
extern "C" EMSCRIPTEN_KEEPALIVE const char *catalog() {
  static std::string names;
  std::ostringstream out;
  for (const auto &[name, scope] : *Verilated::scopeNameMap()) {
    if (!scope->varsp()) continue;
    for (const auto &[key, v] : *scope->varsp()) {
      if (!v.datap() || !v.entSize() || v.isParam() || v.vltype() == VLVT_PTR) continue;
      out << name << '\t' << key << '\t' << reinterpret_cast<uintptr_t>(v.datap())
          << '\t' << v.entBits() << '\t' << v.entSize() << '\t' << v.bitOffset();
      for (int d = 1; d <= v.udims(); ++d)
        out << '\t' << v.low(d) << ':' << v.elements(d);
      out << '\n';
    }
  }
  names = out.str();
  return names.c_str();
}

static void memory_edge() {
  top->mem_clk = 1;
  top->eval();
  sample[12] |= top->signals[12] & 1;
  top->mem_clk = 0;
  top->eval();
}

static void clock_pair() {
  top->clk = 1;
  top->eval();
  memory_edge();
  top->clk = 0;
  top->eval();
  memory_edge();
}

extern "C" EMSCRIPTEN_KEEPALIVE uint32_t *cycle() {
  // Leave the model at the sampled edge for read-only signal inspection.
  sample[12] = 0;
  if (pending) clock_pair();
  pending = true;
  const uint32_t memory_activity = sample[12];
  for (int i = 0; i < 32; ++i) sample[i] = top->signals[i];
  sample[12] |= memory_activity;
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
  for (int i = 0; i < 8; ++i) clock_pair();
  pending = false;
  top->rst = 0;
  top->eval();
}
