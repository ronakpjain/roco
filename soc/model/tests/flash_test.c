/// @file flash_test.c
/// @brief Directed direct-API test for the optional SPI NOR OS-slot model.
///
/// @details
/// Exercises the controller registers, command framing, NOR programming,
/// sector erase, slot-bounds rejection, backing-file save/reload, and the
/// validated ROCO cold-boot path. It deliberately avoids the instruction
/// interpreter so it can check the storage interface independently of any
/// fixture image.
///
/// @see machine.h
/// @see flash.c

/* getpid(), unlink(), and stat() are POSIX, not strict ISO C11. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "roco_model/machine.h"

static unsigned failures;

#define CHECK(condition)                                                     \
  do {                                                                       \
    if (!(condition)) {                                                      \
      (void)fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,          \
                    #condition);                                             \
      failures++;                                                            \
    }                                                                        \
  } while (0)

/// @brief Encode a little-endian 32-bit word.
/// @param bytes Destination bytes.
/// @param value Value to encode.
static void test_put32(uint8_t *bytes, uint32_t value) {
  bytes[0] = (uint8_t)value;
  bytes[1] = (uint8_t)(value >> 8u);
  bytes[2] = (uint8_t)(value >> 16u);
  bytes[3] = (uint8_t)(value >> 24u);
}

/// @brief Compute the zlib-compatible CRC-32 of a byte span.
/// @param data First byte.
/// @param length Byte count.
/// @return Final CRC after the standard initial and final XOR.
static uint32_t test_crc32(const uint8_t *data, uint32_t length) {
  uint32_t crc = 0xFFFFFFFFu;
  for (uint32_t index = 0u; index < length; index++) {
    crc ^= (uint32_t)data[index];
    for (unsigned bit = 0u; bit < 8u; bit++) {
      crc = ((crc & 1u) != 0u) ? ((crc >> 1u) ^ 0xEDB88320u) : (crc >> 1u);
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

/// @brief Read a flash controller register.
/// @param machine Machine owning the device.
/// @param offset Controller register offset.
/// @return Register word.
static uint32_t flash_reg_read(machine_t *machine, uint32_t offset) {
  return bus_read(machine, ROCO_APB_BASE + offset, 4u);
}

/// @brief Write a flash controller register.
/// @param machine Machine owning the device.
/// @param offset Controller register offset.
/// @param value Register word.
static void flash_reg_write(machine_t *machine, uint32_t offset,
                            uint32_t value) {
  bus_write(machine, ROCO_APB_BASE + offset, 4u, value);
}

/// @brief Assert or deassert flash chip select.
/// @param machine Machine owning the device.
/// @param selected Nonzero to select.
static void flash_select(machine_t *machine, int selected) {
  flash_reg_write(machine, ROCO_APB_FLASH_CS, selected ? 1u : 0u);
}

/// @brief Clock one byte into the parser without reading the response.
/// @param machine Machine owning the device.
/// @param byte Byte to transmit.
static void flash_send(machine_t *machine, uint8_t byte) {
  flash_reg_write(machine, ROCO_APB_FLASH_DATA, (uint32_t)byte);
}

/// @brief Clock one dummy byte and return the receive byte.
/// @param machine Machine owning the device.
/// @return Byte shifted out by the flash.
static uint8_t flash_receive(machine_t *machine) {
  flash_send(machine, 0u);
  return (uint8_t)flash_reg_read(machine, ROCO_APB_FLASH_DATA);
}

/// @brief Send the three address bytes for a command.
/// @param machine Machine owning the device.
/// @param address 24-bit flash address.
static void flash_send_address(machine_t *machine, uint32_t address) {
  flash_send(machine, (uint8_t)(address >> 16u));
  flash_send(machine, (uint8_t)(address >> 8u));
  flash_send(machine, (uint8_t)address);
}

/// @brief Issue write enable and verify WEL.
/// @param machine Machine owning the device.
static void flash_write_enable(machine_t *machine) {
  flash_select(machine, 1);
  flash_send(machine, 0x06u);
  flash_select(machine, 0);

  flash_select(machine, 1);
  flash_send(machine, 0x05u);
  const uint8_t status = flash_receive(machine);
  flash_select(machine, 0);
  CHECK((status & ROCO_FLASH_STATUS_WEL) != 0u);
  CHECK((status & ROCO_FLASH_STATUS_WIP) == 0u);
}

/// @brief Erase one sector without checking write-enable.
/// @param machine Machine owning the device.
/// @param address Sector address.
static void flash_erase(machine_t *machine, uint32_t address) {
  flash_select(machine, 1);
  flash_send(machine, 0x20u);
  flash_send_address(machine, address);
  flash_select(machine, 0);
}

/// @brief Program bytes without crossing a caller-managed page split.
/// @param machine Machine owning the device.
/// @param address First flash address.
/// @param data Source bytes.
/// @param length Byte count.
static void flash_program(machine_t *machine, uint32_t address,
                          const uint8_t *data, unsigned length) {
  flash_select(machine, 1);
  flash_send(machine, 0x02u);
  flash_send_address(machine, address);
  for (unsigned index = 0u; index < length; index++) {
    flash_send(machine, data[index]);
  }
  flash_select(machine, 0);
}

/// @brief Read bytes from flash in one chip-select window.
/// @param machine Machine owning the device.
/// @param address First flash address.
/// @param data Destination bytes.
/// @param length Byte count.
static void flash_read_bytes(machine_t *machine, uint32_t address, uint8_t *data,
                       unsigned length) {
  flash_select(machine, 1);
  flash_send(machine, 0x03u);
  flash_send_address(machine, address);
  for (unsigned index = 0u; index < length; index++) {
    data[index] = flash_receive(machine);
  }
  flash_select(machine, 0);
}

/// @brief Build a valid ROCO packet at the start of the slot.
/// @param machine Machine whose slot receives the packet.
/// @param payload Payload bytes.
/// @param length Payload length.
static void flash_build_packet(machine_t *machine, const uint8_t *payload,
                               uint32_t length) {
  uint8_t *slot = machine->flash.slot;
  memset(slot, 0xFF, ROCO_FLASH_SLOT_SIZE);
  memcpy(slot, "ROCO", 4u);
  test_put32(slot + 4u, ROCO_SDRAM_BASE);
  test_put32(slot + 8u, length);
  test_put32(slot + 12u, test_crc32(payload, length));
  memcpy(slot + ROCO_FLASH_HEADER_BYTES, payload, length);
}

/// @brief Build a unique temporary path that does not exist yet.
/// @param path Destination buffer.
/// @param size Buffer size.
/// @param tag Short file-name tag.
static void make_temp_path(char *path, size_t size, const char *tag) {
  const char *directory = getenv("TMPDIR");
  if (directory == NULL) {
    directory = "/tmp";
  }
  (void)snprintf(path, size, "%s/roco-flash-%s.%ld", directory, tag,
                 (long)getpid());
  (void)unlink(path);
}

/// @brief Exercise controller registers, commands, and bounds checks.
/// @param path Backing path used for the save/reload check.
static void test_mmio_and_backing(const char *path) {
  machine_t machine;
  machine_init(&machine);

  CHECK(machine.flash.present == 0);
  CHECK(flash_reg_read(&machine, ROCO_APB_FLASH_CAP) == 0u);
  CHECK(flash_reg_read(&machine, ROCO_APB_FLASH_CS) == 0u);

  CHECK(machine_load_flash(&machine, path) == 0);
  CHECK(machine.flash.present != 0);
  CHECK(machine.flash.slot[0] == 0xFFu);
  CHECK(flash_reg_read(&machine, ROCO_APB_FLASH_CAP) ==
        ROCO_FLASH_CAP_MAGIC);
  CHECK(machine_boot_flash(&machine) != 0);

  flash_select(&machine, 1);
  CHECK((flash_reg_read(&machine, ROCO_APB_FLASH_CS) &
         (ROCO_FLASH_CS_SELECTED | ROCO_FLASH_CS_BUSY)) ==
        ROCO_FLASH_CS_SELECTED);
  flash_select(&machine, 0);

  flash_select(&machine, 1);
  flash_send(&machine, 0x05u);
  CHECK(flash_receive(&machine) == 0u);
  flash_select(&machine, 0);

  flash_select(&machine, 1);
  flash_send(&machine, 0x9Fu);
  CHECK(flash_receive(&machine) == 0xEFu);
  CHECK(flash_receive(&machine) == 0x40u);
  CHECK(flash_receive(&machine) == 0x18u);
  flash_select(&machine, 0);

  flash_write_enable(&machine);

  machine.flash.slot[0] = 0xAAu;
  machine.flash.slot[0x1000] = 0x55u;
  machine.flash.dirty = 1;
  flash_write_enable(&machine);
  flash_erase(&machine, ROCO_FLASH_SLOT_BASE);
  CHECK(machine.flash.slot[0] == 0xFFu);
  CHECK(machine.flash.slot[0x1000] == 0x55u);
  flash_write_enable(&machine);
  flash_erase(&machine, ROCO_FLASH_SLOT_BASE + ROCO_FLASH_SECTOR_SIZE);
  CHECK(machine.flash.slot[0x1000] == 0xFFu);

  flash_write_enable(&machine);
  flash_erase(&machine, ROCO_FLASH_SLOT_BASE);
  const uint8_t wrap[4] = {0x11u, 0x22u, 0x33u, 0x44u};
  flash_write_enable(&machine);
  flash_program(&machine, ROCO_FLASH_SLOT_BASE + 0xFEu, wrap, 4u);
  CHECK(machine.flash.slot[0xFEu] == 0x11u);
  CHECK(machine.flash.slot[0xFFu] == 0x22u);
  CHECK(machine.flash.slot[0x00u] == 0x33u);
  CHECK(machine.flash.slot[0x01u] == 0x44u);

  const uint8_t clear_one[1] = {0x0Fu};
  flash_write_enable(&machine);
  flash_program(&machine, ROCO_FLASH_SLOT_BASE, clear_one, 1u);
  CHECK(machine.flash.slot[0x00u] == 0x03u);
  const uint8_t clear_two[1] = {0xF0u};
  flash_write_enable(&machine);
  flash_program(&machine, ROCO_FLASH_SLOT_BASE, clear_two, 1u);
  CHECK(machine.flash.slot[0x00u] == 0x00u);

  /* Without write enable the command must not change the slot. */
  const uint8_t ignored[1] = {0xFFu};
  flash_program(&machine, ROCO_FLASH_SLOT_BASE + 1u, ignored, 1u);
  CHECK(machine.flash.slot[0x01u] == 0x44u);

  uint8_t readback[3] = {0u, 0u, 0u};
  flash_read_bytes(&machine, ROCO_FLASH_SLOT_BASE + 0xFEu, readback, 3u);
  CHECK(readback[0] == 0x11u);
  CHECK(readback[1] == 0x22u);
  CHECK(readback[2] == 0xFFu);

  uint8_t outside = 0u;
  flash_read_bytes(&machine, ROCO_FLASH_SLOT_BASE - 1u, &outside, 1u);
  CHECK(outside == 0xFFu);
  flash_read_bytes(&machine, ROCO_FLASH_SLOT_END, &outside, 1u);
  CHECK(outside == 0xFFu);

  const uint8_t guard = machine.flash.slot[0];
  flash_write_enable(&machine);
  flash_erase(&machine, ROCO_FLASH_SLOT_BASE - ROCO_FLASH_SECTOR_SIZE);
  CHECK(machine.flash.slot[0] == guard);
  const uint8_t rejected[2] = {0xFFu, 0xFFu};
  flash_write_enable(&machine);
  flash_program(&machine, ROCO_FLASH_SLOT_BASE - 2u, rejected, 2u);
  CHECK(machine.flash.slot[0] == guard);
  flash_write_enable(&machine);
  flash_erase(&machine, ROCO_FLASH_SLOT_END);
  CHECK(machine.flash.slot[0] == guard);

  CHECK(machine_save_flash(&machine) == 0);
  struct stat info;
  CHECK(stat(path, &info) == 0);
  CHECK(info.st_size == (off_t)ROCO_FLASH_SLOT_SIZE);

  uint8_t saved[4] = {0u, 0u, 0u, 0u};
  flash_read_bytes(&machine, ROCO_FLASH_SLOT_BASE + 0xFEu, saved, 4u);
  const uint8_t expected[4] = {0x11u, 0x22u, 0xFFu, 0xFFu};
  CHECK(memcmp(saved, expected, sizeof(saved)) == 0);

  machine_free(&machine);

  machine_init(&machine);
  CHECK(machine_load_flash(&machine, path) == 0);
  CHECK(machine.flash.slot[0xFEu] == 0x11u);
  CHECK(machine.flash.slot[0xFFu] == 0x22u);
  CHECK(machine.flash.slot[0x00u] == 0x00u);
  CHECK(machine.flash.slot[0x01u] == 0x44u);
  machine_free(&machine);
}

/// @brief Exercise validated cold boot and warm-boot retention.
static void test_cold_boot(void) {
  uint8_t payload[96];
  for (unsigned index = 0u; index < sizeof(payload); index++) {
    payload[index] = (uint8_t)(0x40u + index);
  }

  char path[512];
  make_temp_path(path, sizeof(path), "boot");

  machine_t machine;
  machine_init(&machine);
  CHECK(machine_load_flash(&machine, path) == 0);
  flash_build_packet(&machine, payload, sizeof(payload));
  CHECK(machine_boot_flash(&machine) == 0);
  CHECK(machine.boot.base == ROCO_SDRAM_BASE);
  CHECK(machine.boot.status == 1u);
  CHECK(machine.harts[0].pc == ROCO_SDRAM_BASE);
  CHECK(machine.harts[1].halted != 0);
  CHECK(memcmp(machine.ram, payload, sizeof(payload)) == 0);

  uint8_t *const slot = machine.flash.slot;
  machine.boot.warm_entry = ROCO_SDRAM_BASE + 0x1000u;
  machine_warm_restart(&machine);
  CHECK(machine.flash.present != 0);
  CHECK(machine.flash.slot == slot);
  CHECK(machine.flash.slot[0] == 'R');

  flash_build_packet(&machine, payload, sizeof(payload));
  machine.flash.slot[15] ^= 0x01u;
  CHECK(machine_boot_flash(&machine) != 0);

  flash_build_packet(&machine, payload, sizeof(payload));
  test_put32(machine.flash.slot + 4u, ROCO_SDRAM_BASE + 0x1000u);
  CHECK(machine_boot_flash(&machine) != 0);

  flash_build_packet(&machine, payload, sizeof(payload));
  test_put32(machine.flash.slot + 8u, ROCO_FLASH_MAX_PAYLOAD + 1u);
  CHECK(machine_boot_flash(&machine) != 0);

  flash_build_packet(&machine, payload, sizeof(payload));
  test_put32(machine.flash.slot + 8u, 0u);
  CHECK(machine_boot_flash(&machine) != 0);

  machine_free(&machine);
  (void)unlink(path);
}

/// @brief Accept a short packet file and erase the omitted tail.
static void test_short_file(void) {
  uint8_t payload[32];
  for (unsigned index = 0u; index < sizeof(payload); index++) {
    payload[index] = (uint8_t)(0xC0u + index);
  }

  char path[512];
  make_temp_path(path, sizeof(path), "short");
  uint8_t packet[ROCO_FLASH_HEADER_BYTES + sizeof(payload)];
  memcpy(packet, "ROCO", 4u);
  test_put32(packet + 4u, ROCO_SDRAM_BASE);
  test_put32(packet + 8u, sizeof(payload));
  test_put32(packet + 12u, test_crc32(payload, sizeof(payload)));
  memcpy(packet + ROCO_FLASH_HEADER_BYTES, payload, sizeof(payload));

  FILE *file = fopen(path, "wb");
  CHECK(file != NULL);
  if (file != NULL) {
    CHECK(fwrite(packet, 1, sizeof(packet), file) == sizeof(packet));
    CHECK(fclose(file) == 0);
  }

  machine_t machine;
  machine_init(&machine);
  CHECK(machine_load_flash(&machine, path) == 0);
  CHECK(machine.flash.slot[ROCO_FLASH_SLOT_SIZE - 1u] == 0xFFu);
  CHECK(machine_boot_flash(&machine) == 0);
  CHECK(memcmp(machine.ram, payload, sizeof(payload)) == 0);
  machine_free(&machine);
  (void)unlink(path);
}

/// @brief Reject a backing file larger than the modelled slot.
static void test_oversized_file(void) {
  char path[512];
  make_temp_path(path, sizeof(path), "large");

  FILE *file = fopen(path, "wb");
  CHECK(file != NULL);
  if (file != NULL) {
    CHECK(fseek(file, (long)ROCO_FLASH_SLOT_SIZE, SEEK_SET) == 0);
    CHECK(fputc(0, file) != EOF);
    CHECK(fclose(file) == 0);
  }

  machine_t machine;
  machine_init(&machine);
  CHECK(machine_load_flash(&machine, path) != 0);
  CHECK(machine.flash.present == 0);
  machine_free(&machine);
  (void)unlink(path);
}

int main(void) {
  char path[512];
  make_temp_path(path, sizeof(path), "mmio");
  test_mmio_and_backing(path);
  (void)unlink(path);
  test_cold_boot();
  test_short_file();
  test_oversized_file();

  if (failures != 0u) {
    (void)fprintf(stderr, "flash_test: %u failure(s)\n", failures);
    return 1;
  }
  (void)fprintf(stderr, "flash_test: PASS\n");
  return 0;
}
