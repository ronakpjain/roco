#ifndef KERNEL_INSTALL_H
#define KERNEL_INSTALL_H

/** @file
 * @brief In-memory kernel install packet format and platform contracts.
 * @defgroup kernel_install Kernel installation
 * The installer validates a UART boot packet from the RAM filesystem,
 * stages its payload in supervisor-only SDRAM, optionally persists the
 * validated packet to the reserved flash slot, and commits the staged
 * image through the reset/cache-flush capability register.
 * @{
 */

/* Packet layout emitted by soc/scripts/boot.py and user/mkboot.c:
 *   "ROCO" | base (LE32) | length (LE32) | crc32(payload) (LE32) | payload
 * The CRC is the standard zlib CRC-32 (polynomial 0xedb88320, initial and
 * final value 0xffffffff). */
#define ROCO_PACKET_MAGIC 0x4f434f52u
#define ROCO_PACKET_HEADER_BYTES 16u
#define ROCO_PACKET_BASE 0x10000000u
#define ROCO_PACKET_MAX_PAYLOAD 0x80000u

/* Device capability and commit registers.  A word read of the capability
 * register reports ROCO_INSTALL_CAP_VALUE when the installer interface is
 * present.  A full aligned word write of the trampoline address flushes
 * caches, resets both harts, and starts hart 0 in M mode at that address. */
#ifndef ROCO_INSTALL_CAP_REG
#define ROCO_INSTALL_CAP_REG 0x8000010cu
#endif
#ifndef ROCO_INSTALL_CAP_VALUE
#define ROCO_INSTALL_CAP_VALUE 0x52425731u
#endif
#ifndef ROCO_INSTALL_COMMIT_REG
#define ROCO_INSTALL_COMMIT_REG ROCO_INSTALL_CAP_REG
#endif

/* Staging layout in supervisor-only SDRAM.  The new kernel is copied by
 * the trampoline from the payload stage to ROCO_PACKET_BASE. */
#ifndef ROCO_INSTALL_STAGE_BASE
#define ROCO_INSTALL_STAGE_BASE 0x10600000u
#endif
#ifndef ROCO_INSTALL_SIZE_BASE
#define ROCO_INSTALL_SIZE_BASE 0x10680000u
#endif
#ifndef ROCO_INSTALL_TRAMPOLINE_BASE
#define ROCO_INSTALL_TRAMPOLINE_BASE 0x10681000u
#endif

/* Negative installer results.  Success does not return: the commit write
 * resets the machine.  ROCO_INSTALL_HALT may be overridden by a host test
 * to observe a successful commit without waiting for the reset. */
#define INSTALL_OK 0
#define INSTALL_ECAPABILITY (-1)
#define INSTALL_EARGUMENT (-2)
#define INSTALL_EFS (-3)
#define INSTALL_ESIZE (-4)
#define INSTALL_EFORMAT (-5)
#define INSTALL_ECRC (-6)
#define INSTALL_ETRAMPOLINE (-7)
#define INSTALL_EFLASH (-8)

#ifndef ROCO_INSTALL_HALT
#define ROCO_INSTALL_HALT() for (;;) { }
#endif

/* Position-independent trampoline copied as bytes from the kernel image.
 * The labels are defined by os/install_trampoline.S.  The frontend cannot
 * size an incomplete extern array, so the declarations claim the proof
 * bound rather than requiring an inline symbol extent. */
#define ROCO_INSTALL_TRAMPOLINE_MAX 4096u
extern const unsigned char
    install_trampoline_start[ROCO_INSTALL_TRAMPOLINE_MAX];
extern const unsigned char
    install_trampoline_end[ROCO_INSTALL_TRAMPOLINE_MAX];

/** @brief Validate and stage a kernel boot packet, then commit it.
 *
 * @param cwd Working directory inode used to resolve `path`.
 * @param path Path of the binary packet in the RAM filesystem.
 * @param persistent Nonzero to write the payload through flash first.
 * @return A negative INSTALL_E* value on failure; successful commit does
 *         not return.
 */
int install_kernel(unsigned cwd, const char *path, int persistent);

/** @} */

#endif
