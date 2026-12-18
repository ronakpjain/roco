#include "Vrtl.h"
#include "verilated_syms.h"

#define WASM_EXPORT(name) __attribute__((export_name(name)))

static Vrtl *top;
static uint32_t sample[32];
static bool pending;

static void append_u64(std::string &out, uint64_t v) {
  char buf[24];
  size_t n = 0;
  do {
    buf[n++] = static_cast<char>('0' + (v % 10));
    v /= 10;
  } while (v);
  while (n) out.push_back(buf[--n]);
}

static void append_i64(std::string &out, int64_t v) {
  if (v < 0) {
    out.push_back('-');
    append_u64(out, static_cast<uint64_t>(-(v + 1)) + 1ULL);
  } else {
    append_u64(out, static_cast<uint64_t>(v));
  }
}

// Export descriptors once per boot. Read the selected nets in place instead
// of serializing the whole hierarchy (including SDRAM) every cycle.
extern "C" WASM_EXPORT("catalog") const char *catalog() {
  static std::string names;
  names.clear();
  for (const VerilatedScope *scope : *Verilated::scopeList()) {
    const auto *vars = scope->varsp();
    if (!vars) continue;
    const char *sname = scope->name();
    for (const VerilatedVar &v : *vars) {
      if (!v.datap() || !v.entSize() || v.isParam() || v.vltype() == VLVT_PTR) continue;
      names += sname;
      names += '\t';
      names += v.name();
      names += '\t';
      append_u64(names, reinterpret_cast<uintptr_t>(v.datap()));
      names += '\t';
      append_u64(names, v.entBits());
      names += '\t';
      append_u64(names, v.entSize());
      names += '\t';
      append_u64(names, v.bitOffset());
      for (int d = 1; d <= v.udims(); ++d) {
        names += '\t';
        append_i64(names, v.low(d));
        names += ':';
        append_i64(names, v.elements(d));
      }
      names += '\n';
    }
  }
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

extern "C" WASM_EXPORT("cycle") uint32_t *cycle() {
  // Leave the model at the sampled edge for read-only signal inspection.
  sample[12] = 0;
  if (pending) clock_pair();
  pending = true;
  const uint32_t memory_activity = sample[12];
  for (int i = 0; i < 32; ++i) sample[i] = top->signals[i];
  sample[12] |= memory_activity;
  return sample;
}

extern "C" WASM_EXPORT("boot") void boot(const uint32_t *data, int words) {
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
