#include "syscall.h"

/** @file
 * @brief Console-image job that writes primes to a file and the console.
 * Background jobs cannot write to the console unless they own it, so the
 * file is the visible result after the job completes.
 */

/** Write a decimal value and newline to a descriptor.
 * @param fd Destination descriptor.
 * @param value Nonnegative value to print.
 */
static void put_num(int fd, int value)
{
    char digits[12];
    int at = 12;

    do {
        --at;
        digits[at] = (char)('0' + value % 10);
        value = value / 10;
    } while (value != 0);
    write(fd, digits + at, 12 - at);
    write(fd, "\n", 1);
}

/** Record primes up to 100 in `/tmp/primes.txt` and print them to fd 1.
 * @return 0 on success, 1 when the file cannot be opened, or 2 when close()
 * fails.
 */
int main(void)
{
    int fd;
    int n;
    int d;
    int prime;

    fd = open("/tmp/primes.txt", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0)
        return 1;
    for (n = 2; n <= 100; ++n) {
        prime = 1;
        for (d = 2; d * d <= n; ++d) {
            if (n % d == 0) {
                prime = 0;
                break;
            }
        }
        if (prime) {
            put_num(fd, n);
            put_num(1, n);
        }
    }
    if (close(fd) != 0)
        return 2;
    return 0;
}
