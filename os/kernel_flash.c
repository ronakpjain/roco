/** @file
 * @brief W25Q128 SPI NOR installation into the reserved kernel slot.
 * @ingroup kernel_flash
 *
 * The driver sends 24-bit-address SPI NOR commands through the byte
 * controller in `kernel_flash.h` and polls the device status register
 * for erase and program completion.
 */

#include "kernel_flash.h"

/* Production builds access the peripheral through volatile word loads and
 * stores.  A host test may define these two macros before including this
 * file to substitute a register-bank model. */
#ifndef FLASH_REG_READ
#define FLASH_REG_READ(offset) \
    (*(volatile unsigned *)(FLASH_MMIO_BASE + (offset)))
#endif
#ifndef FLASH_REG_WRITE
#define FLASH_REG_WRITE(offset, value) \
    (*(volatile unsigned *)(FLASH_MMIO_BASE + (offset)) = (value))
#endif

/* roco_cc's preprocessor evaluates only simple comparisons reliably, so
 * the full header-plus-payload range check is done at run time below. */
#if FLASH_MAX_PAYLOAD > FLASH_SLOT_BYTES
#error "flash update payload does not fit the reserved slot"
#endif
#if FLASH_PAGE_BYTES != 256
#error "W25Q128 page program size must be 256 bytes"
#endif
#if FLASH_SECTOR_BYTES != 4096
#error "W25Q128 sector erase size must be 4096 bytes"
#endif

/// Read status register 1.
#define FLASH_CMD_READ_STATUS 0x05u
/// Set the write-enable latch.
#define FLASH_CMD_WRITE_ENABLE 0x06u
/// Program one to 256 bytes inside a single page.
#define FLASH_CMD_PAGE_PROGRAM 0x02u
/// Read bytes starting at a 24-bit address.
#define FLASH_CMD_READ_DATA 0x03u
/// Erase one 4 KiB sector.
#define FLASH_CMD_SECTOR_ERASE 0x20u
/// Read the JEDEC manufacturer, type, and capacity bytes.
#define FLASH_CMD_JEDEC_ID 0x9fu

/// Winbond manufacturer ID.
#define FLASH_JEDEC_MANUFACTURER 0xefu
/// W25Q128 capacity code: 2^24 bytes (16 MiB).
#define FLASH_JEDEC_CAPACITY_16M 0x18u

/// Status register 1: erase or program in progress.
#define FLASH_STATUS_WIP 0x01u
/// Status register 1: write-enable latch is set.
#define FLASH_STATUS_WEL 0x02u

/// Bound on polling the controller busy bit for one byte transfer.
#ifndef FLASH_BUSY_POLLS
#define FLASH_BUSY_POLLS 100000u
#endif
/// Bound on waiting for the flash write-enable latch.
#ifndef FLASH_WEL_POLLS
#define FLASH_WEL_POLLS 1000u
#endif
/// Bound on waiting for an erase or program to finish.  W25Q128 4 KiB
/// sector erase is specified at 400 ms maximum; this is deliberately
/// generous but still finite.
#ifndef FLASH_WIP_POLLS
#define FLASH_WIP_POLLS 2000000u
#endif
/// Busy polls attempted while aborting a failed transaction.
#ifndef FLASH_CANCEL_POLLS
#define FLASH_CANCEL_POLLS 1000u
#endif

/// @brief Return 1 when `[addr, addr + len)` is inside the reserved slot.
///
/// The check rejects overflow as well as addresses below the slot, so no
/// erase or program command can reach the FPGA configuration region.
///
/// @param addr First flash address.
/// @param len Byte count.
/// @return 1 when the whole range is in the slot, otherwise 0.
static int flash_range_ok(unsigned addr, unsigned len)
{
    unsigned end;

    if (len == 0)
        return 0;
    if (addr < FLASH_SLOT_BASE)
        return 0;
    end = addr + len;
    if (end < addr)
        return 0;
    if (end > FLASH_SLOT_BASE + FLASH_SLOT_BYTES)
        return 0;
    return 1;
}

/// @brief Wait until the controller reports no byte transfer in flight.
///
/// @return 0 when idle, or -1 after a bounded number of polls.
static int flash_wait_busy(void)
{
    unsigned i;

    for (i = 0; i < FLASH_BUSY_POLLS; ++i) {
        if ((FLASH_REG_READ(FLASH_MMIO_CS) & FLASH_CS_BUSY) == 0)
            return 0;
    }
    return -1;
}

/// @brief Deassert /CS when the controller is idle.
///
/// A write to the CS register stalls on the APB port while the byte engine
/// is busy, so a stuck busy bit must not turn error handling into an
/// unbounded bus wait.  When busy cannot be cleared, leave the controller
/// alone; the next probe fails without issuing further transactions.
static void flash_cancel(void)
{
    unsigned i;

    for (i = 0; i < FLASH_CANCEL_POLLS; ++i) {
        if ((FLASH_REG_READ(FLASH_MMIO_CS) & FLASH_CS_BUSY) == 0)
            break;
    }
    if (i == FLASH_CANCEL_POLLS)
        return;
    FLASH_REG_WRITE(FLASH_MMIO_CS, 0);
    for (i = 0; i < FLASH_CANCEL_POLLS; ++i) {
        if ((FLASH_REG_READ(FLASH_MMIO_CS) & FLASH_CS_BUSY) == 0)
            return;
    }
}

/// @brief Wait for an idle controller and assert /CS.
///
/// @return 0 on success, or -1 when the controller stays busy.
static int flash_begin(void)
{
    if (flash_wait_busy() != 0) {
        flash_cancel();
        return -1;
    }
    FLASH_REG_WRITE(FLASH_MMIO_CS, FLASH_CS_SELECTED);
    if (flash_wait_busy() != 0) {
        flash_cancel();
        return -1;
    }
    return 0;
}

/// @brief Wait for the last byte and deassert /CS.
///
/// Deasserting /CS commits a write-enable, erase, or program command.
///
/// @return 0 on success, or -1 when the controller stays busy.
static int flash_end(void)
{
    if (flash_wait_busy() != 0) {
        flash_cancel();
        return -1;
    }
    FLASH_REG_WRITE(FLASH_MMIO_CS, 0);
    if (flash_wait_busy() != 0) {
        flash_cancel();
        return -1;
    }
    return 0;
}

/// @brief Clock one byte in and out of the flash.
///
/// The write starts the transfer; the read returns the byte shifted in
/// during the same eight clocks.
///
/// @param out Byte to transmit.
/// @param in Optional destination for the received byte.
/// @return 0 on success, or -1 on a controller timeout.
static int flash_xfer_byte(unsigned char out, unsigned char *in)
{
    if (flash_wait_busy() != 0) {
        flash_cancel();
        return -1;
    }
    FLASH_REG_WRITE(FLASH_MMIO_DATA, (unsigned)out);
    if (flash_wait_busy() != 0) {
        flash_cancel();
        return -1;
    }
    if (in != 0)
        *in = (unsigned char)FLASH_REG_READ(FLASH_MMIO_DATA);
    return 0;
}

/// @brief Send a 24-bit flash address, most significant byte first.
///
/// @param addr Flash byte address.
/// @return 0 on success, or -1 on a transfer timeout.
static int flash_send_address(unsigned addr)
{
    if ((addr & 0xff000000u) != 0)
        return -1;
    if (flash_xfer_byte((unsigned char)(addr >> 16), 0) != 0)
        return -1;
    if (flash_xfer_byte((unsigned char)(addr >> 8), 0) != 0)
        return -1;
    if (flash_xfer_byte((unsigned char)addr, 0) != 0)
        return -1;
    return 0;
}

/// @brief Read status register 1 from the flash.
///
/// Treat an all-ones status as an unresponsive device.
///
/// @param status Receives the status byte.
/// @return 0 on success, or -1 on timeout or no response.
static int flash_read_status(unsigned char *status)
{
    unsigned char value;

    if (flash_begin() != 0)
        return -1;
    if (flash_xfer_byte(FLASH_CMD_READ_STATUS, 0) != 0 ||
        flash_xfer_byte(0, &value) != 0) {
        flash_cancel();
        return -1;
    }
    if (flash_end() != 0)
        return -1;
    if (value == 0xffu)
        return -1;
    *status = value;
    return 0;
}

/// @brief Poll status register 1 until WIP clears.
///
/// @param limit Maximum number of status reads.
/// @return 0 when idle, or -1 after the limit or on a transfer error.
static int flash_wait_wip(unsigned limit)
{
    unsigned i;
    unsigned char status;

    for (i = 0; i < limit; ++i) {
        if (flash_read_status(&status) != 0)
            return -1;
        if ((status & FLASH_STATUS_WIP) == 0)
            return 0;
    }
    return -1;
}

/// @brief Issue write enable and wait for WEL to become set.
///
/// @return 0 on success, or -1 on timeout or no response.
static int flash_write_enable(void)
{
    unsigned i;
    unsigned char status;

    if (flash_wait_wip(FLASH_WIP_POLLS) != 0)
        return -1;
    if (flash_begin() != 0)
        return -1;
    if (flash_xfer_byte(FLASH_CMD_WRITE_ENABLE, 0) != 0) {
        flash_cancel();
        return -1;
    }
    if (flash_end() != 0)
        return -1;
    for (i = 0; i < FLASH_WEL_POLLS; ++i) {
        if (flash_read_status(&status) != 0)
            return -1;
        if ((status & FLASH_STATUS_WEL) != 0)
            return 0;
    }
    return -1;
}

/// @brief Erase one 4 KiB sector inside the reserved slot.
///
/// @param addr Sector-aligned flash address.
/// @return 0 on success, or a negative `FLASH_E*` value.
static int flash_erase_sector(unsigned addr)
{
    if (flash_range_ok(addr, FLASH_SECTOR_BYTES) == 0)
        return FLASH_EINVAL;
    if ((addr & (FLASH_SECTOR_BYTES - 1u)) != 0)
        return FLASH_EINVAL;
    if (flash_write_enable() != 0)
        return FLASH_EIO;
    if (flash_begin() != 0)
        return FLASH_EIO;
    if (flash_xfer_byte(FLASH_CMD_SECTOR_ERASE, 0) != 0 ||
        flash_send_address(addr) != 0) {
        flash_cancel();
        return FLASH_EIO;
    }
    if (flash_end() != 0)
        return FLASH_EIO;
    if (flash_wait_wip(FLASH_WIP_POLLS) != 0)
        return FLASH_EIO;
    return 0;
}

/// @brief Program up to one page without crossing a page boundary.
///
/// @param addr First flash address.
/// @param data Source bytes.
/// @param len Byte count in `1..FLASH_PAGE_BYTES`.
/// @return 0 on success, or a negative `FLASH_E*` value.
static int flash_program_page(unsigned addr, const unsigned char *data,
                              unsigned len)
{
    unsigned i;

    if (data == 0 || len == 0 || len > FLASH_PAGE_BYTES)
        return FLASH_EINVAL;
    if (flash_range_ok(addr, len) == 0)
        return FLASH_EINVAL;
    if (((addr & (FLASH_PAGE_BYTES - 1u)) + len) > FLASH_PAGE_BYTES)
        return FLASH_EINVAL;
    if (flash_write_enable() != 0)
        return FLASH_EIO;
    if (flash_begin() != 0)
        return FLASH_EIO;
    if (flash_xfer_byte(FLASH_CMD_PAGE_PROGRAM, 0) != 0 ||
        flash_send_address(addr) != 0) {
        flash_cancel();
        return FLASH_EIO;
    }
    for (i = 0; i < len; ++i) {
        if (flash_xfer_byte(data[i], 0) != 0) {
            flash_cancel();
            return FLASH_EIO;
        }
    }
    if (flash_end() != 0)
        return FLASH_EIO;
    if (flash_wait_wip(FLASH_WIP_POLLS) != 0)
        return FLASH_EIO;
    return 0;
}

/// @brief Program a range, splitting it at 256-byte page boundaries.
///
/// @param addr First flash address.
/// @param data Source bytes.
/// @param len Byte count.
/// @return 0 on success, or a negative `FLASH_E*` value.
static int flash_write_bytes(unsigned addr, const unsigned char *data,
                             unsigned len)
{
    unsigned off;
    unsigned page_left;
    unsigned chunk;
    int result;

    if (data == 0 || len == 0 || flash_range_ok(addr, len) == 0)
        return FLASH_EINVAL;
    off = 0;
    while (off < len) {
        page_left = FLASH_PAGE_BYTES -
                    ((addr + off) & (FLASH_PAGE_BYTES - 1u));
        chunk = len - off;
        if (chunk > page_left)
            chunk = page_left;
        result = flash_program_page(addr + off, data + off, chunk);
        if (result != 0)
            return result;
        off += chunk;
    }
    return 0;
}

/// @brief Read a range back and compare it byte for byte.
///
/// @param addr First flash address.
/// @param data Expected bytes.
/// @param len Byte count.
/// @return 0 when equal, `FLASH_EVERIFY` on a mismatch, or another
///         negative `FLASH_E*` value on error.
static int flash_verify(unsigned addr, const unsigned char *data,
                        unsigned len)
{
    unsigned i;
    unsigned char value;

    if (data == 0 || len == 0 || flash_range_ok(addr, len) == 0)
        return FLASH_EINVAL;
    if (flash_wait_wip(FLASH_WIP_POLLS) != 0)
        return FLASH_EIO;
    if (flash_begin() != 0)
        return FLASH_EIO;
    if (flash_xfer_byte(FLASH_CMD_READ_DATA, 0) != 0 ||
        flash_send_address(addr) != 0) {
        flash_cancel();
        return FLASH_EIO;
    }
    for (i = 0; i < len; ++i) {
        if (flash_xfer_byte(0, &value) != 0) {
            flash_cancel();
            return FLASH_EIO;
        }
        if (value != data[i]) {
            flash_cancel();
            return FLASH_EVERIFY;
        }
    }
    if (flash_end() != 0)
        return FLASH_EIO;
    return 0;
}

/// @brief Read the JEDEC manufacturer and capacity bytes.
///
/// The slot address is only safe on a full 16 MiB device.  A smaller part
/// aliases the high address bits, which could reach the FPGA image below
/// the slot, so the capacity is checked before any erase or program.
///
/// @param manufacturer Receives the manufacturer ID.
/// @param capacity Receives the capacity code.
/// @return 0 on success, or -1 on a transfer timeout.
static int flash_read_jedec(unsigned char *manufacturer,
                            unsigned char *capacity)
{
    unsigned char memory_type;
    unsigned char value;

    if (flash_begin() != 0)
        return -1;
    if (flash_xfer_byte(FLASH_CMD_JEDEC_ID, 0) != 0 ||
        flash_xfer_byte(0, manufacturer) != 0 ||
        flash_xfer_byte(0, &memory_type) != 0 ||
        flash_xfer_byte(0, &value) != 0) {
        flash_cancel();
        return -1;
    }
    if (flash_end() != 0)
        return -1;
    *capacity = value;
    return 0;
}

/// @brief Probe the controller and confirm that a flash device answers.
///
/// The capability word distinguishes "controller absent" from a dead SPI
/// link.  Status polling waits out any operation left by an interrupted
/// update, then the JEDEC ID rejects a wrong or smaller device before any
/// address can alias into the FPGA configuration region.
///
/// @return 0 on success, or `FLASH_ENODEV` when no usable device responds.
static int flash_probe(void)
{
    unsigned char manufacturer;
    unsigned char capacity;

    if (FLASH_REG_READ(FLASH_MMIO_CAP) != FLASH_CAP_MAGIC)
        return FLASH_ENODEV;
    if (flash_wait_busy() != 0) {
        flash_cancel();
        return FLASH_ENODEV;
    }
    FLASH_REG_WRITE(FLASH_MMIO_CS, 0);
    if (flash_wait_busy() != 0) {
        flash_cancel();
        return FLASH_ENODEV;
    }
    if (flash_wait_wip(FLASH_WIP_POLLS) != 0)
        return FLASH_ENODEV;
    if (flash_read_jedec(&manufacturer, &capacity) != 0)
        return FLASH_ENODEV;
    if (manufacturer != FLASH_JEDEC_MANUFACTURER ||
        capacity != FLASH_JEDEC_CAPACITY_16M)
        return FLASH_ENODEV;
    return 0;
}

/// @brief Install a validated ROCO packet into the reserved flash slot.
///
/// Sector 0 is erased before any other work so a stale header can never
/// describe a partially written payload.  The payload is programmed and
/// verified first; the header is published last and verified in full.  If
/// header programming or verification fails, sector 0 is erased again so
/// the slot stays invalid.
int flash_install_packet(const unsigned char *header,
                         const unsigned char *payload, unsigned length)
{
    unsigned char erased_header[FLASH_PACKET_HEADER_BYTES];
    unsigned total;
    unsigned sectors;
    unsigned i;
    unsigned addr;
    int result;

    if (header == 0 || payload == 0)
        return FLASH_EINVAL;
    if (length == 0 || length > FLASH_MAX_PAYLOAD)
        return FLASH_EINVAL;
    total = FLASH_PACKET_HEADER_BYTES + length;
    if (flash_range_ok(FLASH_SLOT_BASE, total) == 0)
        return FLASH_EINVAL;

    result = flash_probe();
    if (result != 0)
        return result;

    /* Confirm the old header is gone before touching any other sector. */
    result = flash_erase_sector(FLASH_SLOT_BASE);
    if (result != 0)
        return result;
    for (i = 0; i < FLASH_PACKET_HEADER_BYTES; ++i)
        erased_header[i] = 0xffu;
    result = flash_verify(FLASH_SLOT_BASE, erased_header, FLASH_PACKET_HEADER_BYTES);
    if (result != 0)
        return result;

    sectors = (total + FLASH_SECTOR_BYTES - 1u) / FLASH_SECTOR_BYTES;
    for (i = 1; i < sectors; ++i) {
        addr = FLASH_SLOT_BASE + i * FLASH_SECTOR_BYTES;
        result = flash_erase_sector(addr);
        if (result != 0)
            return result;
    }

    result = flash_write_bytes(FLASH_SLOT_BASE + FLASH_PACKET_HEADER_BYTES,
                               payload, length);
    if (result != 0)
        return result;
    result = flash_verify(FLASH_SLOT_BASE + FLASH_PACKET_HEADER_BYTES,
                          payload, length);
    if (result != 0)
        return result;

    /* Publish the header only after the payload is durable. */
    result = flash_write_bytes(FLASH_SLOT_BASE, header,
                               FLASH_PACKET_HEADER_BYTES);
    if (result != 0) {
        flash_erase_sector(FLASH_SLOT_BASE);
        return result;
    }
    result = flash_verify(FLASH_SLOT_BASE, header,
                          FLASH_PACKET_HEADER_BYTES);
    if (result != 0) {
        flash_erase_sector(FLASH_SLOT_BASE);
        return result;
    }
    return 0;
}
