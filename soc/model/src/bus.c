/// @file bus.c
/// @brief SDRAM-versus-APB bus decode for the fast Roco model.
///
/// @details
/// The bus mirrors the RTL address split: the 32 MiB window at
/// `0x10000000` is SDRAM and every other address reaches the APB register
/// bank. APB addresses are word-aligned before dispatch and alias through
/// their low 16 bits. Byte strobes are derived from the original address
/// and access size, merged into the selected byte lanes on a write, and
/// used to select a lane on a read.
///
/// Unmapped APB offsets read as zero and ignore writes. Instruction fetch
/// is only valid in SDRAM; a fetch anywhere else returns zero, which the
/// execution side treats as an illegal instruction.
///
/// @see machine.h
/// @see ram.c
/// @see uart.c
/// @see timer.c
/// @see boot.c
/// @see flash.c

#include "roco_model/machine.h"

/// @brief Read one word from the APB register bank.
/// @param m Machine owning the devices.
/// @param offset Word-aligned low-16-bit APB offset.
/// @return Register word, or zero when the offset is unmapped.
static uint32_t apb_read(machine_t *m, uint32_t offset) {
  switch (offset) {
  case ROCO_APB_UART_DATA:
  case ROCO_APB_UART_STATUS:
    return uart_read(m, offset);
  case ROCO_APB_MTIME_LO:
  case ROCO_APB_MTIME_HI:
  case ROCO_APB_MTIMECMP0_LO:
  case ROCO_APB_MTIMECMP0_HI:
  case ROCO_APB_TIMER_PENDING0:
  case ROCO_APB_TIMER_PENDING1:
  case ROCO_APB_SWIP0:
  case ROCO_APB_SWIP1:
  case ROCO_APB_MTIMECMP1_LO:
  case ROCO_APB_MTIMECMP1_HI:
    return timer_read(m, offset);
  case ROCO_APB_BOOT_STATUS:
  case ROCO_APB_BOOT_BASE:
  case ROCO_APB_BOOT_RESTART:
  case ROCO_APB_WARM_BOOT:
  case ROCO_APB_HART1_ADDR:
  case ROCO_APB_HART1_RELEASE:
  case ROCO_APB_TOHOST:
    return boot_read(m, offset);
  case ROCO_APB_FLASH_CAP:
  case ROCO_APB_FLASH_CS:
  case ROCO_APB_FLASH_DATA:
    return flash_read(m, offset);
  default:
    return 0;
  }
}

/// @brief Write one word to the APB register bank.
/// @param m Machine owning the devices.
/// @param offset Word-aligned low-16-bit APB offset.
/// @param value Value shifted into its original byte lanes.
/// @param strobes Active byte strobes.
static void apb_write(machine_t *m, uint32_t offset, uint32_t value,
                      uint8_t strobes) {
  switch (offset) {
  case ROCO_APB_UART_DATA:
  case ROCO_APB_UART_STATUS:
    uart_write(m, offset, value, strobes);
    break;
  case ROCO_APB_MTIME_LO:
  case ROCO_APB_MTIME_HI:
  case ROCO_APB_MTIMECMP0_LO:
  case ROCO_APB_MTIMECMP0_HI:
  case ROCO_APB_TIMER_PENDING0:
  case ROCO_APB_TIMER_PENDING1:
  case ROCO_APB_SWIP0:
  case ROCO_APB_SWIP1:
  case ROCO_APB_MTIMECMP1_LO:
  case ROCO_APB_MTIMECMP1_HI:
    timer_write(m, offset, value, strobes);
    break;
  case ROCO_APB_BOOT_STATUS:
  case ROCO_APB_BOOT_BASE:
  case ROCO_APB_BOOT_RESTART:
  case ROCO_APB_WARM_BOOT:
  case ROCO_APB_HART1_ADDR:
  case ROCO_APB_HART1_RELEASE:
  case ROCO_APB_TOHOST:
    boot_write(m, offset, value, strobes);
    break;
  case ROCO_APB_FLASH_CAP:
  case ROCO_APB_FLASH_CS:
  case ROCO_APB_FLASH_DATA:
    flash_write(m, offset, value, strobes);
    break;
  default:
    break;
  }
}

/* Fetch an instruction word from SDRAM. */
uint32_t bus_fetch(machine_t *m, uint32_t addr) {
  if (!roco_addr_in_sdram(addr)) {
    return 0;
  }
  return ram_fetch(m, addr);
}

/* Read a byte, half-word, or word through the bus. */
uint32_t bus_read(machine_t *m, uint32_t addr, unsigned size) {
  if ((size != 1u) && (size != 2u) && (size != 4u)) {
    return 0;
  }
  if (roco_addr_in_sdram(addr)) {
    return ram_load(m, addr, size);
  }

  const uint32_t offset = addr & ROCO_APB_OFFSET_MASK;
  const uint32_t word = apb_read(m, offset & ~0x3u);
  if (size == 4u) {
    return word;
  }

  const unsigned shift = (offset & 0x3u) * 8u;
  const uint32_t mask = (size == 1u) ? 0xFFu : 0xFFFFu;
  return (word >> shift) & mask;
}

/* Write a byte, half-word, or word through the bus. */
void bus_write(machine_t *m, uint32_t addr, unsigned size, uint32_t value) {
  if ((size != 1u) && (size != 2u) && (size != 4u)) {
    return;
  }
  if (roco_addr_in_sdram(addr)) {
    ram_store(m, addr, size, value);
    return;
  }

  const uint32_t offset = addr & ROCO_APB_OFFSET_MASK;
  const unsigned lane = offset & 0x3u;
  uint8_t strobes = 0;
  for (unsigned byte = 0; byte < size; byte++) {
    const unsigned strobe_lane = lane + byte;
    if (strobe_lane < 4u) {
      strobes |= (uint8_t)(1u << strobe_lane);
    }
  }
  const uint32_t lane_value = value << (lane * 8u);
  apb_write(m, offset & ~0x3u, lane_value, strobes);
}
