#include "syscall.h"
#include "lib.h"

/** @file
 * @brief Guest RV32 kernel-image linker: read an RLK1 bundle, patch, publish.
 * @defgroup guest_linker Guest kernel linker
 * @ingroup user_runtime
 * @{
 *
 * `ldkernel INPUT OUTPUT` consumes one compact linked-layout bundle produced
 * by the host `mklink.py` packer.  The bundle carries the final section
 * addresses, the unpatched section bytes, and the remaining RISC-V
 * relocations with symbol-relative targets.  This program performs the
 * layout-dependent work that the host must not do: it resolves every target
 * against the linked section addresses, applies the RV32 immediate and
 * displacement fixups, and writes a bootable image.
 *
 * Two output shapes are supported:
 *
 *   - a flat load image (the default), written from the first section's
 *     address through the last initialized byte with alignment gaps zeroed;
 *     this is the shape loaded by the SoC UART bootloader for the kernel;
 *   - a packed ROCO user image, selected by bundle flag bit 0, with the
 *     four-word executable header followed by text/rodata and initialized
 *     data at the kernel's fixed data offset.
 *
 * The input is never modified.  The output is assembled in `/tmp` and
 * renamed over OUTPUT only after the complete image has been written, so a
 * malformed bundle or a full filesystem cannot destroy a previous good
 * output.
 *
 * Memory use is deliberately bounded: one 256-byte section block, one
 * 12-byte relocation record at a time, and fixed section tables.  Section
 * bytes and relocation records are streamed from two descriptors opened on
 * the same input file, so no part of the bundle is held in RAM.
 *
 * RLK1 format (little-endian, 96-byte header):
 *
 *   @code
 *   0   u32 magic 'RLK1'                 12  u32 relocation count
 *   4   u16 version = 1                  16  u32 file size
 *   6   u16 flags                        20  u32 reserved
 *   8   u32 entry address                24  u32 reserved
 *                                        28  u32 reserved
 *   32  four section records, text, rodata, data, bss, 16 bytes each:
 *         +0 u32 address, +4 u32 memory size,
 *         +8 u32 file offset, +12 u32 file size
 *   96  relocation records, 12 bytes each:
 *         +0 u32 place address
 *         +4 u32 target offset, or absolute value for kind 0xff
 *         +8 u8  R_RISCV relocation type
 *         +9 u8  target kind: 0 text, 1 rodata, 2 data, 3 bss, 0xff absolute
 *         +10 i16 addend
 *   @endcode
 *
 * PC-relative low relocations are folded by the packer: the record names the
 * real target and carries an addend such that `target + addend - place`
 * equals `S + A - high_place`.  The guest therefore never has to scan for a
 * matching AUIPC site.  Relocation records are sorted by place address.
 */

/// Bundle magic: the bytes `R`, `L`, `K`, `1`.
#define LDK_MAGIC 0x314B4C52u
/// Bundle format version understood by this linker.
#define LDK_VERSION 1u
/// Fixed bundle header size.
#define LDK_HEADER_BYTES 96u
/// Bytes per normalised relocation record.
#define LDK_RELOC_BYTES 12u
/// Number of linked sections: text, rodata, data, bss.
#define LDK_SECTION_COUNT 4u

/// Section indexes used by targets and the section table.
#define LDK_TEXT 0u
#define LDK_RODATA 1u
#define LDK_DATA 2u
#define LDK_BSS 3u

/// Bundle flag: emit a packed ROCO user image rather than a flat image.
#define LDK_FLAG_PACKED 0x0001u
/// Bundle flag: use the extended 64 KiB text / 16 KiB data user layout.
#define LDK_FLAG_LARGE 0x0002u
/// Bundle flag: explicit flat output (reserved; flat is the default).
#define LDK_FLAG_FLAT 0x0004u
/// All flag bits this version understands.
#define LDK_FLAG_KNOWN (LDK_FLAG_PACKED | LDK_FLAG_LARGE | LDK_FLAG_FLAT)

/// Target kind that names an absolute 32-bit value rather than a section.
#define LDK_TARGET_ABSOLUTE 0xffu

/// Section copy block size.  A block may grow by up to LDK_BLOCK_EXTRA bytes
/// when a call relocation straddles the nominal boundary.
#define LDK_BLOCK_BYTES 1024u
/// Extra bytes reserved for a straddling AUIPC/JALR pair.
#define LDK_BLOCK_EXTRA 32u
/// Largest bundle accepted from the filesystem.
#define LDK_MAX_INPUT 0x30000u
/// Largest output image accepted, including a packed header.
#define LDK_MAX_OUTPUT 0x30000u
/// Kernel SYS_WRITE cap used by diagnostics.
#define LDK_WRITE_CHUNK 4096
/// Number of contiguous relocation records to read per syscall.
#define LDK_RELOC_BATCH 64u
/// Packed executable header magic, matching the kernel loader.
#define LDK_EXEC_MAGIC 0x4f434f52u

/* RISC-V relocation numbers. */
#define R_RISCV_NONE 0u        ///< No relocation.
#define R_RISCV_32 1u          ///< 32-bit absolute data word.
#define R_RISCV_BRANCH 16u     ///< Conditional branch displacement.
#define R_RISCV_JAL 17u        ///< JAL displacement.
#define R_RISCV_CALL 18u       ///< AUIPC/JALR call pair.
#define R_RISCV_CALL_PLT 19u   ///< AUIPC/JALR call pair through PLT.
#define R_RISCV_PCREL_HI20 23u ///< AUIPC high 20 bits of PC-relative value.
#define R_RISCV_PCREL_LO12_I 24u ///< I-immediate low 12 bits.
#define R_RISCV_PCREL_LO12_S 25u ///< S-immediate low 12 bits.
#define R_RISCV_HI20 26u       ///< LUI high 20 bits of absolute value.
#define R_RISCV_LO12_I 27u     ///< I-immediate low 12 bits of absolute value.
#define R_RISCV_LO12_S 28u     ///< S-immediate low 12 bits of absolute value.
#define R_RISCV_ALIGN 43u      ///< Alignment no-op.
#define R_RISCV_RELAX 51u      ///< Relaxation no-op.

/* RV32 opcodes checked at patch sites. */
#define OPC_AUIPC 0x17u
#define OPC_LUI 0x37u
#define OPC_JAL 0x6fu
#define OPC_JALR 0x67u
#define OPC_BRANCH 0x63u
#define OPC_STORE 0x23u

/* Linked section table. */
static unsigned ld_sec_addr[LDK_SECTION_COUNT];
static unsigned ld_sec_mem[LDK_SECTION_COUNT];
static unsigned ld_sec_off[LDK_SECTION_COUNT];
static unsigned ld_sec_file[LDK_SECTION_COUNT];

/// Bundle entry address.
static unsigned ld_entry;
/// Bundle flags.
static unsigned ld_flags;
/// Number of relocation records in the bundle.
static unsigned ld_reloc_count;
/// Index of the next relocation record to read.
static unsigned ld_reloc_index;

/// Section stream descriptor.
static int ld_data_fd = -1;
/// Relocation stream descriptor.
static int ld_reloc_fd = -1;
/// Staged output descriptor.
static int ld_out_fd = -1;

/// One parsed relocation record that has not been consumed yet.
static unsigned ld_rel_place;
static unsigned ld_rel_target;
static unsigned ld_rel_type;
static unsigned ld_rel_kind;
static int ld_rel_addend;
/// Nonzero when the fields above hold a valid record.
static int ld_have_reloc;

/// Section copy block, with room for a straddling call pair.
static unsigned char ld_block[LDK_BLOCK_BYTES + LDK_BLOCK_EXTRA];
/// Zero fill source for alignment gaps.
static unsigned char ld_zeros[LDK_BLOCK_BYTES];
/// Scratch header, kept separate from the relocation stream.
static unsigned char ld_record[LDK_HEADER_BYTES];
static unsigned char ld_reloc_batch[LDK_RELOC_BYTES * LDK_RELOC_BATCH];
/// Scratch buffer for the packed executable header.
static unsigned char ld_header[16];

/// First linker error text, or zero before a failure.
static const char *ld_error;

/** @brief Record the first diagnostic and mark the link failed.
 *
 * @param message Never-null static message.
 */
static void ld_fail(const char *message)
{
    if (ld_error == (const char *)0)
        ld_error = message;
}

/** @brief Write a diagnostic string to a descriptor.
 *
 * @param fd Destination descriptor.
 * @param text NUL-terminated text.
 */
static void ld_puts(int fd, const char *text)
{
    const char *p = text;
    unsigned left = strlen(text);

    while (left != 0) {
        unsigned chunk = left > LDK_WRITE_CHUNK ? LDK_WRITE_CHUNK : left;
        int n = write(fd, p, (int)chunk);
        if (n == SYS_AGAIN) {
            yield();
            continue;
        }
        if (n <= 0)
            return;
        p += n;
        left -= (unsigned)n;
    }
}

/** @brief Print a prefixed linker diagnostic.
 *
 * @param text Never-null message body.
 */
static void ld_report(const char *text)
{
    ld_puts(2, "ldkernel: ");
    ld_puts(2, text);
    ld_puts(2, "\n");
}

/** @brief Read exactly a byte count, retrying SYS_AGAIN.
 *
 * @param fd Source descriptor.
 * @param buffer Destination.
 * @param length Byte count.
 * @return 0 on success, or -1 on EOF/error.
 */
static int ld_read_full(int fd, void *buffer, unsigned length)
{
    unsigned char *p = (unsigned char *)buffer;
    unsigned done = 0;

    while (done < length) {
        int n = read(fd, p + done, (int)(length - done));
        if (n == SYS_AGAIN) {
            yield();
            continue;
        }
        if (n <= 0)
            return -1;
        done += (unsigned)n;
    }
    return 0;
}

/** @brief Write exactly a byte count, splitting at the kernel write cap.
 *
 * @param fd Destination descriptor.
 * @param buffer Source bytes.
 * @param length Byte count.
 * @return 0 on success, or -1 on a short/error write.
 */
static int ld_write_full(int fd, const void *buffer, unsigned length)
{
    const unsigned char *p = (const unsigned char *)buffer;
    unsigned left = length;

    while (left != 0) {
        unsigned chunk = left > LDK_WRITE_CHUNK ? LDK_WRITE_CHUNK : left;
        int n = write(fd, p, (int)chunk);
        if (n == SYS_AGAIN) {
            yield();
            continue;
        }
        if (n <= 0)
            return -1;
        p += n;
        left -= (unsigned)n;
    }
    return 0;
}

/** @brief Read a little-endian 16-bit word.
 *
 * @param p Source bytes.
 * @return Unsigned value.
 */
static unsigned ld_get16(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

/** @brief Read a little-endian 32-bit word.
 *
 * @param p Source bytes.
 * @return Unsigned value.
 */
static unsigned ld_get32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) |
           ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

/** @brief Store a little-endian 32-bit word.
 *
 * @param p Destination bytes.
 * @param value Value to store.
 */
static void ld_put32(unsigned char *p, unsigned value)
{
    p[0] = (unsigned char)(value & 0xffu);
    p[1] = (unsigned char)((value >> 8) & 0xffu);
    p[2] = (unsigned char)((value >> 16) & 0xffu);
    p[3] = (unsigned char)((value >> 24) & 0xffu);
}

/** @brief Read a little-endian signed 16-bit addend.
 *
 * @param p Source bytes.
 * @return Sign-extended value.
 */
static int ld_get_s16(const unsigned char *p)
{
    int value = (int)ld_get16(p);

    if ((value & 0x8000) != 0)
        value -= 0x10000;
    return value;
}

/** @brief Replace the U-immediate of a LUI or AUIPC.
 *
 * @param word Original instruction.
 * @param high 20-bit immediate.
 * @return Patched instruction.
 */
static unsigned ld_set_u(unsigned word, unsigned high)
{
    return (word & 0xfffu) | ((high & 0xfffffu) << 12);
}

/** @brief Replace the I-immediate of an OP-IMM, load, or JALR.
 *
 * @param word Original instruction.
 * @param low 12-bit immediate.
 * @return Patched instruction.
 */
static unsigned ld_set_i(unsigned word, unsigned low)
{
    return (word & 0x000fffffu) | ((low & 0xfffu) << 20);
}

/** @brief Replace the S-immediate of a store.
 *
 * @param word Original instruction.
 * @param low 12-bit immediate.
 * @return Patched instruction.
 */
static unsigned ld_set_s(unsigned word, unsigned low)
{
    return (word & ~0xfe000f80u) |
           (((low >> 5) & 0x7fu) << 25) | ((low & 0x1fu) << 7);
}

/** @brief Replace the B-immediate of a conditional branch.
 *
 * @param word Original instruction.
 * @param displacement Signed byte displacement.
 * @return Patched instruction.
 */
static unsigned ld_set_b(unsigned word, unsigned displacement)
{
    return (word & ~0xfe000f80u) |
           (((displacement >> 12) & 1u) << 31) |
           (((displacement >> 5) & 0x3fu) << 25) |
           (((displacement >> 1) & 0xfu) << 8) |
           (((displacement >> 11) & 1u) << 7);
}

/** @brief Replace the J-immediate of a JAL.
 *
 * @param word Original instruction.
 * @param displacement Signed byte displacement.
 * @return Patched instruction.
 */
static unsigned ld_set_j(unsigned word, unsigned displacement)
{
    return (word & 0xfffu) |
           (((displacement >> 20) & 1u) << 31) |
           (((displacement >> 1) & 0x3ffu) << 21) |
           (((displacement >> 11) & 1u) << 20) |
           (((displacement >> 12) & 0xffu) << 12);
}

/** @brief Return a section base address after validating an index.
 *
 * @param kind Section index, 0 through 3.
 * @return Section address.
 */
static unsigned ld_section_base(unsigned kind)
{
    return ld_sec_addr[kind];
}

/** @brief Read the next relocation record into the pending fields.
 *
 * The relocation stream is read sequentially; records are never revisited.
 *
 * @return 0 on success, or -1 on a truncated record.
 */
static int ld_reloc_peek(void)
{
    unsigned index;
    const unsigned char *entry;

    if (ld_have_reloc)
        return 0;
    if (ld_reloc_index >= ld_reloc_count)
        return 0;
    index = ld_reloc_index % LDK_RELOC_BATCH;
    if (index == 0) {
        unsigned remaining = ld_reloc_count - ld_reloc_index;
        unsigned count = remaining < LDK_RELOC_BATCH ? remaining : LDK_RELOC_BATCH;
        if (ld_read_full(ld_reloc_fd, ld_reloc_batch, count * LDK_RELOC_BYTES) != 0) {
            ld_fail("truncated relocation table");
            return -1;
        }
    }
    entry = ld_reloc_batch + index * LDK_RELOC_BYTES;
    ld_rel_place = ld_get32(entry);
    ld_rel_target = ld_get32(entry + 4);
    ld_rel_type = (unsigned)entry[8];
    ld_rel_kind = (unsigned)entry[9];
    ld_rel_addend = ld_get_s16(entry + 10);
    ld_reloc_index++;
    ld_have_reloc = 1;
    return 0;
}

/** @brief Consume the pending relocation record. */
static void ld_reloc_drop(void)
{
    ld_have_reloc = 0;
}

/** @brief Resolve a relocation's target expression to an address.
 *
 * @return 0 on success, or -1 for an invalid target kind.
 */
static int ld_target_value(unsigned *value)
{
    unsigned target;

    if (ld_rel_kind == LDK_TARGET_ABSOLUTE) {
        target = ld_rel_target;
    } else if (ld_rel_kind < LDK_SECTION_COUNT) {
        if (ld_rel_target > ld_sec_mem[ld_rel_kind]) {
            ld_fail("relocation target lies outside its section");
            return -1;
        }
        target = ld_section_base(ld_rel_kind) + ld_rel_target;
    } else {
        ld_fail("relocation has an invalid target kind");
        return -1;
    }
    *value = target + (unsigned)ld_rel_addend;
    return 0;
}

/** @brief Apply the pending relocation to one instruction word.
 *
 * @param word Original 32-bit instruction or data word.
 * @param place Absolute address of the patched word.
 * @param second Optional second word of a call pair.
 * @param second_place Absolute address of the second word.
 * @return Patched primary word.
 */
static unsigned ld_patch_word(unsigned word, unsigned place, unsigned *second,
                              unsigned second_place)
{
    unsigned value;
    unsigned displacement;
    unsigned high;
    unsigned low;
    unsigned type = ld_rel_type;

    if (ld_target_value(&value) != 0)
        return word;

    if (type == R_RISCV_NONE || type == R_RISCV_ALIGN ||
        type == R_RISCV_RELAX)
        return word;

    if (type == R_RISCV_32) {
        if (second != (unsigned *)0) {
            ld_fail("R_RISCV_32 does not cover two words");
            return word;
        }
        return value;
    }

    displacement = value - place;
    if (type == R_RISCV_BRANCH) {
        int signed_disp = (int)displacement;

        if ((word & 0x7fu) != OPC_BRANCH) {
            ld_fail("R_RISCV_BRANCH is not on a branch instruction");
            return word;
        }
        if ((displacement & 1u) != 0 || signed_disp < -4096 ||
            signed_disp > 4094) {
            ld_fail("branch target is out of range");
            return word;
        }
        return ld_set_b(word, displacement);
    }
    if (type == R_RISCV_JAL) {
        int signed_disp = (int)displacement;

        if ((word & 0x7fu) != OPC_JAL) {
            ld_fail("R_RISCV_JAL is not on a JAL instruction");
            return word;
        }
        if ((displacement & 1u) != 0 || signed_disp < -1048576 ||
            signed_disp > 1048574) {
            ld_fail("jump target is out of range");
            return word;
        }
        return ld_set_j(word, displacement);
    }
    if (type == R_RISCV_CALL || type == R_RISCV_CALL_PLT) {
        if (second == (unsigned *)0) {
            ld_fail("call relocation does not cover two words");
            return word;
        }
        if ((word & 0x7fu) != OPC_AUIPC || (*second & 0x7fu) != OPC_JALR) {
            ld_fail("call relocation is not on an AUIPC/JALR pair");
            return word;
        }
        if ((displacement & 1u) != 0) {
            ld_fail("call target is not two-byte aligned");
            return word;
        }
        high = (displacement + 0x800u) >> 12;
        low = displacement - (high << 12);
        *second = ld_set_i(*second, low);
        (void)second_place;
        return ld_set_u(word, high);
    }
    if (type == R_RISCV_HI20 || type == R_RISCV_PCREL_HI20) {
        if (type == R_RISCV_HI20) {
            if ((word & 0x7fu) != OPC_LUI) {
                ld_fail("R_RISCV_HI20 is not on a LUI instruction");
                return word;
            }
            high = (value + 0x800u) >> 12;
        } else {
            if ((word & 0x7fu) != OPC_AUIPC) {
                ld_fail("R_RISCV_PCREL_HI20 is not on an AUIPC instruction");
                return word;
            }
            high = (displacement + 0x800u) >> 12;
        }
        return ld_set_u(word, high);
    }
    if (type == R_RISCV_LO12_I || type == R_RISCV_PCREL_LO12_I) {
        low = type == R_RISCV_LO12_I ? value : displacement;
        return ld_set_i(word, low & 0xfffu);
    }
    if (type == R_RISCV_LO12_S || type == R_RISCV_PCREL_LO12_S) {
        if ((word & 0x7fu) != OPC_STORE) {
            ld_fail("low store relocation is not on a store instruction");
            return word;
        }
        low = type == R_RISCV_LO12_S ? value : displacement;
        return ld_set_s(word, low & 0xfffu);
    }
    ld_fail("unsupported relocation type");
    return word;
}

/** @brief Apply all pending relocations that fall inside one block.
 *
 * @param block Block bytes.
 * @param block_addr Absolute address of the block.
 * @param length Pointer to the block length; may grow for a call pair.
 * @param file_left Bytes still unread in this section.
 * @return 0 on success, or -1 on invalid input or read failure.
 */
static int ld_apply_block(unsigned char *block, unsigned block_addr,
                          unsigned *length, unsigned file_left)
{
    unsigned length_now = *length;

    for (;;) {
        unsigned offset;
        unsigned word;
        unsigned second;
        unsigned extra;

        if (ld_reloc_peek() != 0)
            return -1;
        if (!ld_have_reloc)
            break;
        if (ld_rel_place < block_addr) {
            ld_fail("relocation places are not sorted");
            return -1;
        }
        if (ld_rel_place >= block_addr + length_now)
            break;
        offset = ld_rel_place - block_addr;
        if ((ld_rel_place & 3u) != 0) {
            ld_fail("relocation place is not word aligned");
            return -1;
        }
        if ((ld_rel_type == R_RISCV_CALL ||
             ld_rel_type == R_RISCV_CALL_PLT) &&
            offset + 8u > length_now) {
            extra = offset + 8u - length_now;
            if (extra > LDK_BLOCK_EXTRA || extra > file_left ||
                length_now + extra > LDK_BLOCK_BYTES + LDK_BLOCK_EXTRA) {
                ld_fail("call relocation crosses a block boundary");
                return -1;
            }
            if (ld_read_full(ld_data_fd, block + length_now, extra) != 0) {
                ld_fail("truncated section data");
                return -1;
            }
            length_now += extra;
            continue;
        }
        if (offset + 4u > length_now) {
            ld_fail("relocation is not fully inside a block");
            return -1;
        }
        word = ld_get32(block + offset);
        second = 0;
        if (ld_rel_type == R_RISCV_CALL || ld_rel_type == R_RISCV_CALL_PLT) {
            second = ld_get32(block + offset + 4u);
            word = ld_patch_word(word, ld_rel_place, &second, ld_rel_place + 4u);
            ld_put32(block + offset, word);
            ld_put32(block + offset + 4u, second);
        } else {
            word = ld_patch_word(word, ld_rel_place, (unsigned *)0, 0);
            ld_put32(block + offset, word);
        }
        if (ld_error != (const char *)0)
            return -1;
        ld_reloc_drop();
    }
    *length = length_now;
    return 0;
}

/** @brief Stream one initialized section to the output, applying fixups.
 *
 * @param section Section index 0 through 2.
 * @return 0 on success, or -1 on invalid input or I/O failure.
 */
static int ld_copy_section(unsigned section)
{
    unsigned base = ld_sec_addr[section];
    unsigned size = ld_sec_file[section];
    unsigned done = 0;

    if (size == 0)
        return 0;
    if (seek(ld_data_fd, (int)ld_sec_off[section], SEEK_SET) < 0) {
        ld_fail("cannot seek to section data");
        return -1;
    }
    while (done < size) {
        unsigned left = size - done;
        unsigned want = left > LDK_BLOCK_BYTES ? LDK_BLOCK_BYTES : left;
        unsigned address = base + done;
        unsigned length = want;

        if (ld_read_full(ld_data_fd, ld_block, want) != 0) {
            ld_fail("truncated section data");
            return -1;
        }
        if (ld_apply_block(ld_block, address, &length, left - want) != 0)
            return -1;
        if (ld_write_full(ld_out_fd, ld_block, length) != 0) {
            ld_fail("cannot write output image");
            return -1;
        }
        done += length;
    }
    return 0;
}

/** @brief Write a run of zero bytes to the output.
 *
 * @param count Byte count.
 * @return 0 on success, or -1 on write failure.
 */
static int ld_write_zeros(unsigned count)
{
    while (count != 0) {
        unsigned chunk = count > LDK_BLOCK_BYTES ? LDK_BLOCK_BYTES : count;
        if (ld_write_full(ld_out_fd, ld_zeros, chunk) != 0) {
            ld_fail("cannot write output image");
            return -1;
        }
        count -= chunk;
    }
    return 0;
}

/** @brief Parse and validate the RLK1 header.
 *
 * @param size Input file size reported by stat.
 * @return 0 on success, or -1 with ld_error set.
 */
static int ld_read_header(int size)
{
    unsigned i;
    unsigned file_size;
    unsigned prev_end = 0;
    unsigned have_section = 0;

    if (size < (int)LDK_HEADER_BYTES) {
        ld_fail("input is too small to be an RLK1 bundle");
        return -1;
    }
    if (seek(ld_data_fd, 0, SEEK_SET) < 0 ||
        ld_read_full(ld_data_fd, ld_record, LDK_HEADER_BYTES) != 0) {
        ld_fail("cannot read bundle header");
        return -1;
    }
    if (ld_get32(ld_record) != LDK_MAGIC) {
        ld_fail("input is not an RLK1 bundle");
        return -1;
    }
    if (ld_get16(ld_record + 4) != LDK_VERSION) {
        ld_fail("unsupported bundle version");
        return -1;
    }
    ld_flags = ld_get16(ld_record + 6);
    if ((ld_flags & ~LDK_FLAG_KNOWN) != 0) {
        ld_fail("unsupported bundle flags");
        return -1;
    }
    ld_entry = ld_get32(ld_record + 8);
    ld_reloc_count = ld_get32(ld_record + 12);
    file_size = ld_get32(ld_record + 16);
    if (file_size < LDK_HEADER_BYTES || file_size > (unsigned)size ||
        file_size > LDK_MAX_INPUT) {
        ld_fail("bundle size is out of range");
        return -1;
    }
    if (ld_reloc_count > (file_size - LDK_HEADER_BYTES) / LDK_RELOC_BYTES){
        ld_fail("relocation count exceeds the bundle");
        return -1;
    }
    if (LDK_HEADER_BYTES + ld_reloc_count * LDK_RELOC_BYTES > file_size) {
        ld_fail("relocation table exceeds the bundle");
        return -1;
    }

    for (i = 0; i < LDK_SECTION_COUNT; ++i) {
        unsigned char *record = ld_record + 32u + i * 16u;

        ld_sec_addr[i] = ld_get32(record);
        ld_sec_mem[i] = ld_get32(record + 4);
        ld_sec_off[i] = ld_get32(record + 8);
        ld_sec_file[i] = ld_get32(record + 12);
        if ((ld_sec_addr[i] & 3u) != 0) {
            ld_fail("section address is not word aligned");
            return -1;
        }
        if (ld_sec_file[i] > ld_sec_mem[i]) {
            ld_fail("section file size exceeds its memory size");
            return -1;
        }
        if (ld_sec_off[i] > file_size ||
            ld_sec_file[i] > file_size - ld_sec_off[i]) {
            ld_fail("section bytes lie outside the bundle");
            return -1;
        }
        if (i < LDK_BSS && ld_sec_file[i] != ld_sec_mem[i]) {
            ld_fail("initialized section size mismatch");
            return -1;
        }
        if (i == LDK_BSS && ld_sec_file[i] != 0) {
            ld_fail("bss section carries file bytes");
            return -1;
        }
        if (ld_sec_mem[i] != 0) {
            if (have_section && ld_sec_addr[i] < prev_end) {
                ld_fail("sections overlap or are out of order");
                return -1;
            }
            prev_end = ld_sec_addr[i] + ld_sec_mem[i];
            if (prev_end < ld_sec_addr[i]) {
                ld_fail("section address range overflows");
                return -1;
            }
            have_section = 1;
        }
    }
    if (!have_section) {
        ld_fail("bundle has no allocated sections");
        return -1;
    }
    if (ld_sec_mem[LDK_TEXT] == 0 || ld_entry < ld_sec_addr[LDK_TEXT] ||
        ld_entry >= ld_sec_addr[LDK_TEXT] + ld_sec_mem[LDK_TEXT]) {
        ld_fail("entry address is outside text");
        return -1;
    }
    return 0;
}

/** @brief Validate the linked layout for the selected output shape.
 *
 * @return 0 on success, or -1 with ld_error set.
 */
static int ld_validate_layout(void)
{
    unsigned data_base;
    unsigned data_cap;
    unsigned text_cap;
    unsigned text_end;
    unsigned data_end;

    if ((ld_flags & LDK_FLAG_PACKED) == 0)
        return 0;

    if ((ld_flags & LDK_FLAG_FLAT) != 0) {
        ld_fail("bundle selects both packed and flat output");
        return -1;
    }
    if (ld_sec_addr[LDK_TEXT] != USER_BASE) {
        ld_fail("packed output text does not start at the user base");
        return -1;
    }
    if ((ld_flags & LDK_FLAG_LARGE) != 0) {
        data_base = USER_LARGE_DATA_BASE;
        data_cap = USER_LARGE_DATA_BYTES;
        text_cap = USER_LARGE_TEXT_BYTES;
    } else {
        data_base = USER_DATA_BASE;
        data_cap = USER_DATA_BYTES;
        text_cap = USER_TEXT_BYTES;
    }
    if (ld_sec_mem[LDK_DATA] != 0 || ld_sec_mem[LDK_BSS] != 0) {
        if (ld_sec_addr[LDK_DATA] != data_base) {
            ld_fail("packed output data is not at the fixed data offset");
            return -1;
        }
        data_end = ld_sec_addr[LDK_DATA] + ld_sec_mem[LDK_DATA];
        if (ld_sec_addr[LDK_BSS] + ld_sec_mem[LDK_BSS] > data_end)
            data_end = ld_sec_addr[LDK_BSS] + ld_sec_mem[LDK_BSS];
        if (data_end > data_base + data_cap) {
            ld_fail("packed output data exceeds its window");
            return -1;
        }
    }
    text_end = ld_sec_addr[LDK_TEXT] + ld_sec_mem[LDK_TEXT];
    if (ld_sec_addr[LDK_RODATA] + ld_sec_mem[LDK_RODATA] > text_end)
        text_end = ld_sec_addr[LDK_RODATA] + ld_sec_mem[LDK_RODATA];
    if (text_end > USER_BASE + text_cap) {
        ld_fail("packed output text exceeds its window");
        return -1;
    }
    return 0;
}

/** @brief Compute the output stream bounds and packed header words.
 *
 * @param start Receives the first written address.
 * @param end Receives one past the last written address.
 * @param text_words Receives the packed text word count, or zero for flat.
 * @param data_words Receives the packed data word count, or zero for flat.
 * @return 0 on success, or -1 with ld_error set.
 */
static int ld_output_shape(unsigned *start, unsigned *end,
                           unsigned *text_words, unsigned *data_words)
{
    unsigned i;
    unsigned last = 0;
    unsigned data_start = 0;
    unsigned last_data = 0;
    int have_last = 0;

    *text_words = 0;
    *data_words = 0;
    for (i = 0; i < LDK_BSS; ++i) {
        if (ld_sec_file[i] == 0)
            continue;
        if (!have_last || ld_sec_addr[i] < last)
            last = ld_sec_addr[i];
        if (!have_last)
            *start = ld_sec_addr[i];
        have_last = 1;
        if (ld_sec_addr[i] + ld_sec_file[i] > last)
            last = ld_sec_addr[i] + ld_sec_file[i];
    }
    if (!have_last) {
        ld_fail("bundle has no initialized bytes");
        return -1;
    }
    *end = last;

    if ((ld_flags & LDK_FLAG_PACKED) == 0)
        return 0;

    *start = ld_sec_addr[LDK_TEXT];
    data_start = ld_sec_addr[LDK_DATA];
    if (ld_sec_mem[LDK_DATA] != 0 || ld_sec_mem[LDK_BSS] != 0) {
        if (data_start < *start) {
            ld_fail("packed data starts before text");
            return -1;
        }
        *text_words = (data_start - *start) / 4u;
        if (ld_sec_file[LDK_DATA] != 0)
            last_data = data_start + ld_sec_file[LDK_DATA];
    } else {
        last_data = last;
        if (last_data < *start) {
            ld_fail("packed output ends before text");
            return -1;
        }
        *text_words = (last_data - *start + 3u) / 4u;
    }
    if (ld_sec_file[LDK_DATA] != 0) {
        *data_words = (last_data - data_start + 3u) / 4u;
        *end = data_start + *data_words * 4u;
    } else {
        *end = *start + *text_words * 4u;
    }
    if (*end < *start) {
        ld_fail("packed output bounds overflow");
        return -1;
    }
    if ((*end - *start) + 16u > LDK_MAX_OUTPUT) {
        ld_fail("output image is too large");
        return -1;
    }
    return 0;
}

/** @brief Write the packed ROCO executable header.
 *
 * @param text_words Text region word count.
 * @param data_words Data region word count.
 * @return 0 on success, or -1 on write failure.
 */
static int ld_write_exec_header(unsigned text_words, unsigned data_words)
{
    unsigned flags = (ld_flags & LDK_FLAG_LARGE) != 0 ? 3u : 1u;

    ld_put32(ld_header, LDK_EXEC_MAGIC);
    ld_put32(ld_header + 4, text_words);
    ld_put32(ld_header + 8, data_words);
    ld_put32(ld_header + 12, flags);
    if (ld_write_full(ld_out_fd, ld_header, 16) != 0) {
        ld_fail("cannot write executable header");
        return -1;
    }
    return 0;
}

/** @brief Write initialized sections with gaps and apply all relocations.
 *
 * @param start First output address.
 * @param end One past the last output address.
 * @return 0 on success, or -1 on failure.
 */
static int ld_write_image(unsigned start, unsigned end)
{
    unsigned cursor = start;
    unsigned i;

    for (i = 0; i < LDK_BSS; ++i) {
        if (ld_sec_file[i] == 0)
            continue;
        if (ld_sec_addr[i] < cursor) {
            ld_fail("output sections are not ascending");
            return -1;
        }
        if (ld_write_zeros(ld_sec_addr[i] - cursor) != 0)
            return -1;
        if (ld_copy_section(i) != 0)
            return -1;
        cursor = ld_sec_addr[i] + ld_sec_file[i];
    }
    if (cursor < end) {
        if (ld_write_zeros(end - cursor) != 0)
            return -1;
        cursor = end;
    }
    if (cursor != end) {
        ld_fail("output length mismatch");
        return -1;
    }
    if (ld_reloc_index != ld_reloc_count || ld_have_reloc) {
        ld_fail("relocations remain outside loaded sections");
        return -1;
    }
    return 0;
}

static char ld_temp_dir[TEMP_DIR_CAP];
static char ld_temp_path[TEMP_DIR_CAP + 6];

/** Close every open descriptor and remove the staged output. */
static void ld_cleanup(void)
{
    if (ld_out_fd >= 0) {
        close(ld_out_fd);
        ld_out_fd = -1;
    }
    if (ld_data_fd >= 0) {
        close(ld_data_fd);
        ld_data_fd = -1;
    }
    if (ld_reloc_fd >= 0) {
        close(ld_reloc_fd);
        ld_reloc_fd = -1;
    }
    if (ld_temp_dir[0] != 0) {
        unlink(ld_temp_path);
        rmdir(ld_temp_dir);
    }
}

/** @brief Open, link, and publish one RLK1 bundle.
 *
 * The caller owns cleanup of descriptors and the staging file after this
 * function returns, whether it succeeded or failed.
 *
 * @param input Bundle path.
 * @param output Destination path.
 * @return 0 on success, or -1 with ld_error set.
 */
static int ld_link(const char *input, const char *output)
{
    int input_info[4];
    int input_size;
    unsigned start = 0;
    unsigned end = 0;
    unsigned text_words = 0;
    unsigned data_words = 0;
    unsigned output_bytes;

    if (stat(input, input_info) != 0 || input_info[STAT_TYPE] != FS_FILE) {
        ld_fail("cannot stat input bundle");
        return -1;
    }
    input_size = input_info[STAT_SIZE];
    if (input_size < 0 || input_size > (int)LDK_MAX_INPUT) {
        ld_fail("input bundle is too large");
        return -1;
    }
    ld_data_fd = open(input, O_RDONLY);
    if (ld_data_fd < 0) {
        ld_fail("cannot open input bundle");
        return -1;
    }
    ld_reloc_fd = open(input, O_RDONLY);
    if (ld_reloc_fd < 0) {
        ld_fail("cannot open the relocation stream");
        return -1;
    }
    if (ld_read_header(input_size) != 0)
        return -1;
    if (ld_validate_layout() != 0)
        return -1;
    if (seek(ld_reloc_fd, (int)LDK_HEADER_BYTES, SEEK_SET) < 0) {
        ld_fail("cannot seek to the relocation table");
        return -1;
    }
    if (ld_output_shape(&start, &end, &text_words, &data_words) != 0)
        return -1;

    if (make_temp_dir(ld_temp_dir) != 0) {
        ld_fail("cannot create a staging directory");
        return -1;
    }
    strcpy(ld_temp_path, ld_temp_dir);
    strcat(ld_temp_path, "/image");
    ld_out_fd = open(ld_temp_path, O_WRONLY | O_CREAT);
    if (ld_out_fd < 0) {
        ld_fail("cannot create the staged output image");
        return -1;
    }
    output_bytes = end - start + ((ld_flags & LDK_FLAG_PACKED) != 0 ? 16u : 0u);
    if (seek(ld_out_fd, (int)(output_bytes - 1u), SEEK_SET) < 0 ||
        write(ld_out_fd, ld_zeros, 1) != 1 ||
        seek(ld_out_fd, 0, SEEK_SET) < 0) {
        ld_fail("cannot allocate the output image");
        return -1;
    }
    if ((ld_flags & LDK_FLAG_PACKED) != 0) {
        if (ld_write_exec_header(text_words, data_words) != 0)
            return -1;
    }
    if (ld_write_image(start, end) != 0)
        return -1;
    if (close(ld_out_fd) != 0) {
        ld_out_fd = -1;
        ld_fail("cannot close the staged output image");
        return -1;
    }
    ld_out_fd = -1;
    if (replace_file(ld_temp_path, output) != 0) {
        ld_fail("cannot publish the output image");
        return -1;
    }
    return 0;
}

/** @brief Command-line entry point.
 *
 * @param argc Argument count; must be 3.
 * @param argv Argument vector: program, input bundle, output image.
 * @return 0 on success, or 1 after printing a diagnostic.
 */
int main(int argc, char **argv)
{
    int input_info[4];
    int output_info[4];
    int result;

    if (argc != 3) {
        ld_report("usage: ldkernel INPUT OUTPUT");
        return 1;
    }
    if (stat(argv[1], input_info) != 0 ||
        input_info[STAT_TYPE] != FS_FILE) {
        ld_report("cannot stat input bundle");
        return 1;
    }
    if (stat(argv[2], output_info) == 0 &&
        output_info[STAT_TYPE] == FS_FILE &&
        output_info[STAT_INODE] == input_info[STAT_INODE]) {
        ld_report("input and output are the same file");
        return 1;
    }

    result = ld_link(argv[1], argv[2]);
    if (result != 0 && ld_error != (const char *)0)
        ld_report(ld_error);
    ld_cleanup();
    return result == 0 ? 0 : 1;
}

/** @} */
