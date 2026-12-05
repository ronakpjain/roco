/// @file exec_m.c
/// @brief RV32M multiply and divide execution.
///
/// @details
/// Implements the eight RV32M operations with the standard RISC-V edge
/// cases:
///
/// - every divide by zero returns an all-ones quotient and the dividend as
///   the remainder;
/// - `INT32_MIN / -1` returns `INT32_MIN`, and `INT32_MIN % -1` returns zero;
/// - signed division truncates toward zero.
///
/// Products are formed in 64-bit arithmetic. Signed operands are converted
/// by subtracting 2^32 from values with bit 31 set, so the file does not rely
/// on implementation-defined narrowing conversions or signed overflow.
/// The high-half results extract bits 63:32 of the two's-complement product.
///
/// @see decode.c
/// @see roco_model/machine.h

#include <stdint.h>

#include "roco_model/machine.h"

/// @brief Interpret a 32-bit pattern as a signed 64-bit integer.
/// @param value Bit pattern to interpret.
/// @return Value in the range -2^31 through 2^31 - 1.
static int64_t signed32(uint32_t value) {
  if ((value & 0x80000000u) != 0u) {
    return (int64_t)value - 0x100000000LL;
  }
  return (int64_t)value;
}

/// @brief Write an integer register, preserving the hard-wired zero.
/// @param h Hart receiving the write.
/// @param rd Destination register number.
/// @param value Value to write.
static void write_rd(hart_t *h, uint32_t rd, uint32_t value) {
  if (rd != 0u) {
    h->x[rd] = value;
  }
}

/// @brief High 32 bits of a signed times signed product.
/// @param a Multiplicand.
/// @param b Multiplier.
/// @return Bits 63:32 of the two's-complement product.
static uint32_t mulh(uint32_t a, uint32_t b) {
  const int64_t product = signed32(a) * signed32(b);
  return (uint32_t)((uint64_t)product >> 32u);
}

/// @brief High 32 bits of a signed times unsigned product.
/// @param a Signed multiplicand.
/// @param b Unsigned multiplier.
/// @return Bits 63:32 of the two's-complement product.
static uint32_t mulhsu(uint32_t a, uint32_t b) {
  const int64_t product = signed32(a) * (int64_t)b;
  return (uint32_t)((uint64_t)product >> 32u);
}

/// @brief High 32 bits of an unsigned times unsigned product.
/// @param a Multiplicand.
/// @param b Multiplier.
/// @return Bits 63:32 of the product.
static uint32_t mulhu(uint32_t a, uint32_t b) {
  return (uint32_t)(((uint64_t)a * (uint64_t)b) >> 32u);
}

/// @brief Signed division with the RISC-V edge cases.
/// @param a Dividend.
/// @param b Divisor.
/// @return Quotient, or all ones when @p b is zero.
static uint32_t div_signed(uint32_t a, uint32_t b) {
  if (b == 0u) {
    return 0xFFFFFFFFu;
  }
  const int64_t quotient = signed32(a) / signed32(b);
  return (uint32_t)quotient;
}

/// @brief Unsigned division with the RISC-V edge case.
/// @param a Dividend.
/// @param b Divisor.
/// @return Quotient, or all ones when @p b is zero.
static uint32_t div_unsigned(uint32_t a, uint32_t b) {
  if (b == 0u) {
    return 0xFFFFFFFFu;
  }
  return a / b;
}

/// @brief Signed remainder with the RISC-V edge cases.
/// @param a Dividend.
/// @param b Divisor.
/// @return Remainder, or @p a when @p b is zero.
static uint32_t rem_signed(uint32_t a, uint32_t b) {
  if (b == 0u) {
    return a;
  }
  const int64_t remainder = signed32(a) % signed32(b);
  return (uint32_t)remainder;
}

/// @brief Unsigned remainder with the RISC-V edge case.
/// @param a Dividend.
/// @param b Divisor.
/// @return Remainder, or @p a when @p b is zero.
static uint32_t rem_unsigned(uint32_t a, uint32_t b) {
  if (b == 0u) {
    return a;
  }
  return a % b;
}

/// @brief Execute an RV32M multiply/divide instruction.
/// @param m Machine owning memory and devices; unused.
/// @param h Hart executing the instruction.
/// @param insn Validated instruction word with funct7 = 0000001.
/// @param pc Address of the instruction.
/// @return Zero after retiring the instruction.
int roco_exec_m(machine_t *m, hart_t *h, uint32_t insn, uint32_t pc) {
  (void)m;

  const uint32_t funct3 = (insn >> 12) & 0x7u;
  const uint32_t rd = (insn >> 7) & 0x1Fu;
  const uint32_t rs1 = (insn >> 15) & 0x1Fu;
  const uint32_t rs2 = (insn >> 20) & 0x1Fu;
  const uint32_t a = h->x[rs1];
  const uint32_t b = h->x[rs2];
  uint32_t result = 0;

  switch (funct3) {
  case 0x0u: /* MUL */
    result = (uint32_t)((uint64_t)a * (uint64_t)b);
    break;
  case 0x1u: /* MULH */
    result = mulh(a, b);
    break;
  case 0x2u: /* MULHSU */
    result = mulhsu(a, b);
    break;
  case 0x3u: /* MULHU */
    result = mulhu(a, b);
    break;
  case 0x4u: /* DIV */
    result = div_signed(a, b);
    break;
  case 0x5u: /* DIVU */
    result = div_unsigned(a, b);
    break;
  case 0x6u: /* REM */
    result = rem_signed(a, b);
    break;
  case 0x7u: /* REMU */
  default:
    result = rem_unsigned(a, b);
    break;
  }

  write_rd(h, rd, result);
  h->pc = pc + 4u;
  return 0;
}
