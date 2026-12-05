/// @file hart.h
/// @brief Per-hart architectural state and the execution hook.
///
/// @details
/// This header owns the per-hart register state: M/S/U privilege state,
/// the machine and supervisor trap CSRs, delegation registers, `satp`, the
/// user counters, and storage-only vector CSRs, matching
/// `soc/rtl/core/roco_cpu_csr.sv`. The MMU itself is supplied by the MMU
/// side through the `mmu_flush()` hook; this header only owns the register
/// state that the memory path needs to read.
///
/// `hart_step()` is implemented by the CPU execution files. The machine
/// calls it once per scheduled instruction with the hart selected for this
/// step. The execution side may call the bus helpers declared in machine.h
/// and must update `pc` and `x[]` directly.
///
/// Reset convention
/// ----------------
/// `machine_load_bin()` clears both harts with `memset()` and then programs
/// `pc`, so a freshly loaded image enters `hart_step()` with all-zero CSR
/// storage. A zero `priv` field would mean U-mode, but architectural reset
/// is M-mode with `mstatus.MPP = U`. `hart_step()` therefore performs a
/// one-time reset when `reset_magic` does not hold the magic value. Machine
/// code may also call `hart_reset()` explicitly.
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

/// @name Privilege levels
/// The values are the architectural two-bit encodings used in CSR address
/// bits [9:8], `mstatus.MPP`, and `mstatus.SPP`.
/// @{
#define ROCO_PRIV_U 0u ///< User mode (2'b00).
#define ROCO_PRIV_S 1u ///< Supervisor mode (2'b01).
#define ROCO_PRIV_M 3u ///< Machine mode (2'b11).
/// @}

/// @name `mstatus` bit positions
/// @{
#define ROCO_MSTATUS_SIE (1u << 1)   ///< Supervisor interrupt enable.
#define ROCO_MSTATUS_MIE (1u << 3)   ///< Machine interrupt enable.
#define ROCO_MSTATUS_SPIE (1u << 5)  ///< Prior supervisor interrupt enable.
#define ROCO_MSTATUS_MPIE (1u << 7)  ///< Prior machine interrupt enable.
#define ROCO_MSTATUS_SPP (1u << 8)   ///< Prior privilege was supervisor.
#define ROCO_MSTATUS_MPP_SHIFT 11u   ///< Previous-privilege field position.
#define ROCO_MSTATUS_MPP_MASK 0x3u   ///< Previous-privilege field width.
#define ROCO_MSTATUS_MPRV 0x00020000u ///< Machine data-access override.
#define ROCO_MSTATUS_SUM 0x00040000u  ///< Permit S-mode user-memory access.
#define ROCO_MSTATUS_MXR 0x00080000u  ///< Make executable pages readable.
#define ROCO_MSTATUS_TVM (1u << 20)  ///< Trap `satp`/`SFENCE.VMA` in S-mode.
#define ROCO_MSTATUS_TSR (1u << 22)  ///< Trap `SRET` in S-mode.

/// Implemented `mstatus` bits (read mask and software write mask).
#define ROCO_MSTATUS_MASK 0x005E19AAu

/// @brief Supervisor view of `mstatus` (SIE, SPIE, SPP, SUM, MXR).
#define ROCO_SSTATUS_MASK 0x000C0122u
/// @}

/// @name CSR field masks
/// @{
#define ROCO_MIE_MASK 0x00000AAAu    ///< Implemented `mie`/`mip` bits.
#define ROCO_MIP_SW_MASK 0x0000002Au ///< Pending bits software may write.
#define ROCO_MIDELEG_MASK 0x00000222u ///< Delegatable interrupt bits.
#define ROCO_MEDELEG_MASK 0x0000B35Du ///< Delegatable exception causes.
/// @}

/// @name Implemented interrupt cause codes
/// The order below is also the architectural priority order.
/// @{
#define ROCO_IRQ_MEI 11u ///< Machine external interrupt.
#define ROCO_IRQ_MSI 3u  ///< Machine software interrupt.
#define ROCO_IRQ_MTI 7u  ///< Machine timer interrupt.
#define ROCO_IRQ_SEI 9u  ///< Supervisor external interrupt.
#define ROCO_IRQ_SSI 1u  ///< Supervisor software interrupt.
#define ROCO_IRQ_STI 5u  ///< Supervisor timer interrupt.
/// @brief Interrupt bit in `mcause`/`scause`.
#define ROCO_CAUSE_IRQ_BIT 0x80000000u
/// @}

/// @brief Magic stored in `reset_magic` once a hart has been reset.
#define ROCO_HART_MAGIC 0x524F4348u ///< "ROCH".

/// @brief Number of entries in each direct-mapped MMU TLB.
#define ROCO_TLB_ENTRIES 16u

/// @brief Access class presented to the MMU.
typedef enum {
  ROCO_MMU_FETCH = 0u, ///< Instruction fetch.
  ROCO_MMU_LOAD = 1u,  ///< Load or LR.
  ROCO_MMU_STORE = 2u  ///< Store, SC, or AMO.
} roco_mmu_access_t;

/// @brief Direct-mapped TLB storage for one translation path.
typedef struct {
  uint32_t tag[ROCO_TLB_ENTRIES];   ///< VPN tag for each entry.
  uint32_t ppn[ROCO_TLB_ENTRIES];   ///< Physical page number.
  uint8_t perm[ROCO_TLB_ENTRIES];   ///< Cached PTE permission bits.
  uint8_t valid[ROCO_TLB_ENTRIES];  ///< Entry-valid flags.
} roco_tlb_t;

/// @brief MMU mirrors and TLB state for one hart.
///
/// The MMU reads `satp`, `priv`, and `mstatus` from this mirror rather than
/// the architectural CSR fields. `hart.c` keeps the mirror current through
/// `mmu_set_satp()`, `mmu_set_privilege()`, and `mmu_set_mstatus()`.
typedef struct {
  roco_tlb_t itlb;    ///< Instruction TLB.
  roco_tlb_t dtlb;    ///< Data TLB.
  uint32_t satp;      ///< Translation-enabled `satp` mirror.
  uint32_t priv;      ///< Current privilege mirror.
  uint32_t mstatus;   ///< `mstatus` mirror (SUM, MXR, MPRV, MPP examined).
  uint32_t fault_cause; ///< Cause recorded by the last failed translation.
  uint32_t fault_tval;  ///< Virtual address of the last failed translation.
} roco_mmu_state_t;


/// @brief Architectural state of one RV32 hart.
///
/// @details
/// The `x`, `pc`, and `halted` fields form the minimal execution state.
/// The remaining fields are the privilege and CSR state, laid out so that
/// a zeroed `hart_t` is a valid reset image once `hart_reset()` selects
/// M-mode.
/// `mip` stores only the software-writable pending bits; the timer and
/// software interrupt lines are merged when the register is read.
typedef struct {
  uint32_t x[32];  ///< Integer register file; `x[0]` is hard-wired zero.
  uint32_t pc;     ///< Program counter of the next instruction.
  int halted;      ///< Nonzero when this hart must not be scheduled.

  /// @name Privilege and status
  /// @{
  uint32_t priv;    ///< Current privilege (`ROCO_PRIV_*`).
  uint32_t mstatus; ///< Implemented `mstatus` bits.
  /// @}
  /// @name Machine trap CSRs
  /// @{
  uint32_t mtvec;   ///< Machine trap vector (base plus zero/extended mode).
  uint32_t mepc;    ///< Machine exception PC; low two bits are zero.
  uint32_t mcause;  ///< Machine trap cause.
  uint32_t mtval;   ///< Machine trap value.
  uint32_t mscratch; ///< Machine scratch register.
  /// @}
  /// @name Supervisor trap CSRs
  /// @{
  uint32_t stvec;    ///< Supervisor trap vector.
  uint32_t sepc;     ///< Supervisor exception PC; low two bits are zero.
  uint32_t scause;   ///< Supervisor trap cause.
  uint32_t stval;    ///< Supervisor trap value.
  uint32_t sscratch; ///< Supervisor scratch register.
  /// @}
  /// @name Delegation, interrupts, and translation configuration
  /// @{
  uint32_t medeleg;   ///< Exception delegation mask.
  uint32_t mideleg;   ///< Interrupt delegation mask.
  uint32_t mie;       ///< Machine interrupt enables.
  uint32_t mip;       ///< Software-writable pending interrupt bits.
  uint32_t mcounteren; ///< Machine counter enable bits.
  uint32_t scounteren; ///< Supervisor counter enable bits.
  uint32_t satp;       ///< Supervisor address-translation configuration.
  /// @}
  /// @name Counters
  /// @{
  uint64_t mcycle;   ///< Machine cycle counter (advanced once per step).
  uint64_t minstret; ///< Retired-instruction counter.
  /// @}
  /// @name Vector CSR storage (stored only; not interpreted by execution)
  /// @{
  uint32_t vstart; ///< Vector start index.
  uint32_t vl;     ///< Vector length.
  uint32_t vtype;  ///< Vector type.
  /// @}
  roco_mmu_state_t mmu; ///< Translation mirrors and TLBs owned by the MMU.
  /// @name Model bookkeeping
  /// @{
  uint32_t reset_magic;  ///< `ROCO_HART_MAGIC` once reset has run.
  int instret_written;   ///< The current instruction wrote `minstret`.
  /// @}
} hart_t;

/// @brief Flush a hart's local address-translation cache.
/// @param h Hart whose TLB should be invalidated.
///
/// @details
/// Called when `satp` is written and when `SFENCE.VMA` retires. The
/// translation unit supplies the definition. The declaration is plain (no
/// configuration macro) so the hook is available to every build.
void mmu_flush(hart_t *h);

/// @brief Translate a virtual address through the Sv32 MMU.
/// @param m Machine owning SDRAM and the bus.
/// @param h Hart supplying the translation context.
/// @param vaddr Virtual address to translate.
/// @param access Access class: fetch, load, or store.
/// @param paddr Receives the physical address; unchanged address on bypass.
/// @return Zero on success, or a `ROCO_CAUSE_*` page-fault cause.
uint32_t roco_mmu_translate(machine_t *m, hart_t *h, uint32_t vaddr,
                            roco_mmu_access_t access, uint32_t *paddr);

/// @brief Update the `satp` mirror and invalidate both TLBs.
/// @param h Hart whose translation context changes.
/// @param satp New `satp` value.
void mmu_set_satp(hart_t *h, uint32_t satp);

/// @brief Update the current-privilege mirror.
/// @param h Hart whose privilege changes.
/// @param priv New privilege.
void mmu_set_privilege(hart_t *h, uint32_t priv);

/// @brief Update the `mstatus` mirror examined by translation.
/// @param h Hart whose status changes.
/// @param mstatus New `mstatus` value.
void mmu_set_mstatus(hart_t *h, uint32_t mstatus);

/// @brief Reset a hart to its architectural reset state.
/// @param h Hart to reset.
/// @param pc Reset program counter.
///
/// Clears registers, CSRs, counters, and vector storage; selects M-mode;
/// leaves `mstatus.MPP` at U (zero) as required by the RTL. Machine code
/// that replaces `memset()` with explicit reset may call this directly.
void hart_reset(hart_t *h, uint32_t pc);

/// @brief Execute one instruction on a hart.
///
/// The execution side implements this entry point. The machine calls it
/// once per scheduled instruction; the definition in src/hart.c documents
/// the parameter and return contract.
int hart_step(machine_t *m, hart_t *h);

/// @brief Execute a SYSTEM instruction (CSR access, ECALL, EBREAK, xRET...).
/// @param m Machine owning memory and devices.
/// @param h Hart executing the instruction.
/// @param insn Validated SYSTEM instruction word.
/// @param pc Address of the instruction.
/// @return Zero when retired, or a nonzero halt/trap request.
///
/// Defined in `src/hart.c` and called from `src/decode.c`. A nonzero return
/// is `(int)cause + 1`; `hart_step()` turns it into a precise trap.
int roco_exec_system(machine_t *m, hart_t *h, uint32_t insn, uint32_t pc);

#endif
