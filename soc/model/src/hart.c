/// @file hart.c
/// @brief Fetch, decode, execute, and retire one instruction.
///
/// @details
/// `hart_step()` is the execution-side entry point declared in
/// `roco_model/hart.h`. It implements milestone-1 physical addressing only:
/// the program counter is used as a byte address, the instruction word is
/// fetched through `bus_fetch()`, `src/decode.c` validates and dispatches the
/// instruction, and `h->pc` is left pointing at the next instruction.
///
/// Halt reporting
/// --------------
/// A zero return means the instruction retired normally. A nonzero return
/// asks `machine_step()` to mark the hart halted. The value is
/// `(int)cause + 1`, where @c cause is the `ROCO_CAUSE_*` number that
/// milestone 2 will deliver as a trap:
///
/// - 0 instruction-address-misaligned (fetch or jump target);
/// - 2 illegal instruction;
/// - 3 breakpoint (`EBREAK`);
/// - 4 load-address-misaligned;
/// - 6 store/AMO-address-misaligned;
/// - 11 environment call from M-mode (`ECALL`).
///
/// For `ECALL` and `EBREAK`, the temporary milestone-1 exit convention is to
/// copy `a0` into `m->exit_code`, mark the whole machine halted, and stop.
/// This lets tohost-less test images use `ECALL` as "exit(a0)" until the
/// SBI and trap milestones arrive. For real faults the machine is left
/// un-halted so the driver reports a failure, and the fault cause is encoded
/// in `m->exit_code` as `0x100 + cause` as a diagnostic, which keeps the
/// four milestone-1 fault classes distinct in the final report.
///
/// @see roco_model/hart.h
/// @see roco_model/machine.h
/// @see decode.c

#include <stdint.h>

#include "roco_model/machine.h"

/// @brief Validate and execute one instruction word.
/// @param m Machine owning memory and devices.
/// @param h Hart selected for this step.
/// @param insn Instruction word.
/// @param pc Address the instruction was fetched from.
/// @return Zero when retired, or a nonzero halt request.
int roco_decode_execute(machine_t *m, hart_t *h, uint32_t insn, uint32_t pc);

/// @brief Finish a faulting step with a diagnostic exit code.
/// @param m Machine owning the hart.
/// @param h Hart that faulted.
/// @param cause `ROCO_CAUSE_*` value for the fault.
/// @return Nonzero halt request passed back from `hart_step()`.
///
/// @details The machine-level halt flag is deliberately left alone so the
/// command-line driver reports a failure rather than a pass. The encoded
/// exit code is `0x100 + cause`, which keeps fetch misalignment (0x100),
/// illegal instructions (0x102), load misalignment (0x104), and store
/// misalignment (0x106) distinguishable in the final report.
static int fault_step(machine_t *m, hart_t *h, uint32_t cause) {
  m->exit_code = 0x100u + cause;
  h->halted = 1;
  return (int)cause + 1;
}

/// @brief Execute one instruction on a hart.
/// @param m Machine that owns the hart and its memory-mapped devices.
/// @param h Hart selected by `machine_step()`.
/// @return Zero on a normal step; nonzero when the hart stopped and should
///         be marked halted by the caller.
///
/// @details
/// The fetch address must be word aligned. Milestone 1 has no MMU, so the
/// address is passed to the bus unchanged. An out-of-SDRAM fetch returns
/// zero, which decodes as an illegal instruction.
int hart_step(machine_t *m, hart_t *h) {
  if ((m == NULL) || (h == NULL)) {
    return 1;
  }
  if ((h->halted != 0) || (m->halted != 0)) {
    return 1;
  }

  /* x0 is hard-wired zero even if a fixture poked the array directly. */
  h->x[0] = 0u;

  if ((h->pc & 0x3u) != 0u) {
    return fault_step(m, h, ROCO_CAUSE_INSTR_MISALIGNED);
  }

  const uint32_t pc = h->pc;
  const uint32_t insn = bus_fetch(m, pc);
  const int reason = roco_decode_execute(m, h, insn, pc);

  if (reason == 0) {
    return 0;
  }

  const uint32_t cause = (uint32_t)(reason - 1);
  if ((cause == ROCO_CAUSE_ECALL_M) || (cause == ROCO_CAUSE_BREAKPOINT)) {
    /* Temporary milestone-1 exit path: a0 is the exit status. */
    m->exit_code = h->x[10];
    h->halted = 1;
    m->halted = 1;
    return reason;
  }

  return fault_step(m, h, cause);
}
