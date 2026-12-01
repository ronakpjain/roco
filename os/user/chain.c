#include "syscall.h"

/** @file
 * @brief Console-image exec() test.
 * Records a marker file, then replaces itself with `/bin/worker`, keeping
 * the job slot and descriptors.
 */

/** Write the marker and exec `/bin/worker`.
 * @return 0 only if exec unexpectedly returns; otherwise a failure code.
 */
int main(void)
{
    int fd = open("/tmp/chained.txt", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0)
        return 1;
    if (write(fd, "chained\n", 8) != 8)
        return 2;
    if (close(fd) != 0)
        return 3;
    if (exec("/bin/worker") != 0)
        return 4;
    return 5;
}
