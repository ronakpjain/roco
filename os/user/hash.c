#include "lib.h"
#include "syscall.h"

/** @file
 * @brief Print a file's FNV-1a hash and size for test comparisons.
 *
 * `hash FILE` reads a file and prints `hash <hex> <bytes>` so the boot
 * tests can compare large guest-built images without transferring every
 * byte over UART. It uses only the syscall builtins in user/syscall.h and
 * no other runtime helpers, so the guest compiler can build it as a
 * single translation unit.
 */

/** FNV-1a 32-bit offset basis. */
#define HASH_BASE 2166136261u
/** FNV-1a 32-bit prime. */
#define HASH_PRIME 16777619u

/** @brief Write exactly `length` bytes from `text` to descriptor 1.
 *
 * @param text Bytes to write.
 * @param length Byte count.
 */
static void hash_write(const char *text, int length)
{
    int done = 0;

    while (done < length) {
        int n = write(1, text + done, length - done);
        if (n == -2) { /* SYS_AGAIN */
            yield();
            continue;
        }
        if (n <= 0)
            return;
        done = done + n;
    }
}

/** @brief Print an unsigned value in lowercase hexadecimal.
 *
 * @param value Value to print.
 */
static void print_hash_hex(unsigned value)
{
    char digits[8];
    int i;

    for (i = 0; i < 8; ++i) {
        unsigned nibble = (value >> ((7 - i) * 4)) & 15u;
        digits[i] = (char)(nibble < 10 ? '0' + nibble : 'a' + nibble - 10);
    }
    hash_write(digits, 8);
}

/** @brief Print an unsigned decimal integer.
 *
 * @param value Value to print.
 */
static void print_hash_num(unsigned value)
{
    char digits[10];
    int n = 0;

    if (value == 0) {
        hash_write("0", 1);
        return;
    }
    while (value != 0) {
        digits[n] = (char)('0' + value % 10u);
        value = value / 10u;
        ++n;
    }
    while (n > 0) {
        --n;
        hash_write(digits + n, 1);
    }
}

/** @brief Hash one file and print the result.
 *
 * @param argc Argument count; must be 2.
 * @param argv Argument vector: program, file path.
 * @return 0 after printing `hash <hex> <bytes>`, or 1 on failure.
 */
int main(int argc, char **argv)
{
    char buffer[128];
    unsigned hash = 2166136261u; /* HASH_BASE: guest cc keeps no macros */
    unsigned total = 0;
    int fd;
    int n;
    int i;

    if (argc != 2) {
        hash_write("usage: hash FILE\n", 17);
        return 1;
    }
    fd = open(argv[1], 0); /* O_RDONLY */
    if (fd < 0) {
        hash_write("hash: cannot open file\n", 23);
        return 1;
    }
    for (;;) {
        n = read(fd, buffer, sizeof(buffer));
        if (n == -2) { /* SYS_AGAIN */
            yield();
            continue;
        }
        if (n < 0) {
            hash_write("hash: read failed\n", 18);
            close(fd);
            return 1;
        }
        if (n == 0)
            break;
        for (i = 0; i < n; ++i) {
            hash = hash ^ (unsigned char)buffer[i];
            hash = hash * 16777619u; /* HASH_PRIME */
        }
        total += (unsigned)n;
    }
    close(fd);
    hash_write("hash ", 5);
    print_hash_hex(hash);
    hash_write(" ", 1);
    print_hash_num(total);
    hash_write("\n", 1);
    return 0;
}
