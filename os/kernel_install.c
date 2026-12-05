/** @file
 * @brief In-memory kernel packet validation, staging, and commit.
 * @ingroup kernel_install
 * The installer validates the packet in the RAM filesystem, copies the
 * payload into supervisor-only SDRAM, publishes the payload size and
 * trampoline, optionally programs the reserved flash slot, and only then
 * writes the trampoline address to the device commit register.  A failed
 * flash write returns without performing the warm commit.
 */

#include "kernel_install.h"
#include "kernel_fs.h"
#include "kernel_flash.h"

/// Word access to a memory-mapped register.
#define INSTALL_REG(addr) (*(volatile unsigned *)(addr))
/// Scratch buffer size for packet reads.  Small enough for the native C
/// compiler's 256-byte local frame budget.
#define INSTALL_CHUNK 128u

/** @brief Decode a little-endian 32-bit word.
 *
 * @param p Four source bytes.
 * @return Decoded value.
 */
static unsigned install_le32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) |
           ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

/** @brief Update a zlib-compatible CRC-32 value with one byte span.
 *
 * @param crc Running CRC with the initial 0xffffffff value.
 * @param data Source bytes.
 * @param len Byte count.
 * @return Updated running CRC.
 */
static unsigned install_crc32(unsigned crc, const unsigned char *data,
                              unsigned len)
{
    unsigned i;
    unsigned bit;

    for (i = 0; i < len; ++i) {
        crc ^= (unsigned)data[i];
        for (bit = 0; bit < 8u; ++bit) {
            if ((crc & 1u) != 0)
                crc = (crc >> 1) ^ 0xedb88320u;
            else
                crc = crc >> 1;
        }
    }
    return crc;
}

/** @brief Copy a payload into the SDRAM staging area and verify its CRC.
 *
 * The checksum is accumulated over the exact bytes stored in staging, so
 * no separate filesystem pass is needed and no stale checksum can be
 * committed.  A mismatch leaves staging dirty but performs no flash write
 * and no warm commit.
 *
 * @param ino File inode.
 * @param off First payload byte offset.
 * @param len Payload byte count.
 * @param expected Expected zlib-compatible CRC.
 * @return 0 on success, INSTALL_EFS on a read failure, or INSTALL_ECRC
 *         when the staged bytes no longer match the packet.
 */
static int install_stage_payload(int ino, unsigned off, unsigned len,
                                 unsigned expected)
{
    unsigned char chunk[INSTALL_CHUNK];
    volatile unsigned char *dst =
        (volatile unsigned char *)ROCO_INSTALL_STAGE_BASE;
    unsigned crc = 0xffffffffu;
    unsigned left = len;
    unsigned want;
    unsigned i;
    int got;

    while (left != 0) {
        want = left < INSTALL_CHUNK ? left : INSTALL_CHUNK;
        got = fs_read(ino, off, chunk, want);
        if (got != (int)want)
            return INSTALL_EFS;
        crc = install_crc32(crc, chunk, want);
        for (i = 0; i < want; ++i)
            dst[i] = chunk[i];
        dst += want;
        off += want;
        left -= want;
    }
    if ((crc ^ 0xffffffffu) != expected)
        return INSTALL_ECRC;
    return 0;
}

/** @brief Copy the position-independent trampoline into SDRAM.
 *
 * @return 0 on success, or INSTALL_ETRAMPOLINE when the span is empty.
 */
static int install_stage_trampoline(void)
{
    const unsigned char *src = install_trampoline_start;
    volatile unsigned char *dst =
        (volatile unsigned char *)ROCO_INSTALL_TRAMPOLINE_BASE;
    unsigned len =
        (unsigned)(install_trampoline_end - install_trampoline_start);
    unsigned i;

    if (len == 0 || len > ROCO_INSTALL_TRAMPOLINE_MAX)
        return INSTALL_ETRAMPOLINE;
    for (i = 0; i < len; ++i)
        dst[i] = src[i];
    return 0;
}

/** @brief Validate and stage a kernel boot packet, then commit it.
 *
 * The capability register is sampled before any filesystem or staging
 * state is touched.  All packet fields and the payload CRC are checked
 * before either commit path; a successful warm commit does not return.
 */
int install_kernel(unsigned cwd, const char *path, int persistent)
{
    unsigned char header[ROCO_PACKET_HEADER_BYTES];
    unsigned info[4];
    unsigned length;
    unsigned expected;
    unsigned total;
    int ino;
    int got;
    int result;

    if (INSTALL_REG(ROCO_INSTALL_CAP_REG) != ROCO_INSTALL_CAP_VALUE)
        return INSTALL_ECAPABILITY;
    if (path == 0)
        return INSTALL_EARGUMENT;

    ino = fs_open_path((int)cwd, path, FS_O_RDONLY);
    if (ino < 0)
        return INSTALL_EFS;
    if (fs_stat(ino, info) != 0 || info[0] != FS_TYPE_FILE)
        return INSTALL_EARGUMENT;

    got = fs_read(ino, 0, header, ROCO_PACKET_HEADER_BYTES);
    if (got != (int)ROCO_PACKET_HEADER_BYTES)
        return INSTALL_EFS;
    if (header[0] != 'R' || header[1] != 'O' ||
        header[2] != 'C' || header[3] != 'O')
        return INSTALL_EFORMAT;
    if (install_le32(header + 4) != ROCO_PACKET_BASE)
        return INSTALL_EFORMAT;

    length = install_le32(header + 8);
    if (length == 0 || length > ROCO_PACKET_MAX_PAYLOAD)
        return INSTALL_ESIZE;
    total = ROCO_PACKET_HEADER_BYTES + length;
    if (info[1] != total)
        return INSTALL_ESIZE;

    expected = install_le32(header + 12);
    result = install_stage_payload(ino, ROCO_PACKET_HEADER_BYTES, length,
                                   expected);
    if (result != 0)
        return result;

    INSTALL_REG(ROCO_INSTALL_SIZE_BASE) = length;
    result = install_stage_trampoline();
    if (result != 0)
        return result;

    /* An explicit persistent install writes the already validated staged
       bytes before the warm boot.  A flash failure must leave the current
       kernel running. */
    if (persistent != 0) {
        if (flash_install_packet(header,
                                 (const unsigned char *)ROCO_INSTALL_STAGE_BASE,
                                 length) != 0)
            return INSTALL_EFLASH;
    }

    /* Full aligned word write: flush caches, reset both harts, and enter
       the staged trampoline in M mode.  Control does not return. */
    INSTALL_REG(ROCO_INSTALL_COMMIT_REG) = ROCO_INSTALL_TRAMPOLINE_BASE;
    ROCO_INSTALL_HALT();
}
