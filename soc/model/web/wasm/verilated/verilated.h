#ifndef ROCO_WASM_VERILATED_H
#define ROCO_WASM_VERILATED_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// Minimal freestanding C++20 runtime support required by Verilator-generated C++.
namespace std {

using ::size_t;
using ::free;

enum class align_val_t : size_t {};

template <typename T>
class reference_wrapper {
  T* m_ptr;

public:
  constexpr reference_wrapper(T& ref) noexcept : m_ptr(&ref) {}
  constexpr T& get() const noexcept { return *m_ptr; }
  constexpr operator T&() const noexcept { return *m_ptr; }
};

template <typename T>
constexpr reference_wrapper<T> ref(T& value) noexcept {
  return reference_wrapper<T>(value);
}

class string {
  char* m_data = nullptr;
  size_t m_len = 0;
  size_t m_cap = 0;

  void reserve_raw(size_t need) {
    if (need <= m_cap) return;
    size_t cap = m_cap ? m_cap * 2 : 32;
    while (cap < need) cap *= 2;
    char* next = static_cast<char*>(::realloc(m_data, cap));
    if (!next) ::abort();
    m_data = next;
    m_cap = cap;
  }

public:
  static constexpr size_t npos = static_cast<size_t>(-1);
  using size_type = size_t;

  string() = default;
  string(const char* s) { assign(s ? s : ""); }
  string(const char* s, size_t n) { assign(s, n); }
  string(const string& other) { assign(other.c_str(), other.m_len); }
  string(string&& other) noexcept : m_data(other.m_data), m_len(other.m_len), m_cap(other.m_cap) {
    other.m_data = nullptr;
    other.m_len = 0;
    other.m_cap = 0;
  }
  ~string() { ::free(m_data); }

  string& operator=(const string& other) {
    if (this != &other) assign(other.c_str(), other.m_len);
    return *this;
  }
  string& operator=(string&& other) noexcept {
    if (this != &other) {
      ::free(m_data);
      m_data = other.m_data;
      m_len = other.m_len;
      m_cap = other.m_cap;
      other.m_data = nullptr;
      other.m_len = 0;
      other.m_cap = 0;
    }
    return *this;
  }
  string& operator=(const char* s) {
    assign(s ? s : "");
    return *this;
  }

  void assign(const char* s) { assign(s, ::strlen(s)); }
  void assign(const char* s, size_t n) {
    reserve_raw(n + 1);
    if (n) ::memcpy(m_data, s, n);
    m_data[n] = '\0';
    m_len = n;
  }

  void append(const char* s, size_t n) {
    if (!n) return;
    reserve_raw(m_len + n + 1);
    ::memcpy(m_data + m_len, s, n);
    m_len += n;
    m_data[m_len] = '\0';
  }
  void append(const char* s) { append(s, ::strlen(s)); }
  void push_back(char c) {
    reserve_raw(m_len + 2);
    m_data[m_len++] = c;
    m_data[m_len] = '\0';
  }
  string& operator+=(char c) {
    push_back(c);
    return *this;
  }
  string& operator+=(const char* s) {
    append(s);
    return *this;
  }
  string& operator+=(const string& other) {
    append(other.c_str(), other.m_len);
    return *this;
  }

  const char* c_str() const noexcept { return m_data ? m_data : ""; }
  size_t size() const noexcept { return m_len; }
  bool empty() const noexcept { return m_len == 0; }
  void clear() noexcept {
    m_len = 0;
    if (m_data) m_data[0] = '\0';
  }

  size_t rfind(char ch) const noexcept {
    for (size_t i = m_len; i > 0; --i) {
      if (m_data[i - 1] == ch) return i - 1;
    }
    return npos;
  }
};

}  // namespace std

inline void* operator new(size_t, void* p) noexcept { return p; }
void* operator new(size_t size);
void* operator new[](size_t size);
void* operator new(size_t size, std::align_val_t align);
void* operator new[](size_t size, std::align_val_t align);
void operator delete(void* ptr) noexcept;
void operator delete[](void* ptr) noexcept;
void operator delete(void* ptr, size_t) noexcept;
void operator delete[](void* ptr, size_t) noexcept;
void operator delete(void* ptr, std::align_val_t) noexcept;
void operator delete[](void* ptr, std::align_val_t) noexcept;
void operator delete(void* ptr, size_t, std::align_val_t) noexcept;
void operator delete[](void* ptr, size_t, std::align_val_t) noexcept;

// Verilator scalar types and attributes.
using CData = uint8_t;
using SData = uint16_t;
using IData = uint32_t;
using QData = uint64_t;
using EData = uint32_t;
using WData = EData;

#define VL_CACHE_LINE_BYTES 64
#define VL_ATTR_COLD __attribute__((cold))
#define VL_ATTR_UNUSED __attribute__((unused))
#define VL_CONSTINIT_CXX20 constinit
#define VL_NOT_FINAL
#define VL_LIKELY(x) __builtin_expect(!!(x), 1)
#define VL_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define VL_UNCOPYABLE(Type) \
  Type(const Type&) = delete; \
  Type& operator=(const Type&) = delete
#define VL_UNMOVABLE(Type) \
  Type(Type&&) = delete; \
  Type& operator=(Type&&) = delete

#define VL_IN8(name, msb, lsb) CData name
#define VL_IN16(name, msb, lsb) SData name
#define VL_IN(name, msb, lsb) IData name
#define VL_IN64(name, msb, lsb) QData name
#define VL_OUT8(name, msb, lsb) CData name
#define VL_OUT16(name, msb, lsb) SData name
#define VL_OUT(name, msb, lsb) IData name
#define VL_OUT64(name, msb, lsb) QData name

#define VL_DO_CLEAR(stmt, stmt2) \
  do { \
    stmt; \
    stmt2; \
  } while (false)
#define VL_DO_DANGLING(stmt, ptr) \
  do { \
    stmt; \
    ptr = nullptr; \
  } while (false)
#define VL_INPLACE_CONSTRUCT(obj, ...) new (&(obj)) decltype(obj)(__VA_ARGS__)
#define VL_INPLACE_DESTRUCT(obj) \
  do { \
    using T_Obj = decltype(obj); \
    (obj).~T_Obj(); \
  } while (false)

#define VL_DEBUG_IF(stmt) do {} while (false)
#define VL_DBG_MSGF(...) do {} while (false)
#define VL_DBG_MSGS(...) do {} while (false)
#define VL_WRITEF_NX(...) do {} while (false)
#define VL_STOP_MT(...) do {} while (false)
#define VL_FATAL_MT(...) ::abort()
#define VL_TIME_UNITED_Q(scale) (0ULL)

// Wide vector and unpacked array containers.
constexpr int VL_EDATASIZE = 32;
constexpr int VL_IDATASIZE = 32;
constexpr int VL_QUADSIZE = 64;
constexpr int VL_SIZEBITS_E = 31;
constexpr int VL_SIZEBITS_I = 31;
constexpr int VL_SIZEBITS_Q = 63;

constexpr int VL_WORDS_I(int obits) { return (obits + VL_EDATASIZE - 1) / VL_EDATASIZE; }
constexpr int VL_BITWORD_E(int bit) { return bit / VL_EDATASIZE; }
constexpr int VL_BITBIT_E(int bit) { return bit & VL_SIZEBITS_E; }
constexpr int VL_BITBIT_I(int bit) { return bit & VL_SIZEBITS_I; }
constexpr int VL_BITBIT_Q(int bit) { return bit & VL_SIZEBITS_Q; }

constexpr EData VL_MASK_E(int nbits) {
  return (nbits & VL_SIZEBITS_E) ? ((1U << (nbits & VL_SIZEBITS_E)) - 1U) : ~0U;
}
constexpr IData VL_MASK_I(int nbits) {
  return (nbits & VL_SIZEBITS_I) ? ((1U << (nbits & VL_SIZEBITS_I)) - 1U) : ~0U;
}
constexpr QData VL_MASK_Q(int nbits) {
  return (nbits & VL_SIZEBITS_Q) ? ((1ULL << (nbits & VL_SIZEBITS_Q)) - 1ULL) : ~0ULL;
}

template <size_t N_Words>
struct VlWide final {
  static constexpr size_t Words = N_Words;
  EData m_storage[N_Words];

  EData& operator[](size_t index) { return m_storage[index]; }
  const EData& operator[](size_t index) const { return m_storage[index]; }
  EData* data() { return m_storage; }
  const EData* data() const { return m_storage; }
  size_t size() const { return N_Words; }
  bool operator==(const VlWide<N_Words>& that) const {
    return ::memcmp(m_storage, that.m_storage, N_Words * sizeof(EData)) == 0;
  }
  bool operator!=(const VlWide<N_Words>& that) const { return !(*this == that); }
};

class WDataInP final {
  const WData* m_p;

public:
  WDataInP(const WData* p) : m_p(p) {}
  template <size_t N>
  WDataInP(const VlWide<N>& w) : m_p(w.data()) {}
  operator const WData*() const { return m_p; }
  const WData& operator[](size_t i) const { return m_p[i]; }
};

class WDataOutP final {
  WData* m_p;

public:
  WDataOutP(WData* p) : m_p(p) {}
  template <size_t N>
  WDataOutP(VlWide<N>& w) : m_p(w.data()) {}
  operator WData*() const { return m_p; }
  WData& operator[](size_t i) const { return m_p[i]; }
};

template <typename T_Value, size_t N_Depth>
class VlUnpacked final {
public:
  T_Value m_storage[N_Depth];

  T_Value* data() { return &m_storage[0]; }
  constexpr const T_Value* data() const { return &m_storage[0]; }
  constexpr size_t size() const { return N_Depth; }
  T_Value& operator[](size_t index) { return m_storage[index]; }
  const T_Value& operator[](size_t index) const { return m_storage[index]; }
  bool operator==(const VlUnpacked& rhs) const {
    for (size_t i = 0; i < N_Depth; ++i) {
      if (!(m_storage[i] == rhs.m_storage[i])) return false;
    }
    return true;
  }
  bool operator!=(const VlUnpacked& rhs) const { return !(*this == rhs); }
  bool eq(const VlUnpacked& rhs) const { return *this == rhs; }
  bool neq(const VlUnpacked& rhs) const { return *this != rhs; }
  void assign(const VlUnpacked& rhs) {
    for (size_t i = 0; i < N_Depth; ++i) m_storage[i] = rhs.m_storage[i];
  }
};

template <size_t N_Idx, size_t N_Rank, typename T_Target>
struct VlApplyIndices {
  static auto& apply(T_Target& target, const size_t* indices) {
    return VlApplyIndices<N_Idx + 1, N_Rank, decltype(target[0])>::apply(
        target[indices[N_Idx]], indices);
  }
};

template <size_t N_Rank, typename T_Target>
struct VlApplyIndices<N_Rank, N_Rank, T_Target> {
  static T_Target& apply(T_Target& target, const size_t*) { return target; }
};

template <typename T_Target, bool Partial, typename T_Element, size_t N_Rank>
class VlNBACommitQueue;

template <typename T_Target, typename T_Element, size_t N_Rank>
class VlNBACommitQueue<T_Target, false, T_Element, N_Rank> final {
  struct Entry {
    T_Element value;
    size_t indices[N_Rank];
  };
  Entry* m_data = nullptr;
  size_t m_len = 0;
  size_t m_cap = 0;

public:
  VlNBACommitQueue() = default;
  ~VlNBACommitQueue() { ::free(m_data); }
  VL_UNCOPYABLE(VlNBACommitQueue);

  template <typename... T_Args>
  void enqueue(const T_Element& value, T_Args... indices) {
    if (m_len == m_cap) {
      m_cap = m_cap ? m_cap * 2 : 8;
      m_data = static_cast<Entry*>(::realloc(m_data, m_cap * sizeof(Entry)));
      if (!m_data) ::abort();
    }
    m_data[m_len++] = Entry{value, {static_cast<size_t>(indices)...}};
  }

  template <typename T_Commit>
  void commit(T_Commit& target) {
    for (size_t i = 0; i < m_len; ++i) {
      VlApplyIndices<0, N_Rank, T_Commit>::apply(target, m_data[i].indices) = m_data[i].value;
    }
    m_len = 0;
  }
};

template <typename T_Target, typename T_Element, size_t N_Rank>
class VlNBACommitQueue<T_Target, true, T_Element, N_Rank> final {
  struct Entry {
    T_Element value;
    T_Element mask;
    size_t indices[N_Rank];
  };
  Entry* m_data = nullptr;
  size_t m_len = 0;
  size_t m_cap = 0;

public:
  VlNBACommitQueue() = default;
  ~VlNBACommitQueue() { ::free(m_data); }
  VL_UNCOPYABLE(VlNBACommitQueue);

  template <typename... T_Args>
  void enqueue(const T_Element& value, const T_Element& mask, T_Args... indices) {
    if (m_len == m_cap) {
      m_cap = m_cap ? m_cap * 2 : 8;
      m_data = static_cast<Entry*>(::realloc(m_data, m_cap * sizeof(Entry)));
      if (!m_data) ::abort();
    }
    m_data[m_len++] = Entry{value, mask, {static_cast<size_t>(indices)...}};
  }

  template <typename T_Commit>
  void commit(T_Commit& target) {
    for (size_t i = 0; i < m_len; ++i) {
      auto& dst = VlApplyIndices<0, N_Rank, T_Commit>::apply(target, m_data[i].indices);
      dst = (dst & ~m_data[i].mask) | (m_data[i].value & m_data[i].mask);
    }
    m_len = 0;
  }
};

class VlDeleter final {
public:
  void deleteAll() {}
};

// Bit-manipulation helpers matching Verilator 5.054 semantics.
inline IData VL_EXTENDSIGN_I(int lbits, IData lhs) {
  return (0U - ((lhs) & (1U << (lbits - 1))));
}
inline QData VL_EXTENDSIGN_Q(int lbits, QData lhs) {
  return (0ULL - ((lhs) & (1ULL << (lbits - 1))));
}
inline IData VL_EXTENDS_II(int, int lbits, IData lhs) {
  return VL_EXTENDSIGN_I(lbits, lhs) | lhs;
}
inline QData VL_EXTENDS_QI(int, int lbits, QData lhs) {
  return VL_EXTENDSIGN_Q(lbits, lhs) | lhs;
}
inline QData VL_EXTENDS_QQ(int, int lbits, QData lhs) {
  return VL_EXTENDSIGN_Q(lbits, lhs) | lhs;
}

inline IData VL_REDXOR_2(IData r) { return r ^ (r >> 1); }
inline IData VL_REDXOR_4(IData r) { return static_cast<IData>(__builtin_parity(r)); }
inline IData VL_REDXOR_8(IData r) { return static_cast<IData>(__builtin_parity(r)); }
inline IData VL_REDXOR_16(IData r) { return static_cast<IData>(__builtin_parity(r)); }
inline IData VL_REDXOR_32(IData r) { return static_cast<IData>(__builtin_parity(r)); }
inline IData VL_REDXOR_64(QData r) { return static_cast<IData>(__builtin_parityll(r)); }

inline IData VL_SHIFTR_III(int, int, int, IData lhs, IData rhs) {
  if (VL_UNLIKELY(rhs >= static_cast<IData>(VL_IDATASIZE))) return 0;
  return lhs >> rhs;
}

inline IData VL_SHIFTRS_III(int obits, int lbits, int, IData lhs, IData rhs) {
  const IData sign = -(lhs >> (lbits - 1));
  if (VL_UNLIKELY(rhs >= static_cast<IData>(VL_IDATASIZE))) return sign & VL_MASK_I(obits);
  const IData signext = ~(VL_MASK_I(lbits) >> rhs);
  return (lhs >> rhs) | (sign & (signext & VL_MASK_I(obits)));
}

inline IData VL_MULS_III(int lbits, IData lhs, IData rhs) {
  const int32_t lhs_signed = static_cast<int32_t>(VL_EXTENDS_II(32, lbits, lhs));
  const int32_t rhs_signed = static_cast<int32_t>(VL_EXTENDS_II(32, lbits, rhs));
  return static_cast<uint32_t>(lhs_signed) * static_cast<uint32_t>(rhs_signed);
}

inline QData VL_MULS_QQQ(int lbits, QData lhs, QData rhs) {
  const int64_t lhs_signed = static_cast<int64_t>(VL_EXTENDS_QQ(64, lbits, lhs));
  const int64_t rhs_signed = static_cast<int64_t>(VL_EXTENDS_QQ(64, lbits, rhs));
  return static_cast<uint64_t>(lhs_signed) * static_cast<uint64_t>(rhs_signed);
}

inline IData VL_GTS_III(int lbits, IData lhs, IData rhs) {
  const int64_t a = static_cast<int64_t>(VL_EXTENDS_QQ(64, lbits, lhs));
  const int64_t b = static_cast<int64_t>(VL_EXTENDS_QQ(64, lbits, rhs));
  return a > b;
}

inline IData VL_GTES_III(int lbits, IData lhs, IData rhs) {
  const int64_t a = static_cast<int64_t>(VL_EXTENDS_QQ(64, lbits, lhs));
  const int64_t b = static_cast<int64_t>(VL_EXTENDS_QQ(64, lbits, rhs));
  return a >= b;
}

inline IData VL_LTS_III(int lbits, IData lhs, IData rhs) {
  const int64_t a = static_cast<int64_t>(VL_EXTENDS_QQ(64, lbits, lhs));
  const int64_t b = static_cast<int64_t>(VL_EXTENDS_QQ(64, lbits, rhs));
  return a < b;
}

inline IData VL_MATCHMASKED_I(int, IData lhs, WDataInP matchp) {
  size_t i = 0;
  while (true) {
    const IData mask = matchp[i * 2];
    const IData bits = matchp[i * 2 + 1];
    if ((mask & lhs) == bits) break;
    ++i;
  }
  return static_cast<IData>(i);
}

inline WDataOutP VL_ZERO_W(int obits, WDataOutP owp) {
  ::memset(static_cast<WData*>(owp), 0, static_cast<size_t>(VL_WORDS_I(obits)) * sizeof(EData));
  return owp;
}

inline void _vl_insert_WI(WDataOutP iowp, IData ld, int hbit, int lbit, int rbits = 0) {
  const int hoffset = VL_BITBIT_E(hbit);
  const int loffset = VL_BITBIT_E(lbit);
  const int roffset = VL_BITBIT_E(rbits);
  const int hword = VL_BITWORD_E(hbit);
  const int lword = VL_BITWORD_E(lbit);
  const int rword = VL_BITWORD_E(rbits);
  const EData cleanmask = hword == rword ? VL_MASK_E(roffset) : VL_MASK_E(0);

  if (hoffset == VL_SIZEBITS_E && loffset == 0) {
    iowp[lword] = ld & cleanmask;
  } else {
    const EData lde = static_cast<EData>(ld);
    if (hword == lword) {
      const EData insmask = VL_MASK_E(hoffset - loffset + 1) << loffset;
      iowp[lword] = (iowp[lword] & ~insmask) | ((lde << loffset) & (insmask & cleanmask));
    } else {
      const EData hinsmask = VL_MASK_E(hoffset + 1);
      const EData linsmask = VL_MASK_E((VL_EDATASIZE - 1) - loffset + 1) << loffset;
      const int nbitsonright = VL_EDATASIZE - loffset;
      iowp[lword] = (iowp[lword] & ~linsmask) | ((lde << loffset) & linsmask);
      if (rbits == 0 || hword <= rword) {
        iowp[hword] =
            (iowp[hword] & ~hinsmask) | ((lde >> nbitsonright) & (hinsmask & cleanmask));
      }
    }
  }
}

inline void VL_ASSIGNSEL_WI(int rbits, int obits, int lsb, WDataOutP iowp, IData rhs) {
  _vl_insert_WI(iowp, rhs, lsb + obits - 1, lsb, rbits);
}

uint64_t VL_MURMUR64_HASH(const char* key);
IData VL_SCOPED_RAND_RESET_I(int obits, uint64_t scopeHash, uint64_t salt);
QData VL_SCOPED_RAND_RESET_Q(int obits, uint64_t scopeHash, uint64_t salt);
WDataOutP VL_SCOPED_RAND_RESET_W(int obits, WDataOutP outwp, uint64_t scopeHash, uint64_t salt);
void VL_UNPACKED_FILL(void* arrayp, size_t elementBytes, size_t count);

// Public VPI / symbol-table metadata consumed by Vrtl__Syms__Slow.cpp and web/rtl.cpp.
enum VerilatedVarType : uint8_t {
  VLVT_UNKNOWN = 0,
  VLVT_PTR,
  VLVT_UINT8,
  VLVT_UINT16,
  VLVT_UINT32,
  VLVT_UINT64,
  VLVT_WDATA,
  VLVT_STRING,
  VLVT_REAL
};

enum VerilatedVarFlags : uint32_t {
  VLVD_0 = 0,
  VLVD_IN = 1,
  VLVD_OUT = 2,
  VLVD_INOUT = 3,
  VLVD_NODIR = 5,
  VLVF_MASK_DIR = 7,
  VLVF_PUB_RD = (1 << 8),
  VLVF_PUB_RW = (1 << 9),
  VLVF_DPI_CLAY = (1 << 10),
  VLVF_CONTINUOUSLY = (1 << 11),
  VLVF_FORCEABLE = (1 << 12),
  VLVF_SIGNED = (1 << 13),
  VLVF_BITVAR = (1 << 14),
  VLVF_NET = (1 << 15),
  VLVF_PACKED_AGG = (1 << 16),
  VLVF_PACKED_UNION = (1 << 17),
  VLVF_PACKED_MEMBER = (1 << 18),
  VLVF_PACKED_NEEDS_INDEX = (1 << 19),
  VLVF_DYNAMIC = (1 << 20)
};

struct VlVarTableEntry final {
  const char* namep;
  size_t byteOffset;
  const int32_t* dimsp;
  uint32_t vlflags;
  VerilatedVarType vltype;
  uint8_t udims;
  uint8_t pdims;
  uint32_t bitOffset = 0;
  uint32_t entSize = 0;
};

class VerilatedRange final {
public:
  int m_left = 0;
  int m_right = 0;

  VerilatedRange() = default;
  VerilatedRange(int left, int right) : m_left(left), m_right(right) {}
  int left() const { return m_left; }
  int right() const { return m_right; }
  int low() const { return m_left < m_right ? m_left : m_right; }
  int high() const { return m_left > m_right ? m_left : m_right; }
  int elements() const {
    return m_left >= m_right ? (m_left - m_right + 1) : (m_right - m_left + 1);
  }
};

class VerilatedVar final {
  const char* m_namep = nullptr;
  void* m_datap = nullptr;
  const int32_t* m_dimsp = nullptr;
  uint32_t m_vlflags = 0;
  VerilatedVarType m_vltype = VLVT_UNKNOWN;
  uint8_t m_udims = 0;
  uint8_t m_pdims = 0;
  bool m_isParam = false;
  uint32_t m_entSize = 0;
  uint32_t m_bitOffset = 0;

public:
  VerilatedVar() = default;
  VerilatedVar(const VlVarTableEntry& e, void* datap, bool isParam)
      : m_namep(e.namep),
        m_datap(datap),
        m_dimsp(e.dimsp),
        m_vlflags(e.vlflags),
        m_vltype(e.vltype),
        m_udims(e.udims),
        m_pdims(e.pdims),
        m_isParam(isParam),
        m_entSize(e.entSize),
        m_bitOffset(e.bitOffset) {}

  const char* name() const { return m_namep; }
  void* datap() const { return m_datap; }
  bool isParam() const { return m_isParam; }
  VerilatedVarType vltype() const { return m_vltype; }
  uint32_t bitOffset() const { return m_bitOffset; }
  int udims() const { return m_udims; }

  uint32_t entBits() const {
    uint32_t bits = 1;
    for (int d = 0; d < m_pdims; ++d) {
      const int left = m_dimsp[2 * (m_udims + d)];
      const int right = m_dimsp[2 * (m_udims + d) + 1];
      bits *= static_cast<uint32_t>(VerilatedRange(left, right).elements());
    }
    return bits;
  }

  uint32_t entSize() const {
    if (m_entSize) return m_entSize;
    switch (m_vltype) {
      case VLVT_PTR: return sizeof(void*);
      case VLVT_UINT8: return sizeof(CData);
      case VLVT_UINT16: return sizeof(SData);
      case VLVT_UINT32: return sizeof(IData);
      case VLVT_UINT64: return sizeof(QData);
      case VLVT_WDATA: return static_cast<uint32_t>(VL_WORDS_I(static_cast<int>(entBits()))) * sizeof(IData);
      default: return 0;
    }
  }

  int low(int dim) const {
    if (dim < 1 || dim > m_udims) return 0;
    const int left = m_dimsp[2 * (dim - 1)];
    const int right = m_dimsp[2 * (dim - 1) + 1];
    return VerilatedRange(left, right).low();
  }

  int elements(int dim) const {
    if (dim < 1 || dim > m_udims) return 0;
    const int left = m_dimsp[2 * (dim - 1)];
    const int right = m_dimsp[2 * (dim - 1) + 1];
    return VerilatedRange(left, right).elements();
  }
};

class VerilatedSyms;
struct VlScopeTableEntry;

class VerilatedScope final {
public:
  enum Type : uint8_t { SCOPE_MODULE, SCOPE_OTHER };

  struct VarList {
    VerilatedVar* data = nullptr;
    size_t len = 0;
    size_t cap = 0;
    void push(const VerilatedVar& v);
    ~VarList() { ::free(data); }
    const VerilatedVar* begin() const { return data; }
    const VerilatedVar* end() const { return data + len; }
  };

private:
  std::string m_name;
  VarList m_vars;

public:
  VerilatedScope(VerilatedSyms* symsp, const char* prefixp, const char* suffixp,
                 const char* identp, const char* defnamep, int8_t timeunit, Type type);
  ~VerilatedScope();

  const char* name() const { return m_name.c_str(); }
  const VarList* varsp() const { return m_vars.len ? &m_vars : nullptr; }

  void varsInsertFromTable(const VlVarTableEntry* entp, size_t n, void* basep);
  void paramsInsertFromTable(const VlVarTableEntry* entp, size_t n, const void* const* paramPtrsp);
  static void scopesConstructFromTable(const VlScopeTableEntry* entp, size_t n,
                                       VerilatedSyms* symsp, const std::string* topNamesp);
};

struct VlScopeTableEntry final {
  size_t ptrOffset;
  const char* namep;
  const char* identp;
  const char* defnamep;
  uint32_t topIndex;
  int8_t timeunit;
  VerilatedScope::Type type;
};

struct VerilatedScopeList {
  VerilatedScope** data = nullptr;
  size_t len = 0;
  size_t cap = 0;
  void add(VerilatedScope* s);
  void remove(VerilatedScope* s);
  VerilatedScope* const* begin() const { return data; }
  VerilatedScope* const* end() const { return data + len; }
};

class VerilatedModel;
class VerilatedTraceBaseC;

enum class VerilatedAssertCtlQuery : uint8_t {
  ASSERT_CTL_ON = 1,
  ASSERT_CTL_FAIL_ON = 2,
  ASSERT_CTL_PASS_ON = 3
};

class VerilatedContext final {
  int m_threads = 1;
  int8_t m_timeunit = -12;
  int8_t m_timeprecision = -12;

public:
  void threads(int n) { m_threads = n; }
  int threads() const { return m_threads; }
  void timeunit(int8_t v) { m_timeunit = v; }
  void timeprecision(int8_t v) { m_timeprecision = v; }
  void addModel(VerilatedModel*) {}
  void trace(VerilatedTraceBaseC*, int, int = 0) {}
  void executingFinal(bool) {}
  void prepareClone() {}
  void threadPoolpOnClone() {}
  template <int, int>
  bool assertCtlGet(VerilatedAssertCtlQuery) const {
    return false;
  }
  bool debug() const { return false; }
  uint64_t time() const { return 0; }
};

class VerilatedSyms {
public:
  VerilatedContext* const _vm_contextp__;
  void* __Vm_evalMsgQp = nullptr;

  explicit VerilatedSyms(VerilatedContext* contextp) : _vm_contextp__(contextp) {}
  virtual ~VerilatedSyms() = default;
  virtual const char* name() const = 0;
};

class VerilatedModel {
  VerilatedContext& m_context;

public:
  bool m_didInit = false;

  explicit VerilatedModel(VerilatedContext& context) : m_context(context) {}
  virtual ~VerilatedModel() = default;

  VerilatedContext* contextp() const { return &m_context; }
  virtual const char* hierName() const = 0;
  virtual const char* modelName() const = 0;
  virtual unsigned threads() const = 0;

protected:
  friend class VerilatedEvalLoop;
  virtual void evalBegin() = 0;
  virtual void evalEnd() = 0;
  virtual void evalStatic() = 0;
  virtual void evalInitial() = 0;
  virtual void evalSample() = 0;
  virtual bool evalStl(bool firstIteration) = 0;
  virtual bool evalIco(bool firstIteration) = 0;
  virtual bool evalAct() = 0;
  virtual bool evalInact() = 0;
  virtual bool evalNba() = 0;
  virtual bool evalObs() = 0;
  virtual bool evalReact() = 0;
  virtual void evalPostponed() = 0;
  virtual void dumpTriggersStl() = 0;
  virtual void dumpTriggersIco() = 0;
  virtual void dumpTriggersAct() = 0;
  virtual void dumpTriggersNba() = 0;
  virtual void dumpTriggersObs() = 0;
  virtual void dumpTriggersReact() = 0;
  virtual void evalFinal() = 0;
};

class VerilatedEvalLoop final {
  VerilatedModel& m_model;
  const uint32_t m_convergeLimit;

public:
  VerilatedEvalLoop(VerilatedModel& model, uint32_t convergeLimit)
      : m_model(model), m_convergeLimit(convergeLimit) {}
  VL_UNCOPYABLE(VerilatedEvalLoop);

  void eval();
};

class Verilated final {
public:
  static VerilatedContext* threadContextp();
  static const VerilatedScopeList* scopeList();
  static void registerScope(VerilatedScope* scope);
  static void unregisterScope(VerilatedScope* scope);
  static const char* catName(const char* n1, const char* n2, const char* delimiter = ".");
  static void stackCheck(int) {}
  static void endOfEval(void*) {}
  static bool debug() { return false; }
};

#endif
