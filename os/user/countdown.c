#include "syscall.h"

/** @file
 * @brief Console-image countdown job.
 * Burns CPU between steps without syscalls so the timer must preempt it for
 * another job to run. Prints to the console only when it owns the console.
 */

/* Deliberately make no syscalls here: another job needs a timer tick to run. */
/** Burn a fixed amount of CPU work.
 * @return 1 when the arithmetic completed as expected.
 */
static int pause(void)
{
    unsigned i;
    unsigned sum = 0;
    for (i = 0; i < 3000u; ++i)
        sum += i;
    return sum == 4498500u;
}

/** Print 3, 2, 1, done with CPU burns between steps.
 * @return 0 on success, or 2 when the arithmetic check fails.
 */
int main(void)
{
    if (gethart() == 0)
        write(1, "countdown: hart 0\n", 18);
    write(1, "countdown: 3\n", 13);
    if (!pause())
        return 2;
    write(1, "countdown: 2\n", 13);
    if (!pause())
        return 2;
    write(1, "countdown: 1\n", 13);
    if (!pause())
        return 2;
    write(1, "countdown: done\n", 16);
    return 0;
}
