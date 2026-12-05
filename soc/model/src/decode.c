/// @file decode.c
/// @brief Instruction legality checking and execution dispatch.
///
/// @details
/// This file owns the architectural decode rules of the RTL decoder
/// (`soc/rtl/core/roco_cpu_decoder.sv`): the opcode, funct3, funct7, and
/// funct5 checks that separate an implemented instruction from an illegal
/// encoding, plus the two no-op memory-ordering instructions and the
/// milestone-1 SYSTEM behavior. Once an instruction is known to be
/// implemented it is handed to the matching execution file:
///
/// - `src/exec_i.c` for RV32I integer, control-transfer, and memory access;
/// - `src/exec_m.c` for the RV32M multiply/divide group;
/// - `src/exec_a.c` for RV32A `.w` atomics.
///
/// Milestone 1 has no trap machinery and no CSR file. An illegal encoding,
/// a SYSTEM encoding that milestone 1 cannot execute, or a misaligned
/// access therefore asks the hart to halt. A halt request is encoded as
/// `(int)cause + 1`, where `cause` is one of the `ROCO_CAUSE_*` values in
/// `roco_model/arch.h`; zero means the instruction retired. Using
/// `cause + 1` keeps cause zero (an instruction-address-misaligned fault)
/// distinguishable from success. `src/hart.c` is the only file that turns
/// that code into machine state.
///
/// @note The RTL treats `WFI` as a hint and retires it as a no-op. FENCE and
/// FENCE.I have no work to do in a model without caches, so all three are
/// retired here. Every other SYSTEM encoding is illegal until the
/// privilege/trap milestone supplies CSRs, MRET/SRET, and SFENCE.VMA.
///
/// @see roco_model/machine.h
/// @see roco_model/arch.h
/// @see hart.c

#include <stdint.h>

#include "roco_model/machine.h"

/// @name Execution entry points
/// The execution files define these; they assume the instruction was
/// validated here and only implement the architectural operation.
/// @{

/// @brief Execute an RV32I base integer instruction.
/// @param m Machine owning memory and devices.
/// @param h Hart executing the instruction.
/// @param insn Validated 32-bit instruction word.
/// @param pc Address of the instruction.
/// @return Zero when retired, or a halt request.
int roco_exec_i(machine_t *m, hart_t *h, uint32_t insn, uint32_t pc);

/// @brief Execute an RV32M multiply/divide instruction.
/// @param m Machine owning memory and devices.
/// @param h Hart executing the instruction.
/// @param insn Validated 32-bit instruction word.
/// @param pc Address of the instruction.
/// @return Zero when retired, or a halt request.
int roco_exec_m(machine_t *m, hart_t *h, uint32_t insn, uint32_t pc);

/// @brief Execute an RV32A `.w` atomic instruction.
/// @param m Machine owning memory and devices.
/// @param h Hart executing the instruction.
/// @param insn Validated 32-bit instruction word.
/// @param pc Address of the instruction.
/// @return Zero when retired, or a halt request.
int roco_exec_a(machine_t *m, hart_t *h, uint32_t insn, uint32_t pc);

/// @}

/// @brief Convert a trap cause into the internal halt-request code.
/// @param cause `ROCO_CAUSE_*` value describing why the hart stopped.
/// @return Nonzero code with cause zero still distinguishable from success.
static int halt_request(uint32_t cause) {
  return (int)cause + 1;
}

/// @brief Report that the current instruction is not implemented.
/// @return Halt request carrying the illegal-instruction cause.
static int illegal_instruction(void) {
  return halt_request(ROCO_CAUSE_ILLEGAL);
}

/// @brief Validate and execute one fetched instruction word.
/// @param m Machine owning memory and devices.
/// @param h Hart selected for this step.
/// @param insn Instruction word fetched at @p pc.
/// @param pc Address the instruction was fetched from.
/// @return Zero when the instruction retired and @p h->pc was advanced, or
///         a nonzero halt request.
///
/// @details
/// The checks mirror the RTL decoder exactly for the implemented subset:
///
/// - LUI, AUIPC, and JAL ignore funct3.
/// - JALR requires funct3 = 000.
/// - Branches accept funct3 000, 001, 100, 101, 110, and 111.
/// - Loads accept funct3 000, 001, 010, 100, and 101.
/// - Stores accept funct3 000, 001, and 010.
/// - OP-IMM accepts all funct3 values; SLLI requires funct7 = 0 and SRLI/SRAI
///   accept funct7 0 or 0x20.
/// - OP accepts funct7 0 for every funct3, funct7 0x20 only for SUB and SRA,
///   and funct7 0x01 for the eight RV32M operations.
/// - AMO requires funct3 010 and one of the implemented funct5 values;
///   LR.W also requires the rs2 field to be zero.
/// - FENCE and FENCE.I with funct3 000/001 are no-ops; any other funct3 is
///   illegal.
int roco_decode_execute(machine_t *m, hart_t *h, uint32_t insn, uint32_t pc) {
  const uint32_t opcode = insn & 0x7Fu;
  const uint32_t funct3 = (insn >> 12) & 0x7u;
  const uint32_t funct7 = (insn >> 25) & 0x7Fu;

  switch (opcode) {
  case 0x37u: /* LUI */
  case 0x17u: /* AUIPC */
  case 0x6Fu: /* JAL */
  case 0x03u: /* loads */
  case 0x23u: /* stores */
    return roco_exec_i(m, h, insn, pc);

  case 0x67u: /* JALR */
    if (funct3 != 0u) {
      return illegal_instruction();
    }
    return roco_exec_i(m, h, insn, pc);

  case 0x63u: /* conditional branches */
    if ((funct3 == 0x2u) || (funct3 == 0x3u)) {
      return illegal_instruction();
    }
    return roco_exec_i(m, h, insn, pc);

  case 0x13u: /* OP-IMM */
    if ((funct3 == 0x1u) && (funct7 != 0u)) {
      return illegal_instruction();
    }
    if ((funct3 == 0x5u) && (funct7 != 0u) && (funct7 != 0x20u)) {
      return illegal_instruction();
    }
    return roco_exec_i(m, h, insn, pc);

  case 0x33u: /* OP and RV32M */
    if (funct7 == 0x01u) {
      return roco_exec_m(m, h, insn, pc);
    }
    if (funct7 == 0u) {
      return roco_exec_i(m, h, insn, pc);
    }
    if ((funct7 == 0x20u) && ((funct3 == 0x0u) || (funct3 == 0x5u))) {
      return roco_exec_i(m, h, insn, pc);
    }
    return illegal_instruction();

  case 0x2Fu: { /* RV32A .w */
    const uint32_t funct5 = (insn >> 27) & 0x1Fu;
    if (funct3 != 0x2u) {
      return illegal_instruction();
    }
    switch (funct5) {
    case 0x02u: /* LR.W: the rs2 field must be zero. */
      if (((insn >> 20) & 0x1Fu) != 0u) {
        return illegal_instruction();
      }
      return roco_exec_a(m, h, insn, pc);
    case 0x03u: /* SC.W */
    case 0x00u: /* AMOADD.W */
    case 0x01u: /* AMOSWAP.W */
    case 0x04u: /* AMOXOR.W */
    case 0x08u: /* AMOOR.W */
    case 0x0Cu: /* AMOAND.W */
    case 0x10u: /* AMOMIN.W */
    case 0x14u: /* AMOMAX.W */
    case 0x18u: /* AMOMINU.W */
    case 0x1Cu: /* AMOMAXU.W */
      return roco_exec_a(m, h, insn, pc);
    default:
      return illegal_instruction();
    }
  }

  case 0x0Fu: /* FENCE and FENCE.I */
    if ((funct3 == 0x0u) || (funct3 == 0x1u)) {
      h->pc = pc + 4u;
      return 0;
    }
    return illegal_instruction();

  case 0x73u: /* SYSTEM */
    if (funct3 != 0u) {
      /* CSRs and the reserved funct3 = 100 encoding are milestone 2. */
      return illegal_instruction();
    }
    switch (insn >> 20) {
    case 0x000u: /* ECALL: temporary exit until SBI/traps exist. */
      return halt_request(ROCO_CAUSE_ECALL_M);
    case 0x001u: /* EBREAK */
      return halt_request(ROCO_CAUSE_BREAKPOINT);
    case 0x105u: /* WFI: architecturally a hint, retire as a no-op. */
      h->pc = pc + 4u;
      return 0;
    default:
      /* MRET, SRET, SFENCE.VMA, and all other SYSTEM encodings. */
      return illegal_instruction();
    }

  default:
    return illegal_instruction();
  }
}
