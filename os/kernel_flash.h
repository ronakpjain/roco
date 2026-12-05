#ifndef KERNEL_FLASH_H
#define KERNEL_FLASH_H

/** @file
 * @brief W25Q128 SPI NOR installer for the reserved kernel-update slot.
 * @defgroup kernel_flash Kernel flash installation
 *
 * The boot packet staged in SDRAM can also be installed into the final
 * 1 MiB of the 16 MiB W25Q128.  That slot starts at `0x00f00000` and ends
 * at `0x01000000`; the FPGA configuration region below it is never
 * addressed.  The slot holds a normal ROCO packet:
 *
 *     "ROCO" | base (LE32) | length (LE32) | crc32(payload) (LE32) | payload
 *
 * The caller validates the ROCO header, payload CRC, and packet file
 * before calling `flash_install_packet()`.  The install itself rechecks
 * the payload bound, requires a 16 MiB Winbond JEDEC ID so the fixed slot
 * address cannot alias into the FPGA image on a smaller part, and writes
 * the header only after the payload has been programmed and read back.
 * An interrupted update leaves the slot invalid and the UART boot path
 * usable.
 *
 * The SPI byte engine is shared with the cold-boot reader and has no
 * transaction lock here; callers must serialize installs.
 *
 * @{
 */

/// First byte of the reserved kernel-update slot (final 1 MiB of flash).
#define FLASH_SLOT_BASE 0x00f00000u
/// Size of the reserved slot in bytes.
#define FLASH_SLOT_BYTES 0x00100000u
/// W25Q128 sector size; the smallest unit that can be erased.
#define FLASH_SECTOR_BYTES 4096u
/// W25Q128 page size; page programs must not cross this boundary.
#define FLASH_PAGE_BYTES 256u
/// Size of the ROCO packet header that precedes the payload in the slot.
#define FLASH_PACKET_HEADER_BYTES 16u
/// Largest payload accepted by this installer (half of the reserved slot).
#define FLASH_MAX_PAYLOAD 0x00080000u

/* SPI NOR control interface (`roco_spi_flash.sv`):
 *
 *   0x80000200  RO  capability, returns FLASH_CAP_MAGIC when present
 *   0x80000204  RW  bit 0 selects /CS (1 asserted, 0 deasserted);
 *                   bit 1 reads busy while a byte transfer is in flight
 *   0x80000208  RW  write bits 7:0 to start one full-duplex byte transfer
 *                   (bit 7 first); read the byte received by that transfer
 *
 * The controller does not perform flash erase or program timing itself;
 * those are ordinary W25Q commands and the driver polls the status
 * register for WIP.  The busy bit covers only the SPI byte transfer.  A
 * CS or data write may be held at the APB port until the engine is idle,
 * so the driver always polls busy before issuing one.
 */
#ifndef FLASH_MMIO_BASE
#define FLASH_MMIO_BASE 0x80000200u
#endif
/// Offset of the capability register from `FLASH_MMIO_BASE`.
#define FLASH_MMIO_CAP 0x00u
/// Offset of the chip-select and busy register from `FLASH_MMIO_BASE`.
#define FLASH_MMIO_CS 0x04u
/// Offset of the data byte register from `FLASH_MMIO_BASE`.
#define FLASH_MMIO_DATA 0x08u
/// Value read from the capability register when the controller is present.
#define FLASH_CAP_MAGIC 0x52464c31u
/// Chip-select register bit that asserts /CS.
#define FLASH_CS_SELECTED 0x1u
/// Chip-select register bit that reports a byte transfer in flight.
#define FLASH_CS_BUSY 0x2u

/// No compatible SPI controller or flash device responded.
#define FLASH_ENODEV (-1)
/// Null, empty, or out-of-range install arguments.
#define FLASH_EINVAL (-2)
/// SPI transfer, erase, or program command failed or timed out.
#define FLASH_EIO (-3)
/// Readback did not match the bytes that were programmed.
#define FLASH_EVERIFY (-4)

/** @brief Install a validated ROCO packet into the reserved flash slot.
 *
 * The payload is written at `FLASH_SLOT_BASE + 16` and verified before the
 * 16-byte ROCO header is written at `FLASH_SLOT_BASE`.  Sector 0 is erased
 * first so the old header cannot remain valid while payload programming is
 * incomplete.  Every erase and program address is range-checked against the
 * reserved slot, and the installer requires the 16 MiB W25Q128 JEDEC ID
 * before the first erase so a smaller part cannot alias the slot address.
 *
 * @param header 16-byte ROCO packet header already validated by the caller.
 * @param payload Validated payload bytes.
 * @param length Payload byte count, excluding the header.  Must be in
 *               `1..FLASH_MAX_PAYLOAD`.
 * @return 0 on success, or a negative `FLASH_E*` value.
 */
int flash_install_packet(const unsigned char *header,
                         const unsigned char *payload, unsigned length);

/** @} */

#endif
