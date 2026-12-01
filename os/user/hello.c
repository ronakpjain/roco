#include "syscall.h"

/** @file
 * @brief Default-image hart 0 program.
 * Checks gethart(), yield(), invalid user buffers, and an unknown syscall
 * before printing its expected message.
 */

/* roco_cc needs an explicit bound for an initialized string array. */
static const char hello_message[19] = "hart 0 user hello\n";

/** Run the hart 0 checks and print the expected boot-test message.
 * @return 0 on success, or a nonzero failure code.
 */
int main(void) {
  if (gethart() != 0) {
    return 1;
  }

  if (yield() != 0) {
    return 2;
  }

  /* A null pointer is never valid user memory. */
  if (write(1, (const void *)0, 1) != -1) {
    return 3;
  }

  if (syscall(0x7fffffff, 0, 0) != -1) {
    return 4;
  }

  if (write(1, hello_message, sizeof(hello_message) - 1) !=
      (int)(sizeof(hello_message) - 1)) {
    return 5;
  }

  return 0;
}
