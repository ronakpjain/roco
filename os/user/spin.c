#include "syscall.h"

/** @file
 * @brief Console-image job that yields forever.
 * Exercises `kill` and `wait` without a timing race.
 */

/** Yield until killed.
 * @return Never returns.
 */
int main(void)
{
    for (;;)
        yield();
    return 0;
}
