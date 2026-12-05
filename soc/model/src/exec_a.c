/// @file exec_a.c
/// @brief RV32A `.w` atomics with a single global word reservation.
///
/// @details
/// Implements LR.W, SC.W, and the nine AMO word operations. The machine
/// model is single-threaded and executes one hart at a time, so the
/// reservation is one file-scope word record rather than per-hart state.
/// That is the simple global reservation used here:
///
/// - LR.W reads a word and replaces the reservation with that word address;
/// - SC.W succeeds only when the reservation is live and covers the same
///   word, writes the store data only on success, always clears the
///   reservation, and writes 0 (success) or 1 (failure) to `rd`;
/// - every normal store, every AMO, and every misaligned atomic clears the
///   reservation, which the ISA permits.
///
/// The `aq` and `rl` bits are accepted and ignored: the model has no
/// out-of-order or speculative memory effects, so every access is already
/// ordered. All accesses are word-sized and go through `bus_read()` and
/// `bus_write()`.
///
/// A misaligned access stops the hart with the load cause for LR.W and the
/// store cause for SC.W and AMO, matching the RTL trap classification.
///
/// @see decode.c
/// @see exec_i.c
/// @see roco_model/machine.h

#include <stdint.h>

#include "roco_model/machine.h"

/// @brief Whether the single-word LR/SC reservation is currently held.
static int reservation_valid;

/// @brief Word address covered by the live reservation.
static uint32_t reservation_addr;

/// @brief Clear the global LR/SC reservation.
///
/// @details Called by every normal store in `src/exec_i.c`, by SC.W, and by
/// every AMO. Clearing on any store is stronger than required but permitted
/// by the ISA and keeps the model free of address filtering.
void roco_reservation_clear(void) {
  reservation_valid = 0;
}

/// @brief Convert a trap cause into the internal halt-request code.
/// @param cause `ROCO_CAUSE_*` value describing why the hart stopped.
/// @return Nonzero code with cause zero still distinguishable from success.
static int halt_request(uint32_t cause) {
  return (int)cause + 1;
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
static uint32_t less_signed(uint32_t a, uint32_t b) {
  return ((a ^ 0x80000000u) < (b ^ 0x80000000u)) ? 1u : 0u;
}

/// @brief Test whether a word address is naturally aligned.
/// @param addr Byte address.
/// @return Nonzero when @p addr is a multiple of four.
static int is_word_aligned(uint32_t addr) {
  return (addr & 0x3u) == 0u;
}

/// @brief Compute the value an AMO writes back to memory.
/// @param funct5 AMO operation selector.
/// @param old_word Value read from memory.
/// @param operand Value from `rs2`.
/// @return New memory word.
static uint32_t amo_result(uint32_t funct5, uint32_t old_word,
                           uint32_t operand) {
  switch (funct5) {
  case 0x00u: /* AMOADD.W */
    return old_word + operand;
  case 0x01u: /* AMOSWAP.W */
    return operand;
  case 0x04u: /* AMOXOR.W */
    return old_word ^ operand;
  case 0x08u: /* AMOOR.W */
    return old_word | operand;
  case 0x0Cu: /* AMOAND.W */
    return old_word & operand;
  case 0x10u: /* AMOMIN.W */
    return (less_signed(old_word, operand) != 0u) ? old_word : operand;
  case 0x14u: /* AMOMAX.W */
    return (less_signed(operand, old_word) != 0u) ? old_word : operand;
  case 0x18u: /* AMOMINU.W */
    return (old_word < operand) ? old_word : operand;
  case 0x1Cu: /* AMOMAXU.W */
  default:
    return (old_word > operand) ? old_word : operand;
  }
}

/// @brief Execute an RV32A `.w` instruction.
/// @param m Machine owning memory and devices.
/// @param h Hart executing the instruction.
/// @param insn Validated instruction word.
/// @param pc Address of the instruction.
/// @return Zero when retired, or a nonzero halt request.
int roco_exec_a(machine_t *m, hart_t *h, uint32_t insn, uint32_t pc) {
  const uint32_t funct5 = (insn >> 27) & 0x1Fu;
  const uint32_t rd = (insn >> 7) & 0x1Fu;
  const uint32_t rs1 = (insn >> 15) & 0x1Fu;
  const uint32_t rs2 = (insn >> 20) & 0x1Fu;
  const uint32_t addr = h->x[rs1];

  if (!is_word_aligned(addr)) {
    /* A trap clears the reservation in the RTL, so clear it here before
       requesting the trap. */
    roco_reservation_clear();
    return halt_request((funct5 == 0x02u) ? ROCO_CAUSE_LOAD_MISALIGNED
                                          : ROCO_CAUSE_STORE_MISALIGNED);
  }

  if (funct5 == 0x02u) { /* LR.W: load permission, cause 13 on fault. */
    uint32_t paddr = addr;
    const uint32_t page_cause =
        roco_mmu_translate(m, h, addr, ROCO_MMU_LOAD, &paddr);
    if (page_cause != 0u) {
      return halt_request(page_cause);
    }
    const uint32_t old_word = bus_read(m, paddr, 4u);
    reservation_valid = 1;
    reservation_addr = paddr;
    write_rd(h, rd, old_word);
    h->pc = pc + 4u;
    return 0;
  }

  if (funct5 == 0x03u) { /* SC.W: store permission, cause 15 on fault. */
    uint32_t paddr = addr;
    const uint32_t page_cause =
        roco_mmu_translate(m, h, addr, ROCO_MMU_STORE, &paddr);
    if (page_cause != 0u) {
      roco_reservation_clear();
      return halt_request(page_cause);
    }
    const int success =
        (reservation_valid != 0) && (reservation_addr == paddr);
    reservation_valid = 0;
    if (success != 0) {
      bus_write(m, paddr, 4u, h->x[rs2]);
    }
    write_rd(h, rd, (success != 0) ? 0u : 1u);
    h->pc = pc + 4u;
    return 0;
  }

  /* AMOSWAP, AMOADD, AMOXOR, AMOAND, AMOOR, AMOMIN/MAX, AMOMINU/MAXU. */
  uint32_t paddr = addr;
  const uint32_t page_cause =
      roco_mmu_translate(m, h, addr, ROCO_MMU_STORE, &paddr);
  if (page_cause != 0u) {
    roco_reservation_clear();
    return halt_request(page_cause);
  }
  const uint32_t old_word = bus_read(m, paddr, 4u);
  const uint32_t new_word = amo_result(funct5, old_word, h->x[rs2]);
  bus_write(m, paddr, 4u, new_word);
  roco_reservation_clear();
  write_rd(h, rd, old_word);
  h->pc = pc + 4u;
  return 0;
}
