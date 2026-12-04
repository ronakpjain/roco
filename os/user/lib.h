#ifndef USER_LIB_H
#define USER_LIB_H

#include "syscall.h"

/** @file
 * @brief Freestanding user runtime: strings, printing, I/O, and heap.
 * @defgroup user_runtime User runtime
 * These helpers are linked into every bundled user program. They use only
 * the syscall wrappers in `user/syscall.h` and never touch kernel state.
 * @{
 */

/* Freestanding C helpers shared by the bundled user programs. */

/** @brief Return the length of a string.
 *
 * @param s NUL-terminated string.
 * @return Length in bytes.
 */
unsigned strlen(const char *s);
/** @brief Compare two strings.
 *
 * @param a First string.
 * @param b Second string.
 * @return Negative, zero, or positive like the C library.
 */
int strcmp(const char *a, const char *b);
/** @brief Compare up to `n` bytes of two strings.
 *
 * @param a First string.
 * @param b Second string.
 * @param n Maximum byte count.
 * @return Negative, zero, or positive like the C library.
 */
int strncmp(const char *a, const char *b, unsigned n);
/** @brief Copy a string.
 *
 * @param dst Destination buffer.
 * @param src Source string.
 * @return Destination pointer.
 */
char *strcpy(char *dst, const char *src);
/** @brief Copy a string and zero-pad to `n` bytes.
 *
 * @param dst Destination buffer.
 * @param src Source string.
 * @param n Destination byte count.
 * @return Destination pointer.
 */
char *strncpy(char *dst, const char *src, unsigned n);
/** @brief Append a string.
 *
 * @param dst Destination buffer.
 * @param src String to append.
 * @return Destination pointer.
 */
char *strcat(char *dst, const char *src);
/** @brief Find a byte in a string.
 *
 * @param s NUL-terminated string.
 * @param c Byte to find.
 * @return Pointer to the byte, or 0 when absent.
 */
char *strchr(const char *s, int c);
/** @brief Copy bytes.
 *
 * @param dst Destination buffer.
 * @param src Source buffer.
 * @param n Byte count.
 * @return Destination pointer.
 */
void *memcpy(void *dst, const void *src, unsigned n);
/** @brief Fill bytes.
 *
 * @param dst Destination buffer.
 * @param value Byte value.
 * @param n Byte count.
 * @return Destination pointer.
 */
void *memset(void *dst, int value, unsigned n);
/** @brief Parse a decimal integer.
 *
 * @param s NUL-terminated decimal string.
 * @return Parsed value, or 0 when no digits are present.
 */
int atoi(const char *s);
/** @brief Parse a decimal integer from a bounded span.
 *
 * @param s Decimal text.
 * @param n Maximum character count.
 * @return Parsed value, or 0 when no digits are present.
 */
int atoi_span(const char *s, unsigned n);

/** @brief Write a string to descriptor 1.
 *
 * @param s NUL-terminated string.
 * @return Bytes written, or -1 on failure.
 */
int print(const char *s);
/** @brief Write a signed decimal integer.
 *
 * @param value Value to print.
 * @return Bytes written, or -1 on failure.
 */
int print_num(int value);
/** @brief Write an unsigned decimal integer.
 *
 * @param value Value to print.
 * @return Bytes written, or -1 on failure.
 */
int print_unum(unsigned value);
/** @brief Write a 32-bit value in hexadecimal.
 *
 * @param value Value to print.
 * @return Bytes written, or -1 on failure.
 */
int print_hex(unsigned value);

/** @brief Write all bytes, retrying SYS_AGAIN.
 *
 * @param fd File descriptor.
 * @param buffer Source buffer.
 * @param length Byte count.
 * @return Bytes written, or -1 when none could be written.
 */
int write_all(int fd, const void *buffer, unsigned length);
/** @brief Read one byte, retrying SYS_AGAIN.
 *
 * @param fd File descriptor.
 * @return Byte value, -1 at EOF, or an error code.
 */
int read_byte(int fd);
/** @brief Read one line into a buffer.
 *
 * @param fd File descriptor.
 * @param buffer Destination buffer.
 * @param capacity Destination capacity in bytes.
 * @return Line length, or -1 at end of input.
 */
int read_line(int fd, char *buffer, int capacity);

#define TEMP_DIR_CAP 16
/** @brief Create a private temporary directory for staging files.
 * @param path Receives the path; must hold at least TEMP_DIR_CAP bytes.
 * @return 0 on success, or -1 without a directory on failure.
 */
int make_temp_dir(char *path);

/** @brief Allocate a block from the process heap.
 *
 * @param n Requested byte count.
 * @return Aligned pointer, or 0 on failure.
 */
void *malloc(unsigned n);
/** @brief Return a block to the heap free list.
 *
 * @param p Pointer from malloc(), or 0.
 */
void free(void *p);
/** @brief Allocate and zero an array.
 *
 * @param elements Element count.
 * @param size Element size in bytes.
 * @return Zeroed pointer, or 0 on failure.
 */
void *calloc(unsigned elements, unsigned size);

/** @} */

#endif
