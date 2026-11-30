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
 * User virtual memory layout. A process gets 64 KiB of address space;
 * the kernel backs it with a private, contiguous 64 KiB slab of SDRAM.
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

/// Write bytes to a descriptor; return the byte count or -1.
int write(int fd, const void *buffer, int length);
/// Read bytes, returning a count, 0 at EOF, `SYS_AGAIN` on empty console, or -1.
int read(int fd, void *buffer, int length);
/// End the process with `status`. Does not return.
void exit(int status);
/// Return the current hart ID (0 or 1).
int gethart(void);
/// Voluntarily give up the remainder of the current time slice.
int yield(void);
/// Return a console byte, or -1 if no byte is available or access is denied.
int readchar(void);
/// Open a path with the given `O_*` flags; return a descriptor or -1.
int open(const char *path, int flags);
/// Close a descriptor; return 0 or -1.
int close(int fd);
/// Set the file position relative to `whence`; return the new offset or -1.
int seek(int fd, int offset, int whence);
/// Fill four `STAT_*` words from a path; return 0 or -1.
int stat(const char *path, int *info);
/// Fill four `STAT_*` words from an open descriptor; return 0 or -1.
int fstat(int fd, int *info);
/// Remove a file by path; return 0 or -1.
int unlink(const char *path);
/// Create a directory; return 0 or -1.
int mkdir(const char *path);
/// Remove an empty directory; return 0 or -1.
int rmdir(const char *path);
/// Move an entry to a new path; return 0 or -1.
int rename(const char *from, const char *to);
/// Copy a directory entry name; return `FS_FILE`, `FS_DIR`, 0 at end, or -1.
int readdir(int fd, int index, char *name, int capacity);
/// Fill four words: total blocks, free blocks, total inodes, free inodes.
int fsinfo(int *info);
/// Set the calling process's working directory; return 0 or -1.
int chdir(const char *path);
/// Copy the absolute working directory. `capacity` includes the NUL.
int getcwd(char *buffer, int capacity);
/// Return the calling process's PID.
int getpid(void);
/// Return 0; the kernel does not track parent PIDs.
int getppid(void);
/// Replace the current program; return -1 on failure.
int exec(const char *path);
/// Launch a program on a hart; return a slot, `JOB_BUSY`, or -1.
int spawn(const char *path, int hart);
/// Suspend the console-image task for `ticks` timer ticks.
int sleep(unsigned ticks);
/// Stop a scheduled job by PID; return 0 or -1.
int kill(int pid);
/// Return the low 32 bits of the hardware timer, in ticks.
unsigned uptime(void);
/// Adjust the program break within the heap region; return the old break or `(void *)-1`.
void *sbrk(int increment);
/// Give the console to a running job slot; return 0 or -1.
int fg(int slot);

/// Issue a raw syscall with two arguments.
int syscall(int number, int arg0, int arg1);
/// Issue a raw syscall with three arguments.
int syscall3(int number, int arg0, int arg1, int arg2);
/** @} */

/* Prefixed aliases for callers that do not want short global names. */
int sys_write(int fd, const void *buffer, int length);
int sys_read(int fd, void *buffer, int length);
void sys_exit(int status);
int sys_gethart(void);
int sys_yield(void);
int sys_readchar(void);
int sys_call(int number, int arg0, int arg1);
int sys_open(const char *path, int flags);
int sys_close(int fd);
int sys_seek(int fd, int offset, int whence);
int sys_stat(const char *path, int *info);
int sys_fstat(int fd, int *info);
int sys_unlink(const char *path);
int sys_mkdir(const char *path);
int sys_rmdir(const char *path);
int sys_rename(const char *from, const char *to);
int sys_readdir(int fd, int index, char *name, int capacity);
int sys_fsinfo(int *info);
int sys_chdir(const char *path);
int sys_getcwd(char *buffer, int capacity);
int sys_getpid(void);
int sys_getppid(void);
int sys_exec(const char *path);
int sys_spawn(const char *path, int hart);
int sys_sleep(unsigned ticks);
int sys_kill(int pid);
unsigned sys_uptime(void);
void *sys_sbrk(int increment);
int sys_fg(int slot);

#endif
