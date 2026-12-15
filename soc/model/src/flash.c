/// @file flash.c
/// @brief Optional W25Q128 OS-slot model and SPI MMIO command parser.
///
/// @details
/// The model backs the final 1 MiB of the W25Q128 (`0x00f0_0000` through
/// `0x00ff_ffff`) with an optional host file. Only the commands the Roco OS
/// installer uses are implemented: write enable (`0x06`), read status
/// (`0x05`), JEDEC ID (`0x9f`), sector erase (`0x20`), page program (`0x02`),
/// and read data (`0x03`). The JEDEC response advertises the Winbond
/// manufacturer (`0xef`) and the W25Q128 16 MiB capacity code (`0x18`).
/// Erase and program complete instantaneously, so the controller
/// busy bit and status WIP are always clear. WEL follows the command framing:
/// `0x06` sets it, and a program or erase command clears it when chip select
/// is deasserted.
///
/// Programmed bytes follow NOR semantics (`old & new`). A page program wraps
/// inside its 256-byte page, and any command whose 24-bit address is outside
/// the OS slot is ignored. Reads outside the slot return `0xff` rather than
/// leaking another region of the device.
///
/// A missing backing file starts as an erased slot and is not created until a
/// command changes the slot. Saving writes a temporary file and renames it
/// over the backing path, which is an ordinary atomic-replacement strategy,
/// not a claim of production NOR power-loss fidelity. The hardware writes the
/// ROCO header last so an interrupted update leaves the slot invalid.
///
/// @see machine.h
/// @see arch.h
/// @see ../../rtl/periph/roco_spi_flash.sv

/* fileno(), fsync(), and getpid() are POSIX, not strict ISO C11. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "roco_model/machine.h"

/// @name W25Q128 command and parser phases
/// @{
#define FLASH_CMD_WRITE_ENABLE 0x06u  ///< Set the write-enable latch.
#define FLASH_CMD_READ_STATUS 0x05u   ///< Read status register 1.
#define FLASH_CMD_PAGE_PROGRAM 0x02u  ///< Program up to one page.
#define FLASH_CMD_READ_DATA 0x03u     ///< Read bytes from an address.
#define FLASH_CMD_SECTOR_ERASE 0x20u  ///< Erase one 4 KiB sector.
#define FLASH_CMD_JEDEC_ID 0x9Fu      ///< Read manufacturer/device ID.

#define FLASH_PHASE_COMMAND 0u ///< Waiting for the command byte.
#define FLASH_PHASE_ADDRESS 1u ///< Shifting in three address bytes.
#define FLASH_PHASE_DATA 2u    ///< Command data phase.
#define FLASH_PHASE_IGNORE 3u  ///< Unsupported command; ignore until deselect.
/// @}

/// @brief JEDEC manufacturer, memory type, and 16 MiB capacity bytes.
static const uint8_t flash_jedec_id[3] = {0xEFu, 0x40u, 0x18u};

/// @brief Return the lowest asserted byte lane from a register write.
/// @param value Value already shifted into its original byte lanes.
/// @param strobes Active byte strobes.
/// @return Selected byte, or zero when no strobe is active.
static uint8_t flash_strobe_byte(uint32_t value, uint8_t strobes) {
  for (unsigned lane = 0; lane < 4u; lane++) {
    if ((strobes & (uint8_t)(1u << lane)) != 0u) {
      return (uint8_t)(value >> (lane * 8u));
    }
  }
  return 0;
}

/// @brief Clear the command parser for a new chip-select assertion.
/// @param flash Flash state to reset.
static void flash_begin_command(flash_state_t *flash) {
  flash->command = 0u;
  flash->phase = FLASH_PHASE_COMMAND;
  flash->address_bytes = 0u;
  flash->address = 0u;
  flash->read_address = 0u;
  flash->id_index = 0u;
  flash->address_valid = 0;
  flash->program_len = 0u;
}

/// @brief Return the byte at a flash address, or erased data outside the slot.
/// @param flash Flash state to read.
/// @param addr 24-bit flash byte address.
/// @return Slot byte, or `0xff` when @p addr is outside the modelled slot.
static uint8_t flash_read_slot(const flash_state_t *flash, uint32_t addr) {
  if ((flash->slot == NULL) || !roco_addr_in_flash_slot(addr)) {
    return 0xFFu;
  }
  return flash->slot[addr - ROCO_FLASH_SLOT_BASE];
}

/// @brief Return status register 1 with instantaneous operation timing.
/// @param flash Flash state to inspect.
/// @return Status byte; WIP is always clear and WEL reflects the latch.
static uint8_t flash_status(const flash_state_t *flash) {
  return (flash->wel != 0) ? ROCO_FLASH_STATUS_WEL : 0u;
}

/// @brief Erase the 4 KiB sector containing a latched address.
/// @param flash Flash state holding the address.
static void flash_erase_sector(flash_state_t *flash) {
  const uint32_t sector = flash->address & ~(ROCO_FLASH_SECTOR_SIZE - 1u);
  memset(flash->slot + (sector - ROCO_FLASH_SLOT_BASE), 0xFF,
         ROCO_FLASH_SECTOR_SIZE);
  flash->dirty = 1;
}

/// @brief Apply a latched page-program buffer with NOR 1-to-0 semantics.
/// @param flash Flash state holding the page address and data.
static void flash_program_page(flash_state_t *flash) {
  const uint32_t page = flash->address & ~(ROCO_FLASH_PAGE_SIZE - 1u);
  uint8_t *destination = flash->slot + (page - ROCO_FLASH_SLOT_BASE);

  for (unsigned offset = 0u; offset < ROCO_FLASH_PAGE_SIZE; offset++) {
    const uint8_t value = (uint8_t)(destination[offset] &
                                    flash->program_data[offset]);
    if (value != destination[offset]) {
      destination[offset] = value;
      flash->dirty = 1;
    }
  }
}

/// @brief Retire a command when chip select is deasserted.
/// @param flash Flash state to finish.
static void flash_end_command(flash_state_t *flash) {
  if ((flash->command == FLASH_CMD_SECTOR_ERASE) ||
      (flash->command == FLASH_CMD_PAGE_PROGRAM)) {
    if ((flash->address_valid != 0) && (flash->wel != 0)) {
      if (flash->command == FLASH_CMD_SECTOR_ERASE) {
        flash_erase_sector(flash);
      } else if (flash->program_len != 0u) {
        flash_program_page(flash);
      }
    }
    flash->wel = 0;
  }
  flash_begin_command(flash);
}

/// @brief Clock one byte through the SPI command parser.
/// @param flash Flash state to advance.
/// @param tx Byte received from the controller.
/// @return Full-duplex receive byte.
static uint8_t flash_shift(flash_state_t *flash, uint8_t tx) {
  uint8_t rx = 0xFFu;

  switch (flash->phase) {
  case FLASH_PHASE_COMMAND:
    flash->command = tx;
    switch (tx) {
    case FLASH_CMD_WRITE_ENABLE:
      flash->wel = 1;
      flash->phase = FLASH_PHASE_IGNORE;
      break;
    case FLASH_CMD_READ_STATUS:
    case FLASH_CMD_JEDEC_ID:
      flash->phase = FLASH_PHASE_DATA;
      break;
    case FLASH_CMD_READ_DATA:
    case FLASH_CMD_PAGE_PROGRAM:
    case FLASH_CMD_SECTOR_ERASE:
      flash->phase = FLASH_PHASE_ADDRESS;
      flash->address = 0u;
      flash->address_bytes = 0u;
      break;
    default:
      flash->phase = FLASH_PHASE_IGNORE;
      break;
    }
    break;

  case FLASH_PHASE_ADDRESS:
    flash->address = (flash->address << 8u) | (uint32_t)tx;
    flash->address_bytes++;
    if (flash->address_bytes == 3u) {
      flash->address_valid = roco_addr_in_flash_slot(flash->address) ? 1 : 0;
      if (flash->command == FLASH_CMD_READ_DATA) {
        flash->read_address = flash->address;
        flash->phase = FLASH_PHASE_DATA;
      } else if (flash->command == FLASH_CMD_PAGE_PROGRAM) {
        memset(flash->program_data, 0xFF, sizeof(flash->program_data));
        flash->program_len = 0u;
        flash->phase = FLASH_PHASE_DATA;
      } else {
        flash->phase = FLASH_PHASE_IGNORE;
      }
    }
    break;

  case FLASH_PHASE_DATA:
    if (flash->command == FLASH_CMD_READ_DATA) {
      rx = flash_read_slot(flash, flash->read_address);
      flash->read_address++;
    } else if (flash->command == FLASH_CMD_READ_STATUS) {
      rx = flash_status(flash);
    } else if (flash->command == FLASH_CMD_JEDEC_ID) {
      rx = (flash->id_index < sizeof(flash_jedec_id))
               ? flash_jedec_id[flash->id_index]
               : 0x00u;
      flash->id_index++;
    } else if (flash->command == FLASH_CMD_PAGE_PROGRAM) {
      if (flash->address_valid != 0) {
        const unsigned offset =
            (unsigned)(flash->address + flash->program_len) &
            (ROCO_FLASH_PAGE_SIZE - 1u);
        flash->program_data[offset] = tx;
      }
      flash->program_len++;
    }
    break;

  default:
    break;
  }

  return rx;
}

/* Clear the optional flash parser and backing-store state. */
void flash_init(machine_t *m) {
  memset(&m->flash, 0, sizeof(m->flash));
  flash_begin_command(&m->flash);
}

/* Save a changed slot and release the flash backing store. */
void flash_free(machine_t *m) {
  if ((m->flash.dirty != 0) && (machine_save_flash(m) != 0)) {
    (void)fprintf(stderr, "roco-model: cannot save flash backing %s\n",
                  (m->flash.path != NULL) ? m->flash.path : "(null)");
  }
  free(m->flash.slot);
  free(m->flash.path);
  memset(&m->flash, 0, sizeof(m->flash));
  flash_begin_command(&m->flash);
}

/* Attach a host file as the 1 MiB flash OS-slot backing store. */
int machine_load_flash(machine_t *m, const char *path) {
  if ((m == NULL) || (path == NULL)) {
    return -1;
  }

  uint8_t *slot = (uint8_t *)malloc((size_t)ROCO_FLASH_SLOT_SIZE);
  if (slot == NULL) {
    return -1;
  }
  memset(slot, 0xFF, (size_t)ROCO_FLASH_SLOT_SIZE);

  FILE *image = fopen(path, "rb");
  if (image != NULL) {
    int result = -1;
    if (fseek(image, 0, SEEK_END) == 0) {
      const long length = ftell(image);
      if ((length >= 0) && ((uint64_t)length <= ROCO_FLASH_SLOT_SIZE) &&
          (fseek(image, 0, SEEK_SET) == 0)) {
        if ((length == 0) ||
            (fread(slot, 1, (size_t)length, image) == (size_t)length)) {
          result = 0;
        }
      }
    }
    (void)fclose(image);
    if (result != 0) {
      free(slot);
      return -1;
    }
  } else if (errno != ENOENT) {
    free(slot);
    return -1;
  }

  char *copy = (char *)malloc(strlen(path) + 1u);
  if (copy == NULL) {
    free(slot);
    return -1;
  }
  (void)strcpy(copy, path);

  free(m->flash.slot);
  free(m->flash.path);
  m->flash.slot = slot;
  m->flash.path = copy;
  m->flash.present = 1;
  m->flash.dirty = 0;
  m->flash.cs = 0;
  m->flash.wel = 0;
  m->flash.rx = 0u;
  flash_begin_command(&m->flash);
  return 0;
}

/* Save the flash slot to its backing file if it has changed. */
int machine_save_flash(machine_t *m) {
  if ((m == NULL) || (m->flash.present == 0)) {
    return 0;
  }
  if ((m->flash.dirty == 0) || (m->flash.slot == NULL) ||
      (m->flash.path == NULL)) {
    return (m->flash.dirty == 0) ? 0 : -1;
  }

  const size_t path_length = strlen(m->flash.path);
  char *temporary = (char *)malloc(path_length + 32u);
  if (temporary == NULL) {
    return -1;
  }
  (void)snprintf(temporary, path_length + 32u, "%s.tmp.%ld", m->flash.path,
                 (long)getpid());

  int ok = 0;
  FILE *output = fopen(temporary, "wb");
  if (output != NULL) {
    if (fwrite(m->flash.slot, 1, (size_t)ROCO_FLASH_SLOT_SIZE, output) ==
        (size_t)ROCO_FLASH_SLOT_SIZE) {
      ok = 1;
    }
    if ((ok != 0) && (fflush(output) != 0)) {
      ok = 0;
    }
    if ((ok != 0) && (fsync(fileno(output)) != 0)) {
      ok = 0;
    }
    if (fclose(output) != 0) {
      ok = 0;
    }
  }

  if ((ok != 0) && (rename(temporary, m->flash.path) != 0)) {
    ok = 0;
  }
  if (ok == 0) {
    (void)remove(temporary);
  } else {
    m->flash.dirty = 0;
  }
  free(temporary);
  return (ok != 0) ? 0 : -1;
}

/// @brief Decode a little-endian 32-bit word from a byte pointer.
/// @param bytes Source bytes.
/// @return Decoded value.
static uint32_t flash_le32(const uint8_t *bytes) {
  return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8u) |
         ((uint32_t)bytes[2] << 16u) | ((uint32_t)bytes[3] << 24u);
}

/// @brief Compute the zlib-compatible CRC-32 of a byte span.
/// @param data First byte.
/// @param length Byte count.
/// @return Final CRC after the standard initial and final XOR.
static uint32_t flash_crc32(const uint8_t *data, uint32_t length) {
  uint32_t crc = 0xFFFFFFFFu;
  for (uint32_t index = 0u; index < length; index++) {
    crc ^= (uint32_t)data[index];
    for (unsigned bit = 0u; bit < 8u; bit++) {
      if ((crc & 1u) != 0u) {
        crc = (crc >> 1u) ^ 0xEDB88320u;
      } else {
        crc = crc >> 1u;
      }
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

/* Cold-boot from a validated ROCO packet in flash slot offset zero. */
int machine_boot_flash(machine_t *m) {
  if ((m == NULL) || (m->flash.present == 0) || (m->flash.slot == NULL) ||
      (m->ram == NULL)) {
    return -1;
  }

  const uint8_t *header = m->flash.slot;
  if ((header[0] != 'R') || (header[1] != 'O') || (header[2] != 'C') ||
      (header[3] != 'O')) {
    return -1;
  }

  const uint32_t base = flash_le32(header + 4u);
  const uint32_t length = flash_le32(header + 8u);
  const uint32_t expected = flash_le32(header + 12u);
  if ((base != ROCO_SDRAM_BASE) || (length == 0u) ||
      (length > ROCO_FLASH_MAX_PAYLOAD) ||
      ((uint64_t)ROCO_FLASH_HEADER_BYTES + (uint64_t)length >
       (uint64_t)ROCO_FLASH_SLOT_SIZE) ||
      ((uint64_t)length >
       ((uint64_t)ROCO_SDRAM_SIZE - (uint64_t)(base - ROCO_SDRAM_BASE)))) {
    return -1;
  }

  const uint8_t *payload = m->flash.slot + ROCO_FLASH_HEADER_BYTES;
  if (flash_crc32(payload, length) != expected) {
    return -1;
  }

  memcpy(m->ram + (base - ROCO_SDRAM_BASE), payload, (size_t)length);
  machine_set_image(m, base);
  return 0;
}

/* Read an SPI flash controller register word. */
uint32_t flash_read(machine_t *m, uint32_t offset) {
  if ((m == NULL) || (m->flash.present == 0)) {
    return 0;
  }
  switch (offset) {
  case ROCO_APB_FLASH_CAP:
    return ROCO_FLASH_CAP_MAGIC;
  case ROCO_APB_FLASH_CS:
    return (m->flash.cs != 0) ? ROCO_FLASH_CS_SELECTED : 0u;
  case ROCO_APB_FLASH_DATA:
    return (uint32_t)m->flash.rx;
  default:
    return 0;
  }
}

/* Write an SPI flash controller register word. */
void flash_write(machine_t *m, uint32_t offset, uint32_t value,
                 uint8_t strobes) {
  if ((m == NULL) || (m->flash.present == 0) || (strobes == 0u)) {
    return;
  }

  switch (offset) {
  case ROCO_APB_FLASH_CS: {
    const int selected =
        ((flash_strobe_byte(value, strobes) & ROCO_FLASH_CS_SELECTED) != 0)
            ? 1
            : 0;
    if ((selected != 0) && (m->flash.cs == 0)) {
      flash_begin_command(&m->flash);
    } else if ((selected == 0) && (m->flash.cs != 0)) {
      m->flash.cs = 0;
      flash_end_command(&m->flash);
      return;
    }
    m->flash.cs = selected;
    break;
  }
  case ROCO_APB_FLASH_DATA:
    if (m->flash.cs != 0) {
      m->flash.rx = flash_shift(&m->flash, flash_strobe_byte(value, strobes));
    }
    break;
  default:
    break;
  }
}
