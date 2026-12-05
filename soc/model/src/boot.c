/// @file boot.c
/// @brief Boot status, hart 1 mailbox, restart, and tohost register model.
///
/// @details
/// The fast model skips the UART boot loader: `machine_load_bin()` has
/// already placed a flat image in SDRAM. These registers preserve the
/// software-visible parts of the boot path that a running image can use.
///
/// Writing the hart 1 mailbox entry at `0x110` publishes that address.
/// Any write with at least one active strobe to `0x114` releases hart 1 at
/// the published address in M-mode with `mhartid = 1`. Writing `0x108`
/// restarts the loaded image: halt and exit state are cleared and hart 1 is
/// parked until it is released again. A committed full-word write of a
/// word-aligned SDRAM entry to `0x10c` warm-restarts both harts into that
/// entry while retaining timer and UART state. A write to `0x1000`
/// accumulates the exit code by byte strobe and halts both harts.
///
/// @see machine.h
/// @see arch.h

#include "roco_model/machine.h"

/* Initialize boot status, image base, and the hart 1 mailbox. */
void boot_init(machine_t *m) {
  m->boot.status = 0;
  m->boot.base = ROCO_SDRAM_BASE;
  m->boot.hart1_addr = ROCO_SDRAM_BASE;
  m->boot.hart1_release = 0;
  m->boot.restart_pending = 0;
  m->boot.warm_entry = 0;
  m->boot.warm_active = 0;
  m->boot.warm_restart_pending = 0;
}

/* Read a boot, mailbox, or tohost register word. */
uint32_t boot_read(const machine_t *m, uint32_t offset) {
  switch (offset) {
  case ROCO_APB_BOOT_STATUS:
    return m->boot.status;
  case ROCO_APB_BOOT_BASE:
    return m->boot.warm_active ? m->boot.warm_entry : m->boot.base;
  case ROCO_APB_WARM_BOOT:
    return ROCO_WARM_BOOT_MAGIC;
  case ROCO_APB_HART1_ADDR:
    return m->boot.hart1_addr;
  case ROCO_APB_HART1_RELEASE:
    return (uint32_t)(m->boot.hart1_release != 0);
  case ROCO_APB_TOHOST:
    return m->exit_code;
  default:
    return 0;
  }
}

/* Write a boot, mailbox, or tohost register word. */
void boot_write(machine_t *m, uint32_t offset, uint32_t value,
                uint8_t strobes) {
  if (strobes == 0u) {
    return;
  }

  switch (offset) {
  case ROCO_APB_BOOT_RESTART:
    /* Hardware applies restart when the access retires, so defer the state
       change until the current hart_step() has finished. */
    m->boot.restart_pending = 1;
    break;
  case ROCO_APB_WARM_BOOT:
    /* Only a committed full-word store of a word-aligned SDRAM entry arms
       the warm path. Defer the restart for the same retire-order reason as
       a loader restart. */
    if ((strobes == 0xFu) && ((value & 0x3u) == 0u) &&
        roco_addr_in_sdram(value)) {
      m->boot.warm_entry = value;
      m->boot.warm_restart_pending = 1;
    }
    break;
  case ROCO_APB_HART1_ADDR:
    m->boot.hart1_addr =
        roco_merge_strobes(m->boot.hart1_addr, value, strobes);
    break;
  case ROCO_APB_HART1_RELEASE:
    machine_release_hart1(m);
    break;
  case ROCO_APB_TOHOST:
    m->exit_code = roco_merge_strobes(m->exit_code, value, strobes);
    m->halted = 1;
    m->harts[0].halted = 1;
    m->harts[1].halted = 1;
    break;
  default:
    /* Boot status and base are owned by the load path; other offsets are
       write-ignore, matching the unmapped APB behavior. */
    break;
  }
}
