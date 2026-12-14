/// @file hart.c
/// @brief Fetch, decode, execute, and retire one instruction.
///
/// @details
/// `hart_step()` is the execution-side entry point declared in
/// `roco_model/hart.h`. It implements the architectural core of
/// `soc/rtl/core/roco_cpu.sv` at instruction granularity: physical
/// instruction fetch through `bus_fetch()`, `src/decode.c` legality and
/// dispatch, privilege/CSR execution, precise trap entry, and interrupt
/// delivery between instructions.
///
/// Interrupts
/// ----------
/// Before each instruction the model applies the `roco_cpu_irq` filter:
/// pending bits come from the software `mip` state plus the wired timer line
/// (`MTIP`) and the per-hart software mailbox line (`MSIP`); external
/// interrupts are tied low. Machine candidates outrank delegated supervisor
/// candidates, and within a target privilege the order is MEI, MSI, MTI,
/// SEI, SSI, STI. A taken interrupt saves the *next* PC in `mepc`/`sepc` and
/// retires no instruction.
///
/// Traps
/// -----
/// A synchronous cause is given a trap value from the architectural table:
/// instruction-address-misaligned uses the faulting PC, illegal uses the
/// instruction word, breakpoint and environment calls use zero, and
/// misaligned loads/stores and page faults use the faulting data address.
/// Delegation and the `mstatus` save stack mirror `roco_cpu_csr.sv`, and
/// vectored `mtvec`/`stvec` add four times the cause code for interrupts
/// only.
///
/// ECALL and EBREAK take precise traps with causes 8/9/11 and 3. Images
/// signal completion through the `tohost` register.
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
/// @return Zero when retired, or a nonzero halt/trap request.
int roco_decode_execute(machine_t *m, hart_t *h, uint32_t insn, uint32_t pc);

/// @name Local CSR constants
/// @{
#define ROCO_CSR_VSTART 0x008u
#define ROCO_CSR_SSTATUS 0x100u
#define ROCO_CSR_SIE 0x104u
#define ROCO_CSR_STVEC 0x105u
#define ROCO_CSR_SCOUNTEREN 0x106u
#define ROCO_CSR_SSCRATCH 0x140u
#define ROCO_CSR_SEPC 0x141u
#define ROCO_CSR_SCAUSE 0x142u
#define ROCO_CSR_STVAL 0x143u
#define ROCO_CSR_SIP 0x144u
#define ROCO_CSR_SATP 0x180u
#define ROCO_CSR_MSTATUS 0x300u
#define ROCO_CSR_MISA 0x301u
#define ROCO_CSR_MEDELEG 0x302u
#define ROCO_CSR_MIDELEG 0x303u
#define ROCO_CSR_MIE 0x304u
#define ROCO_CSR_MTVEC 0x305u
#define ROCO_CSR_MCOUNTEREN 0x306u
#define ROCO_CSR_MSTATUSH 0x310u
#define ROCO_CSR_MSCRATCH 0x340u
#define ROCO_CSR_MEPC 0x341u
#define ROCO_CSR_MCAUSE 0x342u
#define ROCO_CSR_MTVAL 0x343u
#define ROCO_CSR_MIP 0x344u
#define ROCO_CSR_MCYCLE 0xB00u
#define ROCO_CSR_MINSTRET 0xB02u
#define ROCO_CSR_MCYCLEH 0xB80u
#define ROCO_CSR_MINSTRETH 0xB82u
#define ROCO_CSR_CYCLE 0xC00u
#define ROCO_CSR_INSTRET 0xC02u
#define ROCO_CSR_VL 0xC20u
#define ROCO_CSR_VTYPE 0xC21u
#define ROCO_CSR_VLENB 0xC22u
#define ROCO_CSR_MVENDORID 0xF11u
#define ROCO_CSR_MARCHID 0xF12u
#define ROCO_CSR_MIMPID 0xF13u
#define ROCO_CSR_MHARTID 0xF14u
/// @}

/// @name SYSTEM instruction selectors
/// @{
#define ROCO_SYS_ECALL 0x000u
#define ROCO_SYS_EBREAK 0x001u
#define ROCO_SYS_SRET 0x102u
#define ROCO_SYS_WFI 0x105u
#define ROCO_SYS_MRET 0x302u
#define ROCO_SYS_SFENCE_FUNCT7 0x09u
/// @}

/// @brief The single-cycle CSA operation selected by `funct3`.
enum {
  ROCO_CSR_OP_RW = 0, ///< CSRRW or CSRRWI.
  ROCO_CSR_OP_RS = 1, ///< CSRRS or CSRRSI.
  ROCO_CSR_OP_RC = 2  ///< CSRRC or CSRRCI.
};

/// @brief Convert a trap cause into the internal decode return code.
/// @param cause `ROCO_CAUSE_*` value.
/// @return Nonzero code with cause zero distinguishable from success.
static int trap_request(uint32_t cause) { return (int)cause + 1; }

/// @brief Sign-extend the low @p bits of a value.
static uint32_t sign_extend(uint32_t value, unsigned bits) {
  const uint32_t sign = 1u << (bits - 1u);
  const uint32_t mask = (1u << bits) - 1u;
  value &= mask;
  return (value ^ sign) - sign;
}

/// @brief Decode an I-type immediate.
static uint32_t imm_i(uint32_t insn) {
  return sign_extend(insn >> 20, 12u);
}

/// @brief Decode an S-type immediate.
static uint32_t imm_s(uint32_t insn) {
  const uint32_t raw =
      (((insn >> 25) & 0x7Fu) << 5u) | ((insn >> 7) & 0x1Fu);
  return sign_extend(raw, 12u);
}

/// @brief Normalize a trap-vector write: modes 2 and 3 collapse to direct.
static uint32_t normalize_tvec(uint32_t value) {
  return (value & ~3u) | (((value & 3u) == 1u) ? 1u : 0u);
}

/// @brief Merge the wired platform lines into the pending interrupt bits.
/// @param m Machine owning the devices.
/// @param h Hart whose pending state is requested.
/// @return Pending-interrupt value including MTIP and MSIP.
///
/// External interrupts are tied low in the SoC, so MEIP/SEIP stay as
/// software left them (always zero for SEIP because it is not writable).
static uint32_t pending_value(const machine_t *m, const hart_t *h) {
  uint32_t value = h->mip & ROCO_MIP_SW_MASK;
  const int id = machine_hart_id(m, h);

  if (timer_pending(m, id) != 0) {
    value |= 1u << ROCO_IRQ_MTI;
  }
  if ((m->timer.swip[id] & 0x1u) != 0u) {
    value |= 1u << ROCO_IRQ_MSI;
  }
  return value;
}

/// @brief Report whether a user-level counter is readable in this mode.
/// @param h Hart whose privilege state is inspected.
/// @param bit Counter-enable bit (0 for cycle, 2 for instret).
/// @return Nonzero when the access is permitted.
static int counter_read_ok(const hart_t *h, unsigned bit) {
  if (h->priv == ROCO_PRIV_M) {
    return 1;
  }
  if ((h->mcounteren & (1u << bit)) == 0u) {
    return 0;
  }
  if (h->priv == ROCO_PRIV_S) {
    return 1;
  }
  return (h->scounteren & (1u << bit)) != 0u;
}

/// @brief Report whether a CSR address maps to an implemented register.
/// @param addr CSR address.
/// @return Nonzero when the register exists in the RTL CSR file.
static int csr_exists(uint32_t addr) {
  switch (addr) {
  case ROCO_CSR_VSTART:
  case ROCO_CSR_SSTATUS:
  case ROCO_CSR_SIE:
  case ROCO_CSR_STVEC:
  case ROCO_CSR_SCOUNTEREN:
  case ROCO_CSR_SSCRATCH:
  case ROCO_CSR_SEPC:
  case ROCO_CSR_SCAUSE:
  case ROCO_CSR_STVAL:
  case ROCO_CSR_SIP:
  case ROCO_CSR_SATP:
  case ROCO_CSR_MSTATUS:
  case ROCO_CSR_MISA:
  case ROCO_CSR_MEDELEG:
  case ROCO_CSR_MIDELEG:
  case ROCO_CSR_MIE:
  case ROCO_CSR_MTVEC:
  case ROCO_CSR_MCOUNTEREN:
  case ROCO_CSR_MSTATUSH:
  case ROCO_CSR_MSCRATCH:
  case ROCO_CSR_MEPC:
  case ROCO_CSR_MCAUSE:
  case ROCO_CSR_MTVAL:
  case ROCO_CSR_MIP:
  case ROCO_CSR_MCYCLE:
  case ROCO_CSR_MINSTRET:
  case ROCO_CSR_MCYCLEH:
  case ROCO_CSR_MINSTRETH:
  case ROCO_CSR_CYCLE:
  case ROCO_CSR_INSTRET:
  case ROCO_CSR_VL:
  case ROCO_CSR_VTYPE:
  case ROCO_CSR_VLENB:
  case ROCO_CSR_MVENDORID:
  case ROCO_CSR_MARCHID:
  case ROCO_CSR_MIMPID:
  case ROCO_CSR_MHARTID:
    return 1;
  default:
    return 0;
  }
}

/// @brief Report whether the current mode may read a CSR.
/// @param h Hart performing the access.
/// @param addr CSR address.
/// @return Nonzero when the read is permitted.
static int csr_read_ok(const hart_t *h, uint32_t addr) {
  /* CSR address bits [9:8] are the minimum privilege level. */
  if (((addr >> 8) & 0x3u) > h->priv) {
    return 0;
  }
  if ((addr == ROCO_CSR_SATP) && (h->priv == ROCO_PRIV_S) &&
      ((h->mstatus & ROCO_MSTATUS_TVM) != 0u)) {
    return 0;
  }
  if (addr == ROCO_CSR_CYCLE) {
    return counter_read_ok(h, 0u);
  }
  if (addr == ROCO_CSR_INSTRET) {
    return counter_read_ok(h, 2u);
  }
  return 1;
}

/// @brief Report whether a CSR is writable at the register level.
/// @param addr CSR address.
/// @return Nonzero when the address is not architecturally read-only.
///
/// Address bits [11:10] = 2'b11 mark read-only CSRs. A few writable-looking
/// addresses (`misa`, `mstatush`, `vlenb`, `mhartid`) are explicitly
/// read-only in the RTL and are handled here too.
static int csr_write_ok(uint32_t addr) {
  if (((addr >> 10) & 0x3u) == 0x3u) {
    return 0;
  }
  switch (addr) {
  case ROCO_CSR_MISA:
  case ROCO_CSR_MSTATUSH:
  case ROCO_CSR_VLENB:
  case ROCO_CSR_MVENDORID:
  case ROCO_CSR_MARCHID:
  case ROCO_CSR_MIMPID:
  case ROCO_CSR_MHARTID:
    return 0;
  default:
    return 1;
  }
}

/// @brief Read an implemented CSR.
/// @param m Machine owning the devices.
/// @param h Hart whose register is read.
/// @param addr CSR address.
/// @return Register value.
static uint32_t csr_read(const machine_t *m, const hart_t *h, uint32_t addr) {
  switch (addr) {
  case ROCO_CSR_VSTART:
    return h->vstart;
  case ROCO_CSR_SSTATUS:
    return h->mstatus & ROCO_SSTATUS_MASK;
  case ROCO_CSR_SIE:
    return h->mie & h->mideleg;
  case ROCO_CSR_STVEC:
    return h->stvec;
  case ROCO_CSR_SCOUNTEREN:
    return h->scounteren;
  case ROCO_CSR_SSCRATCH:
    return h->sscratch;
  case ROCO_CSR_SEPC:
    return h->sepc;
  case ROCO_CSR_SCAUSE:
    return h->scause;
  case ROCO_CSR_STVAL:
    return h->stval;
  case ROCO_CSR_SIP:
    return pending_value(m, h) & h->mideleg;
  case ROCO_CSR_SATP:
    return h->satp;
  case ROCO_CSR_MSTATUS:
    return h->mstatus & ROCO_MSTATUS_MASK;
  case ROCO_CSR_MISA:
    return ROCO_MISA;
  case ROCO_CSR_MEDELEG:
    return h->medeleg;
  case ROCO_CSR_MIDELEG:
    return h->mideleg;
  case ROCO_CSR_MIE:
    return h->mie;
  case ROCO_CSR_MTVEC:
    return h->mtvec;
  case ROCO_CSR_MCOUNTEREN:
    return h->mcounteren;
  case ROCO_CSR_MSTATUSH:
    return 0;
  case ROCO_CSR_MSCRATCH:
    return h->mscratch;
  case ROCO_CSR_MEPC:
    return h->mepc;
  case ROCO_CSR_MCAUSE:
    return h->mcause;
  case ROCO_CSR_MTVAL:
    return h->mtval;
  case ROCO_CSR_MIP:
    return pending_value(m, h);
  case ROCO_CSR_MCYCLE:
    return (uint32_t)(h->mcycle & 0xFFFFFFFFu);
  case ROCO_CSR_MINSTRET:
    return (uint32_t)(h->minstret & 0xFFFFFFFFu);
  case ROCO_CSR_MCYCLEH:
    return (uint32_t)(h->mcycle >> 32);
  case ROCO_CSR_MINSTRETH:
    return (uint32_t)(h->minstret >> 32);
  case ROCO_CSR_CYCLE:
    return (uint32_t)(h->mcycle & 0xFFFFFFFFu);
  case ROCO_CSR_INSTRET:
    return (uint32_t)(h->minstret & 0xFFFFFFFFu);
  case ROCO_CSR_VL:
    return h->vl;
  case ROCO_CSR_VTYPE:
    return h->vtype;
  case ROCO_CSR_VLENB:
    return 16u;
  case ROCO_CSR_MVENDORID:
  case ROCO_CSR_MARCHID:
  case ROCO_CSR_MIMPID:
    return 0;
  case ROCO_CSR_MHARTID:
    return (uint32_t)machine_hart_id(m, h);
  default:
    return 0;
  }
}

/// @brief Write an implemented CSR with the architectural warps applied.
/// @param m Machine owning the devices.
/// @param h Hart whose register is written.
/// @param addr CSR address.
/// @param value Value selected by the CSR read/modify/write operation.
static void csr_write(machine_t *m, hart_t *h, uint32_t addr,
                      uint32_t value) {
  (void)m;

  switch (addr) {
  case ROCO_CSR_VSTART:
    h->vstart = value & 0x1Fu;
    break;
  case ROCO_CSR_SSTATUS:
    h->mstatus = (h->mstatus & ~ROCO_SSTATUS_MASK) |
                 (value & ROCO_SSTATUS_MASK);
    mmu_set_mstatus(h, h->mstatus);
    break;
  case ROCO_CSR_SIE:
    h->mie = (h->mie & ~h->mideleg) |
             (value & h->mideleg & ROCO_MIE_MASK);
    break;
  case ROCO_CSR_STVEC:
    h->stvec = normalize_tvec(value);
    break;
  case ROCO_CSR_SCOUNTEREN:
    h->scounteren = value & 0x7u;
    break;
  case ROCO_CSR_SSCRATCH:
    h->sscratch = value;
    break;
  case ROCO_CSR_SEPC:
    h->sepc = value & ~3u;
    break;
  case ROCO_CSR_SCAUSE:
    h->scause = value;
    break;
  case ROCO_CSR_STVAL:
    h->stval = value;
    break;
  case ROCO_CSR_SIP:
    h->mip = (h->mip & ~h->mideleg) |
             (value & h->mideleg & ROCO_MIP_SW_MASK);
    break;
  case ROCO_CSR_SATP:
    /* Bit 31 gates the store: a non-Sv32 value clears the register. */
    h->satp = ((value & 0x80000000u) != 0u) ? value : 0u;
    mmu_set_satp(h, h->satp);
    break;
  case ROCO_CSR_MSTATUS: {
    uint32_t next = value & ROCO_MSTATUS_MASK;
    uint32_t mpp = (next >> ROCO_MSTATUS_MPP_SHIFT) & ROCO_MSTATUS_MPP_MASK;
    if (mpp == 2u) {
      /* Reserved encoding is WARL; the RTL maps it to U. */
      mpp = ROCO_PRIV_U;
      next = (next & ~(ROCO_MSTATUS_MPP_MASK << ROCO_MSTATUS_MPP_SHIFT)) |
             (mpp << ROCO_MSTATUS_MPP_SHIFT);
    }
    h->mstatus = next;
    mmu_set_mstatus(h, h->mstatus);
    break;
  }
  case ROCO_CSR_MEDELEG:
    h->medeleg = value & ROCO_MEDELEG_MASK;
    break;
  case ROCO_CSR_MIDELEG:
    h->mideleg = value & ROCO_MIDELEG_MASK;
    break;
  case ROCO_CSR_MIE:
    h->mie = value & ROCO_MIE_MASK;
    break;
  case ROCO_CSR_MTVEC:
    h->mtvec = normalize_tvec(value);
    break;
  case ROCO_CSR_MCOUNTEREN:
    h->mcounteren = value & 0x7u;
    break;
  case ROCO_CSR_MSCRATCH:
    h->mscratch = value;
    break;
  case ROCO_CSR_MEPC:
    h->mepc = value & ~3u;
    break;
  case ROCO_CSR_MCAUSE:
    h->mcause = value;
    break;
  case ROCO_CSR_MTVAL:
    h->mtval = value;
    break;
  case ROCO_CSR_MIP:
    h->mip = value & ROCO_MIP_SW_MASK;
    break;
  case ROCO_CSR_MCYCLE:
    h->mcycle = (h->mcycle & 0xFFFFFFFF00000000ull) | (uint64_t)value;
    break;
  case ROCO_CSR_MINSTRET:
    h->minstret = (h->minstret & 0xFFFFFFFF00000000ull) | (uint64_t)value;
    h->instret_written = 1;
    break;
  case ROCO_CSR_MCYCLEH:
    h->mcycle = (h->mcycle & 0xFFFFFFFFull) | ((uint64_t)value << 32);
    break;
  case ROCO_CSR_MINSTRETH:
    h->minstret = (h->minstret & 0xFFFFFFFFull) | ((uint64_t)value << 32);
    h->instret_written = 1;
    break;
  case ROCO_CSR_VL:
    h->vl = value & 0x1Fu;
    break;
  case ROCO_CSR_VTYPE:
    h->vtype = value;
    break;
  default:
    break;
  }
}

/// @brief Return the environment-call cause for the current privilege.
static uint32_t ecall_cause(const hart_t *h) {
  switch (h->priv) {
  case ROCO_PRIV_U:
    return ROCO_CAUSE_ECALL_U;
  case ROCO_PRIV_S:
    return ROCO_CAUSE_ECALL_S;
  default:
    return ROCO_CAUSE_ECALL_M;
  }
}

/// @brief Select the data address for a misaligned load/store trap value.
/// @param h Hart whose registers still hold the faulting operands.
/// @param insn Faulting instruction.
/// @return Effective data address, or zero for an unrelated encoding.
static uint32_t data_fault_address(const hart_t *h, uint32_t insn) {
  const uint32_t opcode = insn & 0x7Fu;
  const uint32_t rs1 = (insn >> 15) & 0x1Fu;

  if (opcode == 0x03u) { /* Load. */
    return h->x[rs1] + imm_i(insn);
  }
  if (opcode == 0x23u) { /* Store. */
    return h->x[rs1] + imm_s(insn);
  }
  if (opcode == 0x2Fu) { /* LR/SC/AMO. */
    return h->x[rs1];
  }
  return 0u;
}

/// @brief Return the architectural `mtval`/`stval` for a synchronous cause.
/// @param h Hart that faulted.
/// @param insn Faulting instruction word.
/// @param pc Faulting instruction address.
/// @param cause `ROCO_CAUSE_*` value.
static uint32_t sync_trap_value(const hart_t *h, uint32_t insn, uint32_t pc,
                                uint32_t cause) {
  switch (cause) {
  case ROCO_CAUSE_INSTR_MISALIGNED:
    return pc;
  case ROCO_CAUSE_ILLEGAL:
    return insn;
  case ROCO_CAUSE_BREAKPOINT:
    return 0u;
  case ROCO_CAUSE_LOAD_MISALIGNED:
  case ROCO_CAUSE_STORE_MISALIGNED:
    return data_fault_address(h, insn);
  case ROCO_CAUSE_INSTR_PAGE_FAULT:
  case ROCO_CAUSE_LOAD_PAGE_FAULT:
  case ROCO_CAUSE_STORE_PAGE_FAULT:
    /* The MMU records the faulting virtual address of its last failure. */
    return h->mmu.fault_tval;
  case ROCO_CAUSE_ECALL_U:
  case ROCO_CAUSE_ECALL_S:
  case ROCO_CAUSE_ECALL_M:
    return 0u;
  default:
    return 0u;
  }
}

/// @brief Set or clear a mask of `mstatus` bits.
static void mstatus_set(hart_t *h, uint32_t mask, uint32_t value) {
  h->mstatus = (h->mstatus & ~mask) | (value & mask);
  mmu_set_mstatus(h, h->mstatus);
}

/// @brief Change the current privilege and update the MMU mirror.
static void set_privilege(hart_t *h, uint32_t priv) {
  h->priv = priv;
  mmu_set_privilege(h, priv);
}

/* Deliver a synchronous exception or interrupt. */
void hart_take_trap(machine_t *m, hart_t *h, uint32_t cause, uint32_t tval,
                    uint32_t epc) {
#ifdef ROCO_WEB
  extern void web_trap(uint32_t);
  web_trap(cause);
#endif
  (void)m;

  const int is_interrupt = (cause & ROCO_CAUSE_IRQ_BIT) != 0u;
  const uint32_t code = cause & 0x1Fu;
  const int to_supervisor =
      is_interrupt ? (((h->mideleg >> code) & 0x1u) != 0u)
                   : ((h->priv != ROCO_PRIV_M) &&
                      (((h->medeleg >> code) & 0x1u) != 0u));

  const uint32_t tvec = to_supervisor ? h->stvec : h->mtvec;
  uint32_t vector = tvec & ~3u;
  if (is_interrupt && ((tvec & 0x3u) == 0x1u)) {
    vector += code << 2;
  }

  epc &= ~3u;
  if (to_supervisor) {
    const uint32_t sie = h->mstatus & ROCO_MSTATUS_SIE;
    h->sepc = epc;
    h->scause = cause;
    h->stval = tval;
    mstatus_set(h, ROCO_MSTATUS_SPIE,
                (sie != 0u) ? ROCO_MSTATUS_SPIE : 0u);
    mstatus_set(h, ROCO_MSTATUS_SIE, 0u);
    mstatus_set(h, ROCO_MSTATUS_SPP,
                (h->priv == ROCO_PRIV_S) ? ROCO_MSTATUS_SPP : 0u);
    set_privilege(h, ROCO_PRIV_S);
  } else {
    const uint32_t mie = h->mstatus & ROCO_MSTATUS_MIE;
    const uint32_t mpp = h->priv & 0x3u;
    h->mepc = epc;
    h->mcause = cause;
    h->mtval = tval;
    mstatus_set(h, ROCO_MSTATUS_MPIE,
                (mie != 0u) ? ROCO_MSTATUS_MPIE : 0u);
    mstatus_set(h, ROCO_MSTATUS_MIE, 0u);
    mstatus_set(h, ROCO_MSTATUS_MPP_MASK << ROCO_MSTATUS_MPP_SHIFT,
                mpp << ROCO_MSTATUS_MPP_SHIFT);
    set_privilege(h, ROCO_PRIV_M);
  }

  h->pc = vector;
}

/* Select the highest-priority eligible interrupt. */
int hart_pending_interrupt(const machine_t *m, const hart_t *h,
                           uint32_t *cause) {
  static const uint32_t priority[6] = {
      ROCO_IRQ_MEI, ROCO_IRQ_MSI, ROCO_IRQ_MTI,
      ROCO_IRQ_SEI, ROCO_IRQ_SSI, ROCO_IRQ_STI};
  const uint32_t candidates =
      pending_value(m, h) & h->mie & ROCO_MIE_MASK;
  if (candidates == 0u) {
    return 0;
  }

  const int m_allowed =
      ((h->mstatus & ROCO_MSTATUS_MIE) != 0u) || (h->priv != ROCO_PRIV_M);
  const int s_allowed =
      (h->priv != ROCO_PRIV_M) &&
      (((h->mstatus & ROCO_MSTATUS_SIE) != 0u) || (h->priv != ROCO_PRIV_S));

  const uint32_t m_eligible =
      m_allowed ? (candidates & ~h->mideleg) : 0u;
  const uint32_t s_eligible =
      s_allowed ? (candidates & h->mideleg) : 0u;
  const uint32_t eligible = (m_eligible != 0u) ? m_eligible : s_eligible;

  for (unsigned index = 0; index < 6u; index++) {
    const uint32_t bit = 1u << priority[index];
    if ((eligible & bit) != 0u) {
      if (cause != NULL) {
        *cause = ROCO_CAUSE_IRQ_BIT | priority[index];
      }
      return 1;
    }
  }
  return 0;
}

/* Reset a hart to its architectural reset state. */
void hart_reset(hart_t *h, uint32_t pc) {
  for (unsigned index = 0; index < 32u; index++) {
    h->x[index] = 0u;
  }
  h->pc = pc;
  h->halted = 0;

  h->priv = ROCO_PRIV_M;
  h->mstatus = 0u; /* MPP resets to U (zero). */
  h->mtvec = 0u;
  h->mepc = 0u;
  h->mcause = 0u;
  h->mtval = 0u;
  h->mscratch = 0u;
  h->stvec = 0u;
  h->sepc = 0u;
  h->scause = 0u;
  h->stval = 0u;
  h->sscratch = 0u;
  h->medeleg = 0u;
  h->mideleg = 0u;
  h->mie = 0u;
  h->mip = 0u;
  h->mcounteren = 0u;
  h->scounteren = 0u;
  h->satp = 0u;
  h->mcycle = 0u;
  h->minstret = 0u;
  h->vstart = 0u;
  h->vl = 0u;
  h->vtype = 0u;
  h->mmu.fault_cause = 0u;
  h->mmu.fault_tval = 0u;
  h->instret_written = 0;
  h->reset_magic = ROCO_HART_MAGIC;

  /* Keep the translation mirrors in step with the reset CSR state.
     mmu_set_satp() also invalidates both TLBs. */
  mmu_set_satp(h, h->satp);
  mmu_set_privilege(h, h->priv);
  mmu_set_mstatus(h, h->mstatus);
}

/// @brief Execute a SYSTEM instruction.
/// @param m Machine owning memory and devices.
/// @param h Hart executing the instruction.
/// @param insn SYSTEM instruction word.
/// @param pc Address of the instruction.
/// @return Zero when retired, or a nonzero trap request.
int roco_exec_system(machine_t *m, hart_t *h, uint32_t insn, uint32_t pc) {
  const uint32_t funct3 = (insn >> 12) & 0x7u;

  if (funct3 == 0u) {
    const uint32_t selector = insn >> 20;
    switch (selector) {
    case ROCO_SYS_ECALL:
      return trap_request(ecall_cause(h));
    case ROCO_SYS_EBREAK:
      return trap_request(ROCO_CAUSE_BREAKPOINT);
    case ROCO_SYS_SRET:
      if ((h->priv == ROCO_PRIV_U) ||
          ((h->priv == ROCO_PRIV_S) &&
           ((h->mstatus & ROCO_MSTATUS_TSR) != 0u))) {
        return trap_request(ROCO_CAUSE_ILLEGAL);
      }
      set_privilege(h, ((h->mstatus & ROCO_MSTATUS_SPP) != 0u) ? ROCO_PRIV_S
                                                               : ROCO_PRIV_U);
      /* Returning below M-mode always drops the machine data override. */
      mstatus_set(h, ROCO_MSTATUS_MPRV, 0u);
      mstatus_set(h, ROCO_MSTATUS_SIE,
                  (h->mstatus & ROCO_MSTATUS_SPIE) != 0u
                      ? ROCO_MSTATUS_SIE
                      : 0u);
      mstatus_set(h, ROCO_MSTATUS_SPIE, ROCO_MSTATUS_SPIE);
      mstatus_set(h, ROCO_MSTATUS_SPP, 0u);
      h->pc = h->sepc & ~3u;
      return 0;
    case ROCO_SYS_WFI:
      /* WFI is a hint: retire it as a no-op. Pending interrupts are taken
         before the next instruction, matching the RTL retire behavior. */
      h->pc = pc + 4u;
      return 0;
    case ROCO_SYS_MRET: {
      if (h->priv != ROCO_PRIV_M) {
        return trap_request(ROCO_CAUSE_ILLEGAL);
      }
      const uint32_t mpp =
          (h->mstatus >> ROCO_MSTATUS_MPP_SHIFT) & ROCO_MSTATUS_MPP_MASK;
      set_privilege(h, mpp);
      if (mpp != ROCO_PRIV_M) {
        mstatus_set(h, ROCO_MSTATUS_MPRV, 0u);
      }
      mstatus_set(h, ROCO_MSTATUS_MIE,
                  (h->mstatus & ROCO_MSTATUS_MPIE) != 0u
                      ? ROCO_MSTATUS_MIE
                      : 0u);
      mstatus_set(h, ROCO_MSTATUS_MPIE, ROCO_MSTATUS_MPIE);
      mstatus_set(h, ROCO_MSTATUS_MPP_MASK << ROCO_MSTATUS_MPP_SHIFT, 0u);
      h->pc = h->mepc & ~3u;
      return 0;
    }
    default:
      if ((insn >> 25) == ROCO_SYS_SFENCE_FUNCT7) {
        if ((h->priv == ROCO_PRIV_U) ||
            ((h->priv == ROCO_PRIV_S) &&
             ((h->mstatus & ROCO_MSTATUS_TVM) != 0u))) {
          return trap_request(ROCO_CAUSE_ILLEGAL);
        }
        mmu_flush(h);
        h->pc = pc + 4u;
        return 0;
      }
      return trap_request(ROCO_CAUSE_ILLEGAL);
    }
  }

  if (funct3 == 0x4u) {
    /* Reserved SYSTEM funct3. */
    return trap_request(ROCO_CAUSE_ILLEGAL);
  }

  const uint32_t addr = insn >> 20;
  if (csr_exists(addr) == 0) {
    return trap_request(ROCO_CAUSE_ILLEGAL);
  }
  if (csr_read_ok(h, addr) == 0) {
    return trap_request(ROCO_CAUSE_ILLEGAL);
  }

  const int operation = (int)((funct3 & 0x3u) - 1u);
  const uint32_t rs1 = (insn >> 15) & 0x1Fu;
  const uint32_t rd = (insn >> 7) & 0x1Fu;
  const int immediate = (funct3 & 0x4u) != 0u;
  const int write_intent =
      (operation == ROCO_CSR_OP_RW) || (rs1 != 0u);

  if (write_intent && (csr_write_ok(addr) == 0)) {
    return trap_request(ROCO_CAUSE_ILLEGAL);
  }

  const uint32_t old = csr_read(m, h, addr);
  const uint32_t source = immediate ? rs1 : h->x[rs1];
  uint32_t next;
  switch (operation) {
  case ROCO_CSR_OP_RW:
    next = source;
    break;
  case ROCO_CSR_OP_RS:
    next = old | source;
    break;
  default:
    next = old & ~source;
    break;
  }

  if (write_intent) {
    csr_write(m, h, addr, next);
  }
  if (rd != 0u) {
    h->x[rd] = old;
  }
  h->pc = pc + 4u;
  return 0;
}

/// @brief Execute one instruction on a hart.
/// @param m Machine that owns the hart and its memory-mapped devices.
/// @param h Hart selected by `machine_step()`.
/// @return Zero on a normal step; nonzero when the hart stopped and should
///         be marked halted by the caller.
int hart_step(machine_t *m, hart_t *h) {
  if ((m == NULL) || (h == NULL)) {
    return 1;
  }
  if ((h->halted != 0) || (m->halted != 0)) {
    return 1;
  }

  /* `machine_load_bin()` clears the hart, so the first step supplies the
     architectural M-mode reset state without requiring machine-side edits. */
  if (h->reset_magic != ROCO_HART_MAGIC) {
    hart_reset(h, h->pc);
  }

  /* x0 is hard-wired zero even if a fixture poked the array directly. */
  h->x[0] = 0u;
  h->instret_written = 0;
  h->mcycle++;

  /* Interrupts are taken between instructions, before the fetch of the
     next instruction; EPC is therefore the current next-PC. */
  uint32_t interrupt_cause = 0u;
  if (hart_pending_interrupt(m, h, &interrupt_cause) != 0) {
    hart_take_trap(m, h, interrupt_cause, 0u, h->pc);
    return 0;
  }

  const uint32_t pc = h->pc;
  if ((pc & 0x3u) != 0u) {
    hart_take_trap(m, h, ROCO_CAUSE_INSTR_MISALIGNED, pc, pc);
    return 0;
  }

  uint32_t fetch_pa = pc;
  const uint32_t fetch_cause =
      roco_mmu_translate(m, h, pc, ROCO_MMU_FETCH, &fetch_pa);
  if (fetch_cause != 0u) {
    /* An instruction page fault reports the faulting PC as its trap value. */
    hart_take_trap(m, h, fetch_cause, pc, pc);
    return 0;
  }

  const uint32_t insn = bus_fetch(m, fetch_pa);
  const int reason = roco_decode_execute(m, h, insn, pc);

  if (reason == 0) {
    if (h->instret_written == 0) {
      h->minstret++;
    }
    return 0;
  }

  /* Every synchronous fault becomes a precise trap. */
  const uint32_t cause = (uint32_t)(reason - 1);
  hart_take_trap(m, h, cause, sync_trap_value(h, insn, pc, cause), pc);
  return 0;
}
