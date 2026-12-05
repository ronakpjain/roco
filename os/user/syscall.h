#ifndef USER_SYSCALL_H
#define USER_SYSCALL_H

/** @file
 * @brief User-mode system call numbers, wrappers, and address-space limits.
 * @defgroup user_syscalls User syscall ABI
 * The wrappers in `user/syscall.S` put a `SYS_*` number in `a7`, pass up
 * to four arguments in `a0`–`a3`, and issue `ecall`. The result is in `a0`.
 * Unknown syscall numbers return -1. Descriptors 0, 1, and 2 initially
 * refer to the console. Buffer pointers passed from user mode must refer
 * to the calling process's mapped user memory.
 * @{
 */

#define SYS_WRITE 1
#define SYS_READ 2
#define SYS_EXIT 3
#define SYS_YIELD 4
#define SYS_GETHART 5
#define SYS_READCHAR 6
#define SYS_OPEN 7
#define SYS_CLOSE 8
#define SYS_SEEK 9
#define SYS_STAT 10
#define SYS_FSTAT 11
#define SYS_UNLINK 12
#define SYS_MKDIR 13
#define SYS_RMDIR 14
#define SYS_RENAME 15
#define SYS_READDIR 16
#define SYS_FSINFO 17
#define SYS_CHDIR 18
#define SYS_GETCWD 19
#define SYS_GETPID 20
#define SYS_GETPPID 21
#define SYS_EXEC 22
#define SYS_SPAWN 23
#define SYS_SLEEP 24
#define SYS_KILL 25
#define SYS_UPTIME 26
#define SYS_SBRK 27
#define SYS_FG 28
#define SYS_RUN_JOB 30    ///< `(job ID, hart)` → 0, `JOB_BUSY`, or -1.
#define SYS_JOB_STATUS 31 ///< `(job ID)` → idle, active hart, or completion status.
#define SYS_SPAWNV 32     ///< `(path, hart, argv)` → slot, `JOB_BUSY`, or -1.
#define SYS_EXECV 33      ///< `(path, argv)` → replaces the calling program.
#define SYS_SPAWNFG 34    ///< `(path, hart, argv)` → foreground slot, JOB_BUSY, or -1.
#define SYS_REPLACE_FILE 35 ///< `(staged, path)` → publish a regular file or -1.
#define SYS_INSTALL 36      ///< `(packet, persist)` → warm boot, or a negative error.

/* Job syscalls are only available to hart 0 in the console image. */
#define JOB_IDLE 0
#define JOB_ACTIVE 1  /* Add the target hart number for an active slot. */
#define JOB_WORKER 1
#define JOB_COUNTDOWN 2
#define JOB_DONE 256  /* Completion is JOB_DONE plus the low 8 exit-status bits. */
#define JOB_FAULT 512 /* Fault is JOB_FAULT plus the exception cause. */
#define JOB_BUSY -2

/* open() flags. */
#define O_RDONLY 0x0
#define O_WRONLY 0x1
#define O_RDWR 0x2
#define O_CREAT 0x40
#define O_TRUNC 0x80
#define O_APPEND 0x100

/* seek() origins. */
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

/* stat() info words. */
#define STAT_TYPE 0
#define STAT_SIZE 1
#define STAT_INODE 2
#define STAT_BLOCKS 3
#define FS_FILE 1
#define FS_DIR 2
#define FS_DEV 3

/// Nonblocking console read has no data available; retry later.
#define SYS_AGAIN -2

/*
 * Default user virtual memory layout. A process using this layout gets 64 KiB
 * of address space; the kernel backs it with a private, contiguous 112 KiB
 * slab of SDRAM. Larger programs select the extended or builder layouts below.
 *
 *   0x00400000  text and read-only data   32 KiB, read/execute
 *   0x00408000  data and bss               8 KiB, read/write
 *   0x0040a000  heap                       8 KiB, read/write
 *   0x0040c000  guard page                      unmapped
 *   0x0040d000  stack                     12 KiB, read/write
 *   0x00410000  end of user space
 */
#define USER_BASE 0x00400000u
#define USER_TEXT_BYTES 0x8000u
#define USER_DATA_BASE 0x00408000u
#define USER_DATA_BYTES 0x2000u
#define USER_HEAP_BASE 0x0040a000u
#define USER_HEAP_BYTES 0x2000u
#define USER_GUARD_BASE 0x0040c000u
#define USER_STACK_BASE 0x0040d000u
#define USER_TOP 0x00410000u
#define USER_SLOT_BYTES 0x00010000u
#define USER_TEXT_PAGES 8u
#define USER_DATA_PAGES 2u
#define USER_HEAP_PAGES 2u
#define USER_STACK_PAGES 3u

/*
 * Extended process layout, selected by executable header flag 3. Programs
 * linked for this layout get a larger text window for native compilers while
 * retaining the same virtual base and page protections.
 *
 *   0x00400000  text and read-only data   64 KiB, read/execute
 *   0x00410000  data and bss              16 KiB, read/write
 *   0x00414000  heap                      16 KiB, read/write
 *   0x00418000  guard page                      unmapped
 *   0x00419000  stack                     12 KiB, read/write
 *   0x0041c000  end of user space
 */
#define USER_LARGE_BASE 0x00400000u
#define USER_LARGE_TEXT_BYTES 0x10000u
#define USER_LARGE_DATA_BASE 0x00410000u
#define USER_LARGE_DATA_BYTES 0x4000u
#define USER_LARGE_HEAP_BASE 0x00414000u
#define USER_LARGE_HEAP_BYTES 0x4000u
#define USER_LARGE_GUARD_BASE 0x00418000u
#define USER_LARGE_STACK_BASE 0x00419000u
#define USER_LARGE_TOP 0x0041c000u
#define USER_LARGE_SLOT_BYTES 0x0001c000u
#define USER_LARGE_TEXT_PAGES 16u
#define USER_LARGE_DATA_PAGES 4u
#define USER_LARGE_HEAP_PAGES 4u
#define USER_LARGE_STACK_PAGES 3u

/*
 * Builder process layout, selected by executable header flag 5 (valid plus
 * builder). Programs linked for this layout get a 512 KiB text window for the
 * native guest compiler while retaining the same virtual base and protection
 * rules as the smaller layouts.
 *
 *   0x00400000  text and read-only data  512 KiB, read/execute
 *   0x00480000  data and bss              64 KiB, read/write
 *   0x00490000  heap                     128 KiB, read/write
 *   0x004b0000  guard page                     unmapped
 *   0x004b1000  stack                     60 KiB, read/write
 *   0x004c0000  end of user space
 */
#define USER_BUILDER_BASE 0x00400000u
#define USER_BUILDER_TEXT_BYTES 0x00080000u
#define USER_BUILDER_DATA_BASE 0x00480000u
#define USER_BUILDER_DATA_BYTES 0x00010000u
#define USER_BUILDER_HEAP_BASE 0x00490000u
#define USER_BUILDER_HEAP_BYTES 0x00020000u
#define USER_BUILDER_GUARD_BASE 0x004b0000u
#define USER_BUILDER_STACK_BASE 0x004b1000u
#define USER_BUILDER_TOP 0x004c0000u
#define USER_BUILDER_SLOT_BYTES 0x000c0000u
#define USER_BUILDER_TEXT_PAGES 128u
#define USER_BUILDER_DATA_PAGES 16u
#define USER_BUILDER_HEAP_PAGES 32u
#define USER_BUILDER_STACK_PAGES 15u

/* Executable header flags: bit 0 marks a valid image, bit 1 selects the
   extended layout, and bit 2 selects the builder layout. Existing images
   therefore keep flag word 1; flags 1 and 3 retain their original ABI. */
#define USER_EXEC_FLAG_VALID 0x1u
#define USER_EXEC_FLAG_LARGE 0x2u
#define USER_EXEC_FLAG_BUILDER 0x4u

#ifndef ROCO_KERNEL
/** @brief Write bytes to a descriptor.
 *
 * @param fd File descriptor.
 * @param buffer Source buffer.
 * @param length Byte count.
 * @return Bytes written, or -1 on failure.
 */
int write(int fd, const void *buffer, int length);
/** @brief Read bytes from a descriptor.
 *
 * @param fd File descriptor.
 * @param buffer Destination buffer.
 * @param length Byte count.
 * @return Bytes read, 0 at EOF, SYS_AGAIN for empty console input, or -1 on failure.
 */
int read(int fd, void *buffer, int length);
/** @brief End the process with a status. Does not return.
 *
 * @param status Exit status.
 */
void exit(int status);
/** @brief Return the current hart id.
 *
 * @return 0 or 1.
 */
int gethart(void);
/** @brief Give up the rest of the current time slice.
 *
 * @return 0.
 */
int yield(void);
/** @brief Read one console byte without blocking.
 *
 * @return Next byte, or -1 when none is available or access is denied.
 */
int readchar(void);
/** @brief Open a path with O_* flags.
 *
 * @param path Path resolved from the working directory.
 * @param flags O_* open flags.
 * @return Descriptor, or -1 on failure.
 */
int open(const char *path, int flags);
/** @brief Close a descriptor.
 *
 * @param fd File descriptor.
 * @return 0 on success, or -1 on failure.
 */
int close(int fd);
/** @brief Set a file position.
 *
 * @param fd File descriptor.
 * @param offset Signed offset.
 * @param whence SEEK_SET, SEEK_CUR, or SEEK_END.
 * @return New offset, or -1 on failure.
 */
int seek(int fd, int offset, int whence);
/** @brief Fill stat words from a path.
 *
 * @param path Path to query.
 * @param info Destination for four STAT_* words.
 * @return 0 on success, or -1 on failure.
 */
int stat(const char *path, int *info);
/** @brief Fill stat words from an open descriptor.
 *
 * @param fd File descriptor.
 * @param info Destination for four STAT_* words.
 * @return 0 on success, or -1 on failure.
 */
int fstat(int fd, int *info);
/** @brief Remove a file by path.
 *
 * @param path File path.
 * @return 0 on success, or -1 on failure.
 */
int unlink(const char *path);
/** @brief Create a directory.
 *
 * @param path New directory path.
 * @return 0 on success, or -1 on failure.
 */
int mkdir(const char *path);
/** @brief Remove an empty directory.
 *
 * @param path Directory path.
 * @return 0 on success, or -1 on failure.
 */
int rmdir(const char *path);
/** @brief Move an entry to a new path.
 *
 * @param from Existing path.
 * @param to Destination path.
 * @return 0 on success, or -1 on failure.
 */
int rename(const char *from, const char *to);
/** @brief Atomically move a staged regular file to a new or existing path.
 * Open descriptors for an existing destination keep their inode and see
 * the new contents. Close descriptors to the staged file before publishing.
 * @return 0 on success, or -1 with both paths unchanged on failure.
 */
int replace_file(const char *staged, const char *path);
/** @brief Read one directory entry by index.
 *
 * @param fd Directory descriptor.
 * @param index Zero-based entry index.
 * @param name Destination name buffer.
 * @param capacity Destination capacity.
 * @return Entry type, 0 at the end, or -1 on failure.
 */
int readdir(int fd, int index, char *name, int capacity);
/** @brief Query filesystem capacity.
 *
 * @param info Destination for total/free block and inode words.
 * @return 0 on success, or -1 on failure.
 */
int fsinfo(int *info);
/** @brief Set the working directory.
 *
 * @param path Directory path.
 * @return 0 on success, or -1 on failure.
 */
int chdir(const char *path);
/** @brief Copy the absolute working directory.
 *
 * @param buffer Destination buffer.
 * @param capacity Destination capacity including the NUL.
 * @return 0 on success, or -1 on failure.
 */
int getcwd(char *buffer, int capacity);
/** @brief Return the calling process id.
 *
 * @return Process id.
 */
int getpid(void);
/** @brief Return the parent process id.
 *
 * @return 0; parent ids are not tracked.
 */
int getppid(void);
/** @brief Replace the current program.
 *
 * @param path Executable path.
 * @return -1 on failure; success does not return.
 */
int exec(const char *path);
/** @brief Launch a program on a hart.
 *
 * @param path Executable path.
 * @param hart Target hart (0 or 1).
 * @return Job slot, JOB_BUSY, or -1.
 */
int spawn(const char *path, int hart);
/** @brief Launch a program with an argument vector on a hart.
 *
 * @param path Executable path.
 * @param hart Target hart (0 or 1).
 * @param argv NULL-terminated argument vector, or NULL for `argv[0] = path`.
 * @return Job slot, JOB_BUSY, or -1.
 */
int spawnv(const char *path, int hart, const char *const argv[]);
/** @brief Replace the current program with an argument vector.
 *
 * @param path Executable path.
 * @param argv NULL-terminated argument vector, or NULL for `argv[0] = path`.
 * @return -1 on failure; success does not return.
 */
int execv(const char *path, const char *const argv[]);
/** @brief Launch a foreground program with an argument vector.
 *
 * Ownership of the console is transferred before the job becomes runnable,
 * so the child may use stdin/stdout immediately and need not be followed by
 * a separate fg() call. Input via readchar() remains limited to hart 0.
 *
 * @param path Executable path.
 * @param hart Target hart (0 or 1).
 * @param argv NULL-terminated argument vector, or NULL for `argv[0] = path`.
 * @return Job slot, JOB_BUSY, or -1.
 */
int spawnfg(const char *path, int hart, const char *const argv[]);
/** @brief Suspend the calling task for a number of timer ticks.
 *
 * @param ticks Minimum sleep in mtime ticks.
 * @return 0.
 */
int sleep(unsigned ticks);
/** @brief Stop a job by process id.
 *
 * @param pid Process id (2 or 3).
 * @return 0 on success, or -1 on failure.
 */
int kill(int pid);
/** @brief Return the low 32 bits of the hardware timer.
 *
 * @return Ticks since reset.
 */
unsigned uptime(void);
/// Adjust the program break within the heap region; return the old break or `(void *)-1`.
void *sbrk(int increment);
/** @brief Give the console to a running job slot.
 *
 * @param slot Job slot index.
 * @return 0 on success, or -1 on failure.
 */
int fg(int slot);

/** @brief Issue a raw two-argument syscall.
 *
 * @param number Syscall number.
 * @param arg0 First argument.
 * @param arg1 Second argument.
 * @return Raw result from a0.
 */
int syscall(int number, int arg0, int arg1);
/** @brief Issue a raw three-argument syscall.
 *
 * @param number Syscall number.
 * @param arg0 First argument.
 * @param arg1 Second argument.
 * @param arg2 Third argument.
 * @return Raw result from a0.
 */
int syscall3(int number, int arg0, int arg1, int arg2);

/* Prefixed aliases for callers that do not want short global names. */
/** @brief Prefixed alias for write(). @copydoc write */
int sys_write(int fd, const void *buffer, int length);
/** @brief Prefixed alias for read(). @copydoc read */
int sys_read(int fd, void *buffer, int length);
/** @brief Prefixed alias for exit(). @copydoc exit */
void sys_exit(int status);
/** @brief Prefixed alias for gethart(). @copydoc gethart */
int sys_gethart(void);
/** @brief Prefixed alias for yield(). @copydoc yield */
int sys_yield(void);
/** @brief Prefixed alias for readchar(). @copydoc readchar */
int sys_readchar(void);
/** @brief Prefixed alias for syscall(). @copydoc syscall */
int sys_call(int number, int arg0, int arg1);
/** @brief Prefixed alias for open(). @copydoc open */
int sys_open(const char *path, int flags);
/** @brief Prefixed alias for close(). @copydoc close */
int sys_close(int fd);
/** @brief Prefixed alias for seek(). @copydoc seek */
int sys_seek(int fd, int offset, int whence);
/** @brief Prefixed alias for stat(). @copydoc stat */
int sys_stat(const char *path, int *info);
/** @brief Prefixed alias for fstat(). @copydoc fstat */
int sys_fstat(int fd, int *info);
/** @brief Prefixed alias for unlink(). @copydoc unlink */
int sys_unlink(const char *path);
/** @brief Prefixed alias for mkdir(). @copydoc mkdir */
int sys_mkdir(const char *path);
/** @brief Prefixed alias for rmdir(). @copydoc rmdir */
int sys_rmdir(const char *path);
/** @brief Prefixed alias for rename(). @copydoc rename */
int sys_rename(const char *from, const char *to);
/** @brief Prefixed alias for readdir(). @copydoc readdir */
int sys_readdir(int fd, int index, char *name, int capacity);
/** @brief Prefixed alias for fsinfo(). @copydoc fsinfo */
int sys_fsinfo(int *info);
/** @brief Prefixed alias for chdir(). @copydoc chdir */
int sys_chdir(const char *path);
/** @brief Prefixed alias for getcwd(). @copydoc getcwd */
int sys_getcwd(char *buffer, int capacity);
/** @brief Prefixed alias for getpid(). @copydoc getpid */
int sys_getpid(void);
/** @brief Prefixed alias for getppid(). @copydoc getppid */
int sys_getppid(void);
/** @brief Prefixed alias for exec(). @copydoc exec */
int sys_exec(const char *path);
/** @brief Prefixed alias for spawn(). @copydoc spawn */
int sys_spawn(const char *path, int hart);
/** @brief Prefixed alias for spawnv(). @copydoc spawnv */
int sys_spawnv(const char *path, int hart, const char *const argv[]);
/** @brief Prefixed alias for execv(). @copydoc execv */
int sys_execv(const char *path, const char *const argv[]);
/** @brief Prefixed alias for spawnfg(). @copydoc spawnfg */
int sys_spawnfg(const char *path, int hart, const char *const argv[]);
/** @brief Prefixed alias for sleep(). @copydoc sleep */
int sys_sleep(unsigned ticks);
/** @brief Prefixed alias for kill(). @copydoc kill */
int sys_kill(int pid);
/** @brief Prefixed alias for uptime(). @copydoc uptime */
unsigned sys_uptime(void);
void *sys_sbrk(int increment);
/** @brief Prefixed alias for fg(). @copydoc fg */
int sys_fg(int slot);

#endif
/** @} */

#endif
