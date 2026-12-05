/// @file exec_i.c
/// @brief RV32I execution: integer ALU, control transfer, and memory access.
///
/// @details
/// Every function here is called only after `src/decode.c` has accepted the
/// instruction as part of the implemented subset. The execution path
/// therefore extracts operands, performs the operation, enforces `x0`,
/// and writes the next program counter.
///
/// Control transfers write `h->pc` themselves, including the fall-through
/// case, so `hart_step()` never has to guess whether a branch was taken.
/// Loads and stores always go through `bus_read()` and `bus_write()`;
/// this file performs no host I/O and touches no device registers directly.
///
/// Misaligned data accesses and misaligned jump/branch targets return a
/// trap request: `(int)ROCO_CAUSE_* + 1`; zero means the instruction
/// retired. `src/hart.c` turns the request into precise trap state
/// (causes 0, 4, and 6).
///
/// @see decode.c
/// @see roco_model/machine.h

#include <stdint.h>

#include "roco_model/machine.h"

/// @brief Clear the global LR/SC reservation after a normal store.
///
/// @details Defined in `src/exec_a.c`. Any store invalidates a reservation,
/// which is a permitted implementation choice and keeps the atomics simple.
void roco_reservation_clear(void);

/// @brief Convert a trap cause into the internal halt-request code.
/// @param cause `ROCO_CAUSE_*` value describing why the hart stopped.
/// @return Nonzero code with cause zero still distinguishable from success.
static int halt_request(uint32_t cause) {
  return (int)cause + 1;
}

/// @brief Mask @p value to @p bits and sign-extend it to 32 bits.
/// @param value Value whose low bits are meaningful.
/// @param bits Field width; must be between 1 and 31.
/// @return Two's-complement sign-extended 32-bit value.
///
/// @details Uses only unsigned arithmetic, so it does not depend on the
/// implementation-defined behavior of signed right shifts or narrowing
/// conversions.
static uint32_t sign_extend(uint32_t value, unsigned bits) {
  const uint32_t sign = 1u << (bits - 1u);
  const uint32_t mask = (1u << bits) - 1u;
  value &= mask;
  return (value ^ sign) - sign;
}

/// @brief Decode an I-type immediate.
/// @param insn Instruction word.
/// @return Sign-extended immediate.
static uint32_t imm_i(uint32_t insn) {
  return sign_extend(insn >> 20, 12u);
}

/// @brief Decode an S-type immediate.
/// @param insn Instruction word.
/// @return Sign-extended immediate.
static uint32_t imm_s(uint32_t insn) {
  const uint32_t raw =
      (((insn >> 25) & 0x7Fu) << 5u) | ((insn >> 7) & 0x1Fu);
  return sign_extend(raw, 12u);
}

/// @brief Decode a B-type immediate.
/// @param insn Instruction word.
/// @return Sign-extended immediate with bit zero clear.
static uint32_t imm_b(uint32_t insn) {
  const uint32_t raw = (((insn >> 31) & 0x1u) << 12u) |
                       (((insn >> 7) & 0x1u) << 11u) |
                       (((insn >> 25) & 0x3Fu) << 5u) |
                       (((insn >> 8) & 0xFu) << 1u);
  return sign_extend(raw, 13u);
}

/// @brief Decode a J-type immediate.
/// @param insn Instruction word.
/// @return Sign-extended immediate with bit zero clear.
static uint32_t imm_j(uint32_t insn) {
  const uint32_t raw = (((insn >> 31) & 0x1u) << 20u) |
                       (((insn >> 12) & 0xFFu) << 12u) |
                       (((insn >> 20) & 0x1u) << 11u) |
                       (((insn >> 21) & 0x3FFu) << 1u);
  return sign_extend(raw, 21u);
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

/// @brief Compare two 32-bit values as signed integers.
/// @param a Left operand.
/// @param b Right operand.
/// @return One when @p a is less than @p b as a signed value, else zero.
///
/// @details Flipping the sign bit turns signed ordering into unsigned
/// ordering without relying on implementation-defined conversions.
static uint32_t less_signed(uint32_t a, uint32_t b) {
  return ((a ^ 0x80000000u) < (b ^ 0x80000000u)) ? 1u : 0u;
}

/// @brief Arithmetic right shift by a 0..31 bit amount.
/// @param value Value to shift.
/// @param shamt Shift amount, already masked to five bits.
/// @return Sign-propagating shifted value.
static uint32_t sra32(uint32_t value, uint32_t shamt) {
  if (shamt == 0u) {
    return value;
  }
  uint32_t result = value >> shamt;
  if ((value & 0x80000000u) != 0u) {
    result |= 0xFFFFFFFFu << (32u - shamt);
  }
  return result;
}

/// @brief Test whether an address is naturally aligned for an access size.
/// @param addr Byte address.
/// @param size Access size in bytes, a power of two.
/// @return Nonzero when the access is aligned.
static int is_aligned(uint32_t addr, unsigned size) {
  return (addr & (uint32_t)(size - 1u)) == 0u;
}

/// @brief Evaluate a conditional branch.
/// @param funct3 Branch encoding.
/// @param a First source operand.
/// @param b Second source operand.
/// @return Nonzero when the branch is taken.
static int branch_taken(uint32_t funct3, uint32_t a, uint32_t b) {
  switch (funct3) {
  case 0x0u: /* BEQ */
    return a == b;
  case 0x1u: /* BNE */
    return a != b;
  case 0x4u: /* BLT */
    return less_signed(a, b) != 0u;
  case 0x5u: /* BGE */
    return less_signed(a, b) == 0u;
  case 0x6u: /* BLTU */
    return a < b;
  case 0x7u: /* BGEU */
    return a >= b;
  default:
    return 0;
  }
}

/// @brief Execute an OP-IMM instruction.
/// @param h Hart executing the instruction.
/// @param insn Instruction word.
/// @return Value to write to `rd`.
static uint32_t execute_op_imm(hart_t *h, uint32_t insn) {
  const uint32_t funct3 = (insn >> 12) & 0x7u;
  const uint32_t rs1 = (insn >> 15) & 0x1Fu;
  const uint32_t shamt = (insn >> 20) & 0x1Fu;
  const uint32_t a = h->x[rs1];
  const uint32_t b = imm_i(insn);

  switch (funct3) {
  case 0x0u: /* ADDI */
    return a + b;
  case 0x1u: /* SLLI */
    return a << shamt;
  case 0x2u: /* SLTI */
    return less_signed(a, b);
  case 0x3u: /* SLTIU */
    return (a < b) ? 1u : 0u;
  case 0x4u: /* XORI */
    return a ^ b;
  case 0x5u: /* SRLI or SRAI */
    return ((insn & 0x40000000u) != 0u) ? sra32(a, shamt) : (a >> shamt);
  case 0x6u: /* ORI */
    return a | b;
  case 0x7u: /* ANDI */
  default:
    return a & b;
  }
}

/// @brief Execute a register-register OP instruction.
/// @param h Hart executing the instruction.
/// @param insn Instruction word.
/// @return Value to write to `rd`.
static uint32_t execute_op(hart_t *h, uint32_t insn) {
  const uint32_t funct3 = (insn >> 12) & 0x7u;
  const uint32_t rs1 = (insn >> 15) & 0x1Fu;
  const uint32_t rs2 = (insn >> 20) & 0x1Fu;
  const uint32_t shamt = h->x[rs2] & 0x1Fu;
  const uint32_t a = h->x[rs1];
  const uint32_t b = h->x[rs2];

  switch (funct3) {
  case 0x0u: /* ADD or SUB */
    return ((insn & 0x40000000u) != 0u) ? (a - b) : (a + b);
  case 0x1u: /* SLL */
    return a << shamt;
  case 0x2u: /* SLT */
    return less_signed(a, b);
  case 0x3u: /* SLTU */
    return (a < b) ? 1u : 0u;
  case 0x4u: /* XOR */
    return a ^ b;
  case 0x5u: /* SRL or SRA */
    return ((insn & 0x40000000u) != 0u) ? sra32(a, shamt) : (a >> shamt);
  case 0x6u: /* OR */
    return a | b;
  case 0x7u: /* AND */
  default:
    return a & b;
  }
}

/// @brief Execute an RV32I instruction.
/// @param m Machine owning memory and devices.
/// @param h Hart executing the instruction.
/// @param insn Validated instruction word.
/// @param pc Address of the instruction.
/// @return Zero when retired, or a nonzero halt request.
int roco_exec_i(machine_t *m, hart_t *h, uint32_t insn, uint32_t pc) {
  const uint32_t opcode = insn & 0x7Fu;
  const uint32_t funct3 = (insn >> 12) & 0x7u;
  const uint32_t rd = (insn >> 7) & 0x1Fu;
  const uint32_t rs1 = (insn >> 15) & 0x1Fu;
  const uint32_t rs2 = (insn >> 20) & 0x1Fu;
  const uint32_t next_pc = pc + 4u;

  switch (opcode) {
  case 0x37u: /* LUI */
    write_rd(h, rd, insn & 0xFFFFF000u);
    h->pc = next_pc;
    return 0;

  case 0x17u: /* AUIPC */
    write_rd(h, rd, pc + (insn & 0xFFFFF000u));
    h->pc = next_pc;
    return 0;

  case 0x6Fu: { /* JAL */
    const uint32_t target = pc + imm_j(insn);
    if (!is_aligned(target, 4u)) {
      return halt_request(ROCO_CAUSE_INSTR_MISALIGNED);
    }
    write_rd(h, rd, next_pc);
    h->pc = target;
    return 0;
  }

  case 0x67u: { /* JALR */
    const uint32_t target = (h->x[rs1] + imm_i(insn)) & ~1u;
    if (!is_aligned(target, 4u)) {
      return halt_request(ROCO_CAUSE_INSTR_MISALIGNED);
    }
    write_rd(h, rd, next_pc);
    h->pc = target;
    return 0;
  }

  case 0x63u: { /* conditional branches */
    const uint32_t a = h->x[rs1];
    const uint32_t target = pc + imm_b(insn);
    if (branch_taken(funct3, a, h->x[rs2]) != 0) {
      if (!is_aligned(target, 4u)) {
        return halt_request(ROCO_CAUSE_INSTR_MISALIGNED);
      }
      h->pc = target;
    } else {
      h->pc = next_pc;
    }
    return 0;
  }

  case 0x03u: { /* loads */
    const uint32_t addr = h->x[rs1] + imm_i(insn);
    unsigned size = 4u;
    if ((funct3 == 0x0u) || (funct3 == 0x4u)) {
      size = 1u;
    } else if ((funct3 == 0x1u) || (funct3 == 0x5u)) {
      size = 2u;
    }
    if (!is_aligned(addr, size)) {
      return halt_request(ROCO_CAUSE_LOAD_MISALIGNED);
    }
    uint32_t paddr = addr;
    const uint32_t page_cause =
        roco_mmu_translate(m, h, addr, ROCO_MMU_LOAD, &paddr);
    if (page_cause != 0u) {
      return halt_request(page_cause);
    }
    uint32_t value = bus_read(m, paddr, size);
    if (funct3 == 0x0u) { /* LB */
      value = sign_extend(value, 8u);
    } else if (funct3 == 0x1u) { /* LH */
      value = sign_extend(value, 16u);
    }
    write_rd(h, rd, value);
    h->pc = next_pc;
    return 0;
  }

  case 0x23u: { /* stores */
    const uint32_t addr = h->x[rs1] + imm_s(insn);
    const unsigned size = 1u << funct3;
    if (!is_aligned(addr, size)) {
      return halt_request(ROCO_CAUSE_STORE_MISALIGNED);
    }
    uint32_t paddr = addr;
    const uint32_t page_cause =
        roco_mmu_translate(m, h, addr, ROCO_MMU_STORE, &paddr);
    if (page_cause != 0u) {
      roco_reservation_clear();
      return halt_request(page_cause);
    }
    bus_write(m, paddr, size, h->x[rs2]);
    roco_reservation_clear();
    h->pc = next_pc;
    return 0;
  }

  case 0x13u: /* OP-IMM */
    write_rd(h, rd, execute_op_imm(h, insn));
    h->pc = next_pc;
    return 0;

  case 0x33u: /* OP, validated to be a base-integer encoding */
    write_rd(h, rd, execute_op(h, insn));
    h->pc = next_pc;
    return 0;

  default:
    /* decode.c never dispatches another opcode here. */
    return halt_request(ROCO_CAUSE_ILLEGAL);
  }
}
