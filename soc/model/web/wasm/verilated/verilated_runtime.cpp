#include "verilated.h"

extern "C" void __cxa_pure_virtual() { ::abort(); }
extern "C" int __cxa_atexit(void (*)(void*), void*, void*) { return 0; }

void* operator new(size_t size) {
  void* p = ::malloc(size);
  if (!p) ::abort();
  return p;
}
void* operator new[](size_t size) { return ::operator new(size); }
void* operator new(size_t size, std::align_val_t align) {
  void* p = ::aligned_alloc(static_cast<size_t>(align), size);
  if (!p) ::abort();
  return p;
}
void* operator new[](size_t size, std::align_val_t align) { return ::operator new(size, align); }
void operator delete(void* ptr) noexcept { ::free(ptr); }
void operator delete[](void* ptr) noexcept { ::free(ptr); }
void operator delete(void* ptr, size_t) noexcept { ::free(ptr); }
void operator delete[](void* ptr, size_t) noexcept { ::free(ptr); }
void operator delete(void* ptr, std::align_val_t) noexcept { ::free(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { ::free(ptr); }
void operator delete(void* ptr, size_t, std::align_val_t) noexcept { ::free(ptr); }
void operator delete[](void* ptr, size_t, std::align_val_t) noexcept { ::free(ptr); }

// --------------------------------------------------------------------------
// Global context and scope registry
// --------------------------------------------------------------------------

static VerilatedContext g_context;
static VerilatedScopeList g_scopes;

VerilatedContext* Verilated::threadContextp() { return &g_context; }
const VerilatedScopeList* Verilated::scopeList() { return &g_scopes; }

void VerilatedScopeList::add(VerilatedScope* s) {
  if (len == cap) {
    cap = cap ? cap * 2 : 64;
    data = static_cast<VerilatedScope**>(::realloc(data, cap * sizeof(VerilatedScope*)));
    if (!data) ::abort();
  }
  data[len++] = s;
}

void VerilatedScopeList::remove(VerilatedScope* s) {
  for (size_t i = 0; i < len; ++i) {
    if (data[i] == s) {
      data[i] = data[--len];
      return;
    }
  }
}

void Verilated::registerScope(VerilatedScope* scope) { g_scopes.add(scope); }
void Verilated::unregisterScope(VerilatedScope* scope) { g_scopes.remove(scope); }

const char* Verilated::catName(const char* n1, const char* n2, const char* delimiter) {
  static std::string buf;
  buf.clear();
  if (n1 && *n1) {
    buf += n1;
    if (n2 && *n2) buf += delimiter;
  }
  if (n2 && *n2) buf += n2;
  return buf.c_str();
}

// --------------------------------------------------------------------------
// VerilatedScope
// --------------------------------------------------------------------------

void VerilatedScope::VarList::push(const VerilatedVar& v) {
  if (len == cap) {
    cap = cap ? cap * 2 : 16;
    data = static_cast<VerilatedVar*>(::realloc(data, cap * sizeof(VerilatedVar)));
    if (!data) ::abort();
  }
  data[len++] = v;
}

VerilatedScope::VerilatedScope(VerilatedSyms*, const char* prefixp, const char* suffixp,
                               const char*, const char*, int8_t, Type) {
  if (prefixp && *prefixp) {
    m_name += prefixp;
    if (suffixp && *suffixp) m_name += '.';
  }
  if (suffixp && *suffixp) m_name += suffixp;
  Verilated::registerScope(this);
}

VerilatedScope::~VerilatedScope() { Verilated::unregisterScope(this); }

void VerilatedScope::varsInsertFromTable(const VlVarTableEntry* entp, size_t n, void* basep) {
  uint8_t* const base = static_cast<uint8_t*>(basep);
  for (size_t i = 0; i < n; ++i) {
    m_vars.push(VerilatedVar(entp[i], base + entp[i].byteOffset, false));
  }
}

void VerilatedScope::paramsInsertFromTable(const VlVarTableEntry* entp, size_t n,
                                           const void* const* paramPtrsp) {
  for (size_t i = 0; i < n; ++i) {
    m_vars.push(VerilatedVar(entp[i], const_cast<void*>(paramPtrsp[entp[i].byteOffset]), true));
  }
}

void VerilatedScope::scopesConstructFromTable(const VlScopeTableEntry* entp, size_t n,
                                              VerilatedSyms* symsp,
                                              const std::string* topNamesp) {
  uint8_t* const base = reinterpret_cast<uint8_t*>(symsp);
  for (size_t i = 0; i < n; ++i) {
    const VlScopeTableEntry& e = entp[i];
    VerilatedScope** const slotp = reinterpret_cast<VerilatedScope**>(base + e.ptrOffset);
    const std::string& prefix = topNamesp[e.topIndex];
    const char* identp = e.identp;
    if (!*e.namep && e.topIndex > 0) {
      const size_t pos = prefix.rfind('.');
      identp = prefix.c_str() + (pos == std::string::npos ? 0 : pos + 1);
    }
    *slotp = new VerilatedScope{symsp,      prefix.c_str(), e.namep, identp,
                                e.defnamep, e.timeunit,     e.type};
  }
}

// --------------------------------------------------------------------------
// VerilatedEvalLoop (matches Verilator 5.054 scheduling regions)
// --------------------------------------------------------------------------

void VerilatedEvalLoop::eval() {
  m_model.evalBegin();

  if (VL_UNLIKELY(!m_model.m_didInit)) {
    m_model.evalStatic();
    m_model.evalInitial();
    uint32_t stlIter = 0;
    do {
      if (VL_UNLIKELY(++stlIter > m_convergeLimit)) ::abort();
    } while (m_model.evalStl(stlIter == 1));
    m_model.m_didInit = true;
  }

  m_model.evalSample();

  {
    uint32_t icoIter = 0;
    do {
      if (VL_UNLIKELY(++icoIter > m_convergeLimit)) ::abort();
    } while (m_model.evalIco(icoIter == 1));
  }

  uint32_t reactIter = 0;
  do {
    if (VL_UNLIKELY(++reactIter > m_convergeLimit)) ::abort();
    uint32_t obsIter = 0;
    do {
      if (VL_UNLIKELY(++obsIter > m_convergeLimit)) ::abort();
      uint32_t nbaIter = 0;
      do {
        if (VL_UNLIKELY(++nbaIter > m_convergeLimit)) ::abort();
        uint32_t inactIter = 0;
        do {
          if (VL_UNLIKELY(++inactIter > m_convergeLimit)) ::abort();
          uint32_t actIter = 0;
          do {
            if (VL_UNLIKELY(++actIter > m_convergeLimit)) ::abort();
          } while (m_model.evalAct());
        } while (m_model.evalInact());
      } while (m_model.evalNba());
    } while (m_model.evalObs());
  } while (m_model.evalReact());

  m_model.evalPostponed();
  m_model.evalEnd();
}

// --------------------------------------------------------------------------
// Reset / hashing helpers
// --------------------------------------------------------------------------

uint64_t VL_MURMUR64_HASH(const char* key) {
  uint64_t h = 0x9e3779b97f4a7c15ULL;
  if (!key) return h;
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(key); *p; ++p) {
    h ^= *p;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 31;
  }
  return h;
}

IData VL_SCOPED_RAND_RESET_I(int, uint64_t, uint64_t) { return 0; }
QData VL_SCOPED_RAND_RESET_Q(int, uint64_t, uint64_t) { return 0; }
WDataOutP VL_SCOPED_RAND_RESET_W(int obits, WDataOutP outwp, uint64_t, uint64_t) {
  return VL_ZERO_W(obits, outwp);
}

void VL_UNPACKED_FILL(void* arrayp, size_t elementBytes, size_t count) {
  char* const bytesp = static_cast<char*>(arrayp);
  const size_t totalBytes = elementBytes * count;
  bool zero = true;
  for (size_t i = 0; i < elementBytes; ++i) zero = zero && !bytesp[i];
  if (zero) {
    ::memset(bytesp + elementBytes, 0, totalBytes - elementBytes);
    return;
  }
  for (size_t filled = elementBytes; filled < totalBytes;) {
    const size_t rem = totalBytes - filled;
    const size_t chunk = filled < rem ? filled : rem;
    ::memcpy(bytesp + filled, bytesp, chunk);
    filled += chunk;
  }
}
