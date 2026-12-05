/// @file ram.c
/// @brief SDRAM backing store for the fast Roco model.
///
/// @details
/// The model owns a single 32 MiB zero-filled array that stands in for the
/// SDRAM device, controller, and caches. Accesses are simple little-endian
/// byte operations; instruction fetch outside the window returns zero so
/// the execution side can treat it as an illegal instruction.
///
/// @see machine.h
/// @see bus.c

#include <stdlib.h>

#include "roco_model/machine.h"

/* Allocate and clear the SDRAM window. */
int ram_init(machine_t *m) {
  if (m->ram != NULL) {
    return 0;
  }
  m->ram = (uint8_t *)calloc((size_t)ROCO_SDRAM_SIZE, sizeof(uint8_t));
  return (m->ram != NULL) ? 0 : -1;
}

/* Release the SDRAM window. */
void ram_free(machine_t *m) {
  free(m->ram);
  m->ram = NULL;
}

/// @brief Translate an address into a bounded SDRAM offset.
/// @param addr Byte address to translate.
/// @param size Access size in bytes.
/// @param offset Output offset from @ref ROCO_SDRAM_BASE.
/// @return Nonzero when the complete access lies inside SDRAM.
static int ram_offset(uint32_t addr, unsigned size, uint32_t *offset) {
  if ((size != 1u) && (size != 2u) && (size != 4u)) {
    return 0;
  }
  if (!roco_addr_in_sdram(addr)) {
    return 0;
  }
  const uint32_t candidate = addr - ROCO_SDRAM_BASE;
  if (candidate > (ROCO_SDRAM_SIZE - size)) {
    return 0;
  }
  *offset = candidate;
  return 1;
}

/* Fetch one instruction word from SDRAM. */
uint32_t ram_fetch(const machine_t *m, uint32_t addr) {
  return ram_load(m, addr, 4u);
}

/* Load 1, 2, or 4 bytes from SDRAM. */
uint32_t ram_load(const machine_t *m, uint32_t addr, unsigned size) {
  uint32_t offset = 0;
  if ((m->ram == NULL) || !ram_offset(addr, size, &offset)) {
    return 0;
  }

  uint32_t value = 0;
  for (unsigned byte = 0; byte < size; byte++) {
    value |= (uint32_t)m->ram[offset + byte] << (byte * 8u);
  }
  return value;
}

/* Store 1, 2, or 4 bytes to SDRAM. */
void ram_store(machine_t *m, uint32_t addr, unsigned size, uint32_t value) {
  uint32_t offset = 0;
  if ((m->ram == NULL) || !ram_offset(addr, size, &offset)) {
    return;
  }

  for (unsigned byte = 0; byte < size; byte++) {
    m->ram[offset + byte] = (uint8_t)(value >> (byte * 8u));
  }
}
