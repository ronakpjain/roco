#ifndef KERNEL_FS_H
#define KERNEL_FS_H

/** @file
 * @brief Kernel-facing inode, path, and block-accounting API.
 * @defgroup kernel_fs Kernel RAM filesystem
 * The data arena in SDRAM holds contiguous 512-byte extents; inode
 * metadata and the block bitmap live in kernel BSS. Inode 0 is the root.
 * Paths beginning with `/` start at the root; other paths start at `cwd`.
 * Most path and I/O calls return a nonnegative result or a negative
 * `FS_E*` value. These are kernel errors, not the user syscall ABI.
 * @{
 */

#define FS_TYPE_FREE 0
#define FS_TYPE_FILE 1
#define FS_TYPE_DIR 2

#define FS_EBAD (-1)
#define FS_ENOENT (-2)
#define FS_ENOTDIR (-3)
#define FS_EEXIST (-4)
#define FS_ENOSPC (-5)
#define FS_EINVAL (-6)
#define FS_ENOTEMPTY (-7)
#define FS_EISDIR (-8)
#define FS_EROFS (-9)

#define FS_MAX_NAME 24u
#define FS_MAX_PATH 96u
#define FS_BLOCK_SIZE 512u

#ifndef FS_OPEN_FLAGS
#define FS_OPEN_FLAGS
#define FS_O_RDONLY 0x0u
#define FS_O_WRONLY 0x1u
#define FS_O_RDWR 0x2u
#define FS_O_CREAT 0x40u
#define FS_O_TRUNC 0x80u
#define FS_O_APPEND 0x100u
#endif

/** Mount a packed rootfs before starting either user program.
 * Each entry has four words: byte offset into `names`, type, byte size,
 * and word-aligned byte offset into `data`. Entries are visited in order,
 * so each parent directory must precede its children.
 * @return 0 on success, or the 1-based index where the mount stopped.
 */
int fs_init(const unsigned *count, const unsigned *entries,
            const char *names, const unsigned *data);
/// Resolve a path to an inode number.
int fs_lookup_path(int cwd, const char *path);
/// Resolve a path and apply create or truncate flags; return the inode, not an fd.
int fs_open_path(int cwd, const char *path, unsigned flags);
/// Create an inode at an unused path, optionally with a file payload.
int fs_create_path(int cwd, const char *path, int type,
                   const void *data, unsigned len);
/// Remove a file and release its blocks.
int fs_unlink_path(int cwd, const char *path);
/// Remove an empty directory other than the root.
int fs_rmdir_path(int cwd, const char *path);
/// Move an inode to an unused destination path without changing its number.
int fs_rename_path(int cwd, const char *from, const char *to);
/// Read from byte offset `off`. Return bytes copied, or zero at EOF.
int fs_read(int ino, unsigned off, void *buffer, unsigned len);
/// Write `len` bytes at byte offset `off`, growing the extent if needed.
int fs_write(int ino, unsigned off, const void *buffer, unsigned len);
/// Copy the zero-based directory entry's name; return its type, or 0 at end.
int fs_readdir(int ino, unsigned index, char *name, unsigned cap);
/// Fill four words: type, size in bytes, inode number, and allocated blocks.
int fs_stat(int ino, unsigned *info);
/// Reconstruct an absolute path. `cap` includes the terminating NUL.
int fs_cwd_path(int ino, char *buffer, unsigned cap);
/// Copy the inode's basename without taking the filesystem lock.
int fs_name(int ino, char *buffer, unsigned cap);
/// Return the inode's type without taking the filesystem lock.
int fs_type(int ino);
/// Return the inode's size in bytes without taking the filesystem lock.
int fs_size(int ino);
/// Empty a file and release its blocks without removing the inode.
int fs_truncate(int ino);

/** Acquire the filesystem spinlock for compound operations.
 * The lock is not recursive. Do not call operations that acquire it while
 * holding it; use the `_locked` variants below instead.
 */
void fs_lock(void);
/// Release the filesystem spinlock.
void fs_unlock(void);
/// Resolve a path with the filesystem lock already held.
int fs_lookup_locked(int cwd, const char *path);
/// Read a file with the filesystem lock already held.
int fs_read_locked(int ino, unsigned off, void *buffer, unsigned len);
/// Query the inode type with the filesystem lock already held.
int fs_type_locked(int ino);
/// Query the inode size with the filesystem lock already held.
int fs_size_locked(int ino);

/// Total number of data blocks in the arena.
unsigned fs_total_blocks(void);
/// Currently free blocks; the query does not acquire the lock.
unsigned fs_free_blocks(void);
/// Total number of inodes, including the root.
unsigned fs_total_inodes(void);
/// Currently free inodes; the query does not acquire the lock.
unsigned fs_free_inodes(void);
/** @} */

#endif
