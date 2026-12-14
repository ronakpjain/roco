/// @file mmu.c
/// @brief Sv32 translation, page-table walk, permission checks, and TLBs.
///
/// @details
/// This file mirrors `soc/rtl/core/roco_cpu_mmu.sv`:
///
/// - Translation is active only when `satp[31]` selects Sv32 and the
///   effective privilege is S or U. M-mode fetches always bypass; data uses
///   `mstatus.MPRV ? mstatus.MPP : priv` as its effective privilege, and
///   that override is applied regardless of the current mode.
/// - The walker reads the root PTE at `{satp[19:0], VA[31:22], 2'b00}` and
///   a second-level PTE at `{pte[29:10], VA[21:12], 2'b00}`. Both
///   page-table addresses must be inside SDRAM because the RTL walker reads
///   through the SDRAM port.
/// - A/D bits are software-managed: A must be set for every access and D
///   must be set for stores, atomics, and SC. The model never writes a PTE.
/// - Permissions match the RTL functions `pte_perm_ok` and `tlb_perm_ok`.
///   Fetch requires X and ignores SUM; an S-mode fetch from a U page faults.
///   Loads honour MXR. S-mode data accesses to a U page require SUM.
/// - PPN subsets match the SoC's 32-bit physical address space: a 4 KiB leaf
///   uses `pte[29:10]` and a 4 MiB leaf uses `pte[29:20]` with `VA[21:12]`.
///   `pte[31:30]`, `pte[9:8]` (RSW), and the G bit are ignored.
/// - The 16-entry direct-mapped ITLB/DTLB are keyed by VPN only. ASIDs are
///   accepted in `satp` but do not tag entries. A superpage is cached as the
///   specific 4 KiB translation that caused the walk, exactly like the RTL.
///   `mmu_flush()` invalidates both TLBs; a `satp` write and SFENCE.VMA call
///   it. FENCE.I has no local TLB effect.
///
/// The CSR file mirrors `satp`, `priv`, and `mstatus` into `hart_t::mmu`
/// through the setters below. Translation reads the mirror, and a `satp`
/// write invalidates the cache in the same operation.
///
/// @see roco_model/hart.h
/// @see hart.c
/// @see exec_i.c
/// @see exec_a.c

#include <stdint.h>

#include "roco_model/machine.h"

/// @name satp fields
/// @{
#define ROCO_SATP_MODE 0x80000000u ///< satp[31]: Sv32 translation enabled.
#define ROCO_SATP_PPN_MASK 0x000FFFFFu ///< satp[19:0]: root page-table PPN.
/// @}

/// @name PTE bits
/// @{
#define MMU_PTE_V 0x001u ///< Valid.
#define MMU_PTE_R 0x002u ///< Readable.
#define MMU_PTE_W 0x004u ///< Writable.
#define MMU_PTE_X 0x008u ///< Executable.
#define MMU_PTE_U 0x010u ///< User page.
#define MMU_PTE_G 0x020u ///< Global (ignored).
#define MMU_PTE_A 0x040u ///< Accessed (software-managed).
#define MMU_PTE_D 0x080u ///< Dirty (software-managed, stores only).
/// @}

/// @brief Cached permission subset; R, W, X, U, A, D stay in PTE positions.
#define MMU_TLB_PERM_MASK 0xDEu

/// @brief Invalidate every entry in one TLB.
/// @param tlb TLB to clear.
static void tlb_flush(roco_tlb_t *tlb) {
  for (unsigned index = 0; index < ROCO_TLB_ENTRIES; index++) {
    tlb->valid[index] = 0u;
  }
}

/// @brief Invalidate a hart's local ITLB and DTLB.
/// @param h Hart whose translations are dropped.
///
/// @details Called when the CSR file writes `satp` and when SFENCE.VMA
/// retires. ASIDs do not tag the lookup path, so every entry is dropped.
void mmu_flush(hart_t *h) {
  if (h == NULL) {
    return;
  }
  tlb_flush(&h->mmu.itlb);
  tlb_flush(&h->mmu.dtlb);
}

/// @brief Update the `satp` mirror and invalidate both TLBs.
/// @param h Hart whose translation context changes.
/// @param satp New `satp` value; MODE zero stores zero.
void mmu_set_satp(hart_t *h, uint32_t satp) {
  if (h == NULL) {
    return;
  }
  h->mmu.satp = ((satp & ROCO_SATP_MODE) != 0u) ? satp : 0u;
  mmu_flush(h);
}

/// @brief Update the current-privilege mirror.
/// @param h Hart whose privilege changes.
/// @param priv New privilege (0 = U, 1 = S, 3 = M).
void mmu_set_privilege(hart_t *h, uint32_t priv) {
  if (h != NULL) {
    h->mmu.priv = priv & 0x3u;
  }
}

/// @brief Update the `mstatus` mirror examined by translation.
/// @param h Hart whose status changes.
/// @param mstatus New `mstatus` value.
void mmu_set_mstatus(hart_t *h, uint32_t mstatus) {
  if (h != NULL) {
    h->mmu.mstatus = mstatus;
  }
}

/// @brief Record a page fault and return its cause.
/// @param h Hart that faulted.
/// @param vaddr Faulting virtual address (PC for an instruction fault).
/// @param access Access class that faulted.
/// @return Instruction, load, or store page-fault cause.
static uint32_t record_fault(hart_t *h, uint32_t vaddr,
                             roco_mmu_access_t access) {
  uint32_t cause;
  switch (access) {
  case ROCO_MMU_FETCH:
    cause = ROCO_CAUSE_INSTR_PAGE_FAULT;
    break;
  case ROCO_MMU_STORE:
    cause = ROCO_CAUSE_STORE_PAGE_FAULT;
    break;
  case ROCO_MMU_LOAD:
  default:
    cause = ROCO_CAUSE_LOAD_PAGE_FAULT;
    break;
  }
  h->mmu.fault_cause = cause;
  h->mmu.fault_tval = vaddr;
  return cause;
}

/// @brief Report whether a PTE is valid under the Sv32 W-without-R rule.
/// @param pte Page-table entry.
/// @return Nonzero when V is set and W is not set without R.
static int pte_valid(uint32_t pte) {
  return ((pte & MMU_PTE_V) != 0u) &&
         !(((pte & MMU_PTE_W) != 0u) && ((pte & MMU_PTE_R) == 0u));
}

/// @brief Report whether a PTE is a leaf.
/// @param pte Page-table entry.
/// @return Nonzero when R or X selects a leaf.
static int pte_leaf(uint32_t pte) {
  return (pte & (MMU_PTE_R | MMU_PTE_X)) != 0u;
}

/// @brief Check Sv32 permissions for a PTE or cached TLB permission word.
/// @param bits Access bits in PTE positions.
/// @param access Access class: fetch, load, or store.
/// @param priv Effective privilege (U, S, or M).
/// @param sum `mstatus.SUM`, used only for S-mode data accesses.
/// @param mxr `mstatus.MXR`, used only for loads.
/// @return Nonzero when the access is permitted.
static int access_permitted(uint32_t bits, roco_mmu_access_t access,
                            uint32_t priv, int sum, int mxr) {
  int ok = (bits & MMU_PTE_A) != 0u;

  if (access == ROCO_MMU_FETCH) {
    ok = ok && ((bits & MMU_PTE_X) != 0u);
    if (priv == ROCO_PRIV_U) {
      ok = ok && ((bits & MMU_PTE_U) != 0u);
    } else if (priv == ROCO_PRIV_S) {
      ok = ok && ((bits & MMU_PTE_U) == 0u);
    }
  } else {
    if (access == ROCO_MMU_STORE) {
      ok = ok && ((bits & MMU_PTE_W) != 0u) &&
           ((bits & MMU_PTE_D) != 0u);
    } else {
      ok = ok && (((bits & MMU_PTE_R) != 0u) ||
                  (mxr && ((bits & MMU_PTE_X) != 0u)));
    }
    if (priv == ROCO_PRIV_U) {
      ok = ok && ((bits & MMU_PTE_U) != 0u);
    } else if ((priv == ROCO_PRIV_S) && ((bits & MMU_PTE_U) != 0u)) {
      ok = ok && sum;
    }
  }
  return ok;
}

/// @brief Compute the privilege used for a translation.
/// @param h Hart whose context is examined.
/// @param access Access class: fetch, load, or store.
/// @return Current privilege for fetch, or the MPRV/MPP override for data.
static uint32_t effective_privilege(const hart_t *h,
                                    roco_mmu_access_t access) {
  if (access == ROCO_MMU_FETCH) {
    return h->mmu.priv & 0x3u;
  }
  if ((h->mmu.mstatus & ROCO_MSTATUS_MPRV) != 0u) {
    return (h->mmu.mstatus >> ROCO_MSTATUS_MPP_SHIFT) & 0x3u;
  }
  return h->mmu.priv & 0x3u;
}

/// @brief Select the instruction or data TLB for an access.
/// @param h Hart whose TLBs are selected.
/// @param access Access class.
/// @return Instruction TLB for fetches, data TLB otherwise.
static roco_tlb_t *select_tlb(hart_t *h, roco_mmu_access_t access) {
  return (access == ROCO_MMU_FETCH) ? &h->mmu.itlb : &h->mmu.dtlb;
}

/// @brief Install a translation in the direct-mapped TLB.
/// @param tlb TLB to update.
/// @param index Direct-map index (`VPN[3:0]`).
/// @param tag VPN tag (`VPN[19:4]`).
/// @param ppn Physical page number of the accessed 4 KiB page.
/// @param bits PTE access bits to cache.
static void tlb_install(roco_tlb_t *tlb, uint32_t index, uint32_t tag,
                        uint32_t ppn, uint32_t bits) {
  tlb->tag[index] = tag;
  tlb->ppn[index] = ppn;
  tlb->perm[index] = (uint8_t)(bits & MMU_TLB_PERM_MASK);
  tlb->valid[index] = 1u;
}

/// @brief Walk the page table for a virtual address.
/// @param m Machine owning SDRAM and the bus.
/// @param h Hart whose `satp` supplies the root.
/// @param vaddr Virtual address being translated.
/// @param access Access class for permission checking.
/// @param priv Effective privilege for permission checking.
/// @param sum `mstatus.SUM`.
/// @param mxr `mstatus.MXR`.
/// @param ppn Output physical page number of the accessed 4 KiB page.
/// @param bits Output PTE access bits for the TLB entry.
/// @return Zero on a successful walk, or a page-fault cause.
static uint32_t walk_page_table(machine_t *m, hart_t *h, uint32_t vaddr,
                                roco_mmu_access_t access, uint32_t priv,
                                int sum, int mxr, uint32_t *ppn,
                                uint32_t *bits) {
  const uint32_t root_addr =
      ((h->mmu.satp & ROCO_SATP_PPN_MASK) << 12) |
      (((vaddr >> 22) & 0x3FFu) << 2);

  if (!roco_addr_in_sdram(root_addr)) {
    return record_fault(h, vaddr, access);
  }

  const uint32_t root_pte = bus_read(m, root_addr, 4u);
  if (!pte_valid(root_pte)) {
    return record_fault(h, vaddr, access);
  }

  if (pte_leaf(root_pte)) {
    /* A level-1 leaf is a 4 MiB superpage and must be aligned. */
    if ((root_pte & 0x000FFC00u) != 0u) {
      return record_fault(h, vaddr, access);
    }
    if (!access_permitted(root_pte, access, priv, sum, mxr)) {
      return record_fault(h, vaddr, access);
    }
    /* PPN[9:0] comes from the PTE and PPN[19:10] from the address. */
    *ppn = (((root_pte >> 20) & 0x3FFu) << 10) |
           ((vaddr >> 12) & 0x3FFu);
    *bits = root_pte;
    return 0u;
  }

  /* U, A, and D are reserved in an Sv32 non-leaf PTE. */
  if ((root_pte & (MMU_PTE_U | MMU_PTE_A | MMU_PTE_D)) != 0u) {
    return record_fault(h, vaddr, access);
  }

  const uint32_t level0_addr =
      (((root_pte >> 10) & 0xFFFFFu) << 12) |
      (((vaddr >> 12) & 0x3FFu) << 2);
  if (!roco_addr_in_sdram(level0_addr)) {
    return record_fault(h, vaddr, access);
  }

  const uint32_t pte = bus_read(m, level0_addr, 4u);
  if (!pte_valid(pte) || !pte_leaf(pte)) {
    return record_fault(h, vaddr, access);
  }
  if (!access_permitted(pte, access, priv, sum, mxr)) {
    return record_fault(h, vaddr, access);
  }

  *ppn = (pte >> 10) & 0xFFFFFu;
  *bits = pte;
  return 0u;
}

/// @brief Translate a virtual address through the Sv32 MMU.
/// @param m Machine owning SDRAM and the bus.
/// @param h Hart supplying `satp`, privilege, and `mstatus` mirrors.
/// @param vaddr Virtual address to translate.
/// @param access Access class: fetch, load, or store.
/// @param paddr Output physical address; set to @p vaddr when bypassed.
/// @return Zero on success, or a `ROCO_CAUSE_*` page-fault cause.
///
/// @details A faulting fetch reports cause 12, a load cause 13, and a store,
/// AMO, or SC cause 15. The caller supplies the virtual address to the trap
/// path as `mtval`/`stval`.
uint32_t roco_mmu_translate(machine_t *m, hart_t *h, uint32_t vaddr,
                            roco_mmu_access_t access, uint32_t *paddr) {
  if ((h == NULL) || (m == NULL)) {
    return 0u;
  }
  if (paddr == NULL) {
    return record_fault(h, vaddr, access);
  }
  *paddr = vaddr;

  if ((h->mmu.satp & ROCO_SATP_MODE) == 0u) {
    return 0u;
  }

  const uint32_t priv = effective_privilege(h, access);
  if (priv == ROCO_PRIV_M) {
    return 0u;
  }

#ifdef ROCO_WEB
  extern void web_translation(void);
  web_translation();
#endif
  const int sum = (h->mmu.mstatus & ROCO_MSTATUS_SUM) != 0u;
  const int mxr = (h->mmu.mstatus & ROCO_MSTATUS_MXR) != 0u;
  const uint32_t vpn = vaddr >> 12;
  const uint32_t index = vpn & (ROCO_TLB_ENTRIES - 1u);
  const uint32_t tag = vpn >> 4;

  roco_tlb_t *tlb = select_tlb(h, access);
  if ((tlb->valid[index] != 0u) && (tlb->tag[index] == tag)) {
    if (!access_permitted(tlb->perm[index], access, priv, sum, mxr)) {
      return record_fault(h, vaddr, access);
    }
    *paddr = (tlb->ppn[index] << 12) | (vaddr & 0xFFFu);
    return 0u;
  }

  uint32_t ppn = 0u;
  uint32_t bits = 0u;
  const uint32_t cause =
      walk_page_table(m, h, vaddr, access, priv, sum, mxr, &ppn, &bits);
  if (cause != 0u) {
    return cause;
  }

  tlb_install(tlb, index, tag, ppn, bits);
  *paddr = (ppn << 12) | (vaddr & 0xFFFu);
  return 0u;
}
