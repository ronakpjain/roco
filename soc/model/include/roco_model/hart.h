/// @file hart.h
/// @brief Minimal per-hart architectural state and the execution hook.
///
/// @details
/// Milestone 1 models an RV32 hart as a register file, a program counter,
/// and a halted flag. That is deliberately the whole structure: CSRs, the
/// MMU, privilege state, counters, and vector registers will be added for
/// milestone 2. Keeping the layout minimal now lets the machine side and
/// the execution side evolve independently without either owning the other
/// side's state.
///
/// `hart_step()` is implemented by the CPU execution files. The machine
/// calls it once per scheduled instruction with the hart selected for this
/// step. The execution side may call the bus helpers declared in
/// machine.h and must update `pc` and `x[]` directly.
///
/// @see machine.h
/// @see arch.h

#ifndef ROCO_MODEL_HART_H
#define ROCO_MODEL_HART_H

#include <stdint.h>

/// @brief Opaque machine type, defined in machine.h.
struct machine;

/// @brief Alias used by the execution and machine interfaces.
typedef struct machine machine_t;

/// @brief Architectural state of one RV32 hart.
///
/// @note Milestone 2 extends this structure with CSRs, privilege mode,
///       MMU/TLB state, and performance counters; those fields do not
///       exist yet so that milestone 1 stays small.
typedef struct {
  uint32_t x[32]; ///< Integer register file; `x[0]` is hard-wired zero.
  uint32_t pc;    ///< Program counter of the next instruction.
  int halted;     ///< Nonzero when this hart must not be scheduled.
} hart_t;

/// @brief Execute one instruction on a hart.
///
/// The execution side implements this entry point. The machine calls it
/// once per scheduled instruction; the definition in src/hart.c documents
/// the parameter and return contract.
int hart_step(machine_t *m, hart_t *h);

#endif
