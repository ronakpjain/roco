/** @file
 * @brief Guest helper that wraps a raw flat image in a checked boot packet.
 * @ingroup user_runtime
 *
 * Usage: mkboot SOURCE PACKET
 *
 * SOURCE is a raw flat kernel image.  PACKET receives the same 16-byte
 * header and zlib CRC-32 payload used by soc/scripts/boot.py.  The packet
 * is staged in a private temporary directory and published with
 * replace_file(), so a failed read never destroys an existing packet.
 */

#include "../kernel_install.h"
#include "syscall.h"
#include "lib.h"

/// Scratch read/write block size; fits the native compiler's 256-byte frame.
#define MKBOOT_CHUNK 128u
/// Enough for a make_temp_dir() result plus "/packet".
#define MKBOOT_PATH_CAP 32u

/** @brief Update a zlib-compatible CRC-32 value with one byte span.
 *
 * @param crc Running CRC with the initial 0xffffffff value.
 * @param data Source bytes.
 * @param len Byte count.
 * @return Updated running CRC.
 */
static unsigned mkboot_crc32(unsigned crc, const unsigned char *data,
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

/** @brief Store a little-endian 32-bit word.
 *
 * @param p Four destination bytes.
 * @param value Value to store.
 */
static void mkboot_put_le32(unsigned char *p, unsigned value)
{
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
    p[2] = (unsigned char)(value >> 16);
    p[3] = (unsigned char)(value >> 24);
}

/** @brief Write a diagnostic to descriptor 2.
 *
 * @param text NUL-terminated message.
 */
static void mkboot_error(const char *text)
{
    write_all(2, text, strlen(text));
}

/** @brief Copy the source payload to the staged packet and compute its CRC.
 *
 * @param in_fd Source descriptor.
 * @param out_fd Staged packet descriptor, positioned after the header.
 * @param size Exact source byte count.
 * @param crc_out Receives the zlib-compatible CRC.
 * @return 0 on success, or -1 on a short read or write.
 */
static int mkboot_copy(int in_fd, int out_fd, unsigned size, unsigned *crc_out)
{
    unsigned char chunk[MKBOOT_CHUNK];
    unsigned crc = 0xffffffffu;
    unsigned remaining = size;
    unsigned want;
    int got;

    while (remaining != 0) {
        want = remaining < MKBOOT_CHUNK ? remaining : MKBOOT_CHUNK;
        got = read(in_fd, chunk, (int)want);
        if (got == SYS_AGAIN) {
            yield();
            continue;
        }
        if (got != (int)want)
            return -1;
        crc = mkboot_crc32(crc, chunk, want);
        if (write_all(out_fd, chunk, want) != (int)want)
            return -1;
        remaining -= want;
    }
    *crc_out = crc ^ 0xffffffffu;
    return 0;
}

/** @brief Build one checked boot packet from a raw flat source file.
 *
 * @param argc Argument count.
 * @param argv `mkboot SOURCE PACKET`.
 * @return 0 on success, 1 on a failed operation, or 2 on a usage error.
 */
int main(int argc, char **argv)
{
    int info[4];
    unsigned char header[ROCO_PACKET_HEADER_BYTES];
    unsigned char extra_byte;
    char temp_dir[MKBOOT_PATH_CAP];
    char staged[MKBOOT_PATH_CAP];
    unsigned size;
    unsigned crc;
    unsigned i;
    int in_fd = -1;
    int out_fd = -1;
    int ok = 0;
    int got;

    if (argc != 3) {
        mkboot_error("usage: mkboot SOURCE PACKET\n");
        return 2;
    }

    temp_dir[0] = 0;
    staged[0] = 0;

    do {
        if (stat(argv[1], info) != 0 || info[STAT_TYPE] != FS_FILE) {
            mkboot_error("mkboot: source is not a regular file.\n");
            break;
        }
        size = (unsigned)info[STAT_SIZE];
        if (info[STAT_SIZE] < 0) {
            mkboot_error("mkboot: source size is out of range.\n");
            break;
        }
        if (size == 0 || size > ROCO_PACKET_MAX_PAYLOAD) {
            mkboot_error("mkboot: source size is out of range.\n");
            break;
        }

        if (make_temp_dir(temp_dir) != 0) {
            mkboot_error("mkboot: cannot create a staging directory.\n");
            break;
        }
        strcpy(staged, temp_dir);
        strcat(staged, "/packet");

        in_fd = open(argv[1], O_RDONLY);
        if (in_fd < 0) {
            mkboot_error("mkboot: cannot open the source.\n");
            break;
        }
        out_fd = open(staged, O_WRONLY | O_CREAT | O_TRUNC);
        if (out_fd < 0) {
            mkboot_error("mkboot: cannot create the staged packet.\n");
            break;
        }

        for (i = 0; i < ROCO_PACKET_HEADER_BYTES; ++i)
            header[i] = 0;
        if (write_all(out_fd, header, ROCO_PACKET_HEADER_BYTES) !=
            (int)ROCO_PACKET_HEADER_BYTES) {
            mkboot_error("mkboot: cannot write the packet header.\n");
            break;
        }
        if (mkboot_copy(in_fd, out_fd, size, &crc) != 0) {
            mkboot_error("mkboot: cannot copy the source payload.\n");
            break;
        }

        /* Reject a source that changed after stat(). */
        got = read(in_fd, &extra_byte, 1);
        if (got != 0) {
            mkboot_error("mkboot: source size changed while reading.\n");
            break;
        }

        mkboot_put_le32(header, ROCO_PACKET_MAGIC);
        mkboot_put_le32(header + 4, ROCO_PACKET_BASE);
        mkboot_put_le32(header + 8, size);
        mkboot_put_le32(header + 12, crc);
        if (seek(out_fd, 0, SEEK_SET) != 0 ||
            write_all(out_fd, header, ROCO_PACKET_HEADER_BYTES) !=
                (int)ROCO_PACKET_HEADER_BYTES) {
            mkboot_error("mkboot: cannot finalize the packet header.\n");
            break;
        }

        if (close(out_fd) != 0) {
            out_fd = -1;
            mkboot_error("mkboot: cannot close the staged packet.\n");
            break;
        }
        out_fd = -1;
        if (close(in_fd) != 0) {
            in_fd = -1;
            mkboot_error("mkboot: cannot close the source.\n");
            break;
        }
        in_fd = -1;

        if (replace_file(staged, argv[2]) != 0) {
            mkboot_error("mkboot: cannot publish the packet.\n");
            break;
        }
        staged[0] = 0;
        ok = 1;
    } while (0);

    if (in_fd >= 0)
        close(in_fd);
    if (out_fd >= 0)
        close(out_fd);
    if (!ok) {
        if (staged[0] != 0)
            unlink(staged);
        if (temp_dir[0] != 0)
            rmdir(temp_dir);
        return 1;
    }
    rmdir(temp_dir);
    return 0;
}
