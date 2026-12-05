/// @file machine.c
/// @brief Top-level machine lifecycle, image loading, and scheduling.
///
/// @details
/// The machine owns the two harts, the SDRAM array, device state, and the
/// shared `mtime` counter. Each `machine_step()` executes exactly one
/// instruction on the currently scheduled hart and then advances time by
/// one tick, independent of which hart ran.
///
/// Scheduling is a strict round robin over runnable harts. A halted hart
/// is skipped, and hart 1 is also skipped until software writes the release
/// mailbox. A `tohost` write (handled in boot.c) halts both harts, after
/// which `machine_step()` reports completion. A warm-boot write retires
/// after the current instruction, resets both harts to M-mode, and starts
/// hart 0 at the committed entry without touching time or UART state.
///
/// @see machine.h
/// @see hart.h

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "roco_model/machine.h"

/// @brief Report whether a hart may be scheduled.
/// @param m Machine to inspect.
/// @param index Hart index (0 or 1).
/// @return Nonzero when the hart is neither halted nor parked.
static int hart_runnable(const machine_t *m, int index) {
  if (m->harts[index].halted != 0) {
    return 0;
  }
  if ((index == 1) && (m->boot.hart1_release == 0)) {
    return 0;
  }
  return 1;
}

/// @brief Find the next runnable hart after a given index.
/// @param m Machine to inspect.
/// @param from Index to search after.
/// @return Runnable hart index, or -1 when none can execute.
static int next_runnable(const machine_t *m, int from) {
  for (int step = 1; step <= 2; step++) {
    const int index = (from + step) % 2;
    if (hart_runnable(m, index)) {
      return index;
    }
  }
  return -1;
}

/* Zero and initialize a machine. */
void machine_init(machine_t *m) {
  memset(m, 0, sizeof(*m));
  (void)ram_init(m);
  uart_init(m);
  timer_init(m);
  flash_init(m);
  boot_init(m);

  m->harts[0].pc = m->boot.base;
  m->harts[1].pc = m->boot.hart1_addr;
  m->harts[1].halted = 1; /* Parked until the release mailbox is written. */
  m->current = 0;
  m->halted = 0;
  m->exit_code = 0;
  m->trace = 0;
}

/* Release every resource owned by a machine. */
void machine_free(machine_t *m) {
  flash_free(m);
  ram_free(m);
  memset(&m->harts, 0, sizeof(m->harts));
  m->halted = 1;
}

/* Reset both harts and boot registers for an image at a new base. */
void machine_set_image(machine_t *m, uint32_t base) {
  /* A fresh image resets both harts to their architectural reset state. */
  memset(&m->harts[0], 0, sizeof(m->harts[0]));
  memset(&m->harts[1], 0, sizeof(m->harts[1]));

  m->boot.base = base;
  m->boot.status = 1u; /* The model's load path is the boot loader. */
  m->boot.hart1_addr = base;
  m->boot.hart1_release = 0;
  m->boot.restart_pending = 0;
  m->boot.warm_entry = 0;
  m->boot.warm_active = 0;
  m->boot.warm_restart_pending = 0;

  m->harts[0].pc = base;
  m->harts[1].pc = base;
  m->harts[1].halted = 1;
  m->current = 0;
  m->halted = 0;
  m->exit_code = 0;
}

/* Load a flat binary image into SDRAM. */
int machine_load_bin(machine_t *m, const char *path, uint32_t base) {
  if ((m == NULL) || (path == NULL) || (m->ram == NULL) ||
      !roco_addr_in_sdram(base)) {
    return -1;
  }

  FILE *image = fopen(path, "rb");
  if (image == NULL) {
    return -1;
  }

  int result = -1;
  if (fseek(image, 0, SEEK_END) == 0) {
    const long length = ftell(image);
    if ((length >= 0) && (fseek(image, 0, SEEK_SET) == 0)) {
      const uint32_t offset = base - ROCO_SDRAM_BASE;
      const uint64_t size = (uint64_t)length;
      if (size <= ((uint64_t)ROCO_SDRAM_SIZE - (uint64_t)offset)) {
        if (fread(m->ram + offset, 1, (size_t)size, image) == (size_t)size) {
          result = 0;
        }
      }
    }
  }
  (void)fclose(image);
  if (result != 0) {
    return -1;
  }

  machine_set_image(m, base);
  return 0;
}

/* Return the architectural hart identifier for a hart pointer. */
int machine_hart_id(const machine_t *m, const hart_t *h) {
  return (h == &m->harts[1]) ? 1 : 0;
}

/* Report whether every hart has halted. */
int machine_all_halted(const machine_t *m) {
  if (m->halted != 0) {
    return 1;
  }
  return ((m->harts[0].halted != 0) && (m->harts[1].halted != 0)) ? 1 : 0;
}

/* Publish the mailbox entry and release hart 1 from reset. */
void machine_release_hart1(machine_t *m) {
  m->boot.hart1_release = 1;
  m->harts[1].pc = m->boot.hart1_addr;
  m->harts[1].halted = 0;
}

/* Restart the loaded image: clear halt/exit and re-park hart 1. */
void machine_restart(machine_t *m) {
  m->halted = 0;
  m->exit_code = 0;

  m->boot.hart1_release = 0;
  m->boot.hart1_addr = m->boot.base;
  m->boot.restart_pending = 0;
  m->boot.warm_entry = 0;
  m->boot.warm_active = 0;
  m->boot.warm_restart_pending = 0;

  m->harts[0].pc = m->boot.base;
  m->harts[0].halted = 0;
  m->harts[1].pc = m->boot.hart1_addr;
  m->harts[1].halted = 1;
  m->current = 0;
}

/* Warm restart: reset both harts to M-mode at the committed entry. */
void machine_warm_restart(machine_t *m) {
  m->halted = 0;
  m->exit_code = 0;
  m->boot.status = 1u;
  m->boot.hart1_release = 0;
  m->boot.restart_pending = 0;
  m->boot.warm_restart_pending = 0;
  m->boot.warm_active = 1;

  hart_reset(&m->harts[0], m->boot.warm_entry);
  hart_reset(&m->harts[1], m->boot.hart1_addr);
  m->harts[1].halted = 1;
  m->current = 0;
}

/* Execute one instruction and advance machine time. */
int machine_step(machine_t *m) {
  if (machine_all_halted(m)) {
    return 1;
  }

  if (!hart_runnable(m, m->current)) {
    const int selected = next_runnable(m, m->current);
    if (selected < 0) {
      return 1;
    }
    m->current = selected;
  }

  hart_t *hart = &m->harts[m->current];
  if (m->trace != 0) {
    (void)fprintf(stderr,
                  "pc=%08" PRIx32 " instr=%08" PRIx32 " mtime=%" PRIu64
                  " hart=%d\n",
                  hart->pc, bus_fetch(m, hart->pc), m->mtime, m->current);
  }

  if (hart_step(m, hart) != 0) {
    hart->halted = 1;
  }

  /* Time advances once per attempted instruction, whichever hart ran. */
  timer_tick(m);

  /* A restart write retires only after the instruction that performed it.
     The loader restart wins if both requests were somehow pending. */
  if (m->boot.restart_pending != 0) {
    machine_restart(m);
  } else if (m->boot.warm_restart_pending != 0) {
    machine_warm_restart(m);
  }

  const int selected = next_runnable(m, m->current);
  if (selected >= 0) {
    m->current = selected;
  }

  return machine_all_halted(m) ? 1 : 0;
}
