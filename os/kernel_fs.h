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
#define FS_RAM_BASE 0x10400000u ///< Supervisor-only SDRAM arena.
#define FS_IMAGE_WORDS 98304u   ///< Maximum packed rootfs data (384 KiB).

#ifndef FS_OPEN_FLAGS
#define FS_OPEN_FLAGS
#define FS_O_RDONLY 0x0u
#define FS_O_WRONLY 0x1u
#define FS_O_RDWR 0x2u
#define FS_O_CREAT 0x40u
#define FS_O_TRUNC 0x80u
#define FS_O_APPEND 0x100u
#endif

/** @brief Mount a packed rootfs before starting either user program.
 * Each entry has four words: byte offset into `names`, type, byte size,
 * and word-aligned byte offset into `data`. Entries are visited in order,
 * so each parent directory must precede its children.
 *
 * @param count Number of packed entries.
 * @param entries Four words per entry.
 * @param names Packed NUL-terminated paths.
 * @param data Packed file payloads.
 * @return 0 on success, or the 1-based index where the mount stopped.
 */
int fs_init(const unsigned *count, const unsigned *entries,
            const char *names, const unsigned *data);
/** @brief Resolve a path to an inode number.
 *
 * @param cwd Working directory inode.
 * @param path Absolute or relative path.
 * @return Inode number, or a negative FS_E* value.
 */
int fs_lookup_path(int cwd, const char *path);
/** @brief Resolve a path and apply open flags.
 *
 * @param cwd Working directory inode.
 * @param path Absolute or relative path.
 * @param flags FS_O_* open flags.
 * @return Inode number, or a negative FS_E* value.
 */
int fs_open_path(int cwd, const char *path, unsigned flags);
/** @brief Create an inode at an unused path.
 *
 * @param cwd Working directory inode.
 * @param path New path.
 * @param type FS_TYPE_FILE or FS_TYPE_DIR.
 * @param payload Optional file contents.
 * @param len Payload byte count.
 * @return New inode, or a negative FS_E* value.
 */
int fs_create_path(int cwd, const char *path, int type,
                   const void *payload, unsigned len);
/** @brief Remove a file and release its blocks.
 *
 * @param cwd Working directory inode.
 * @param path File path.
 * @return 0 on success, or a negative FS_E* value.
 */
int fs_unlink_path(int cwd, const char *path);
/** @brief Remove an empty directory other than the root.
 *
 * @param cwd Working directory inode.
 * @param path Directory path.
 * @return 0 on success, or a negative FS_E* value.
 */
int fs_rmdir_path(int cwd, const char *path);
/** @brief Move an inode to an unused destination path.
 *
 * @param cwd Working directory inode.
 * @param from Existing path.
 * @param to Destination path.
 * @return 0 on success, or a negative FS_E* value.
 */
int fs_rename_path(int cwd, const char *from, const char *to);
/** @brief Atomically publish a staged regular file, replacing existing bytes. */
int fs_replace_path(int cwd, const char *from, const char *to);
/** @brief Read bytes from a file.
 *
 * @param ino File inode.
 * @param off Byte offset.
 * @param buffer Destination buffer.
 * @param len Byte count.
 * @return Bytes copied, 0 at EOF, or a negative FS_E* value.
 */
int fs_read(int ino, unsigned off, void *buffer, unsigned len);
/** @brief Write bytes to a file, growing its extent if needed.
 *
 * @param ino File inode.
 * @param off Byte offset.
 * @param buffer Source buffer.
 * @param len Byte count.
 * @return Bytes written, or a negative FS_E* value.
 */
int fs_write(int ino, unsigned off, const void *buffer, unsigned len);
/** @brief Read one zero-based directory entry.
 *
 * @param ino Directory inode.
 * @param index Zero-based entry index.
 * @param name Receives the entry name.
 * @param cap Capacity of `name`.
 * @return Entry type, 0 at the end, or a negative FS_E* value.
 */
int fs_readdir(int ino, unsigned index, char *name, unsigned cap);
/** @brief Fill four words describing an inode.
 *
 * @param ino Inode number.
 * @param info Receives type, size, inode, and blocks.
 * @return 0 on success, or a negative FS_E* value.
 */
int fs_stat(int ino, unsigned *info);
/** @brief Reconstruct an absolute path for a directory inode.
 *
 * @param ino Directory inode.
 * @param buffer Destination buffer.
 * @param cap Destination capacity including the NUL.
 * @return 0 on success, or a negative FS_E* value.
 */
int fs_cwd_path(int ino, char *buffer, unsigned cap);
/** @brief Copy an inode basename without taking the lock.
 *
 * @param ino Inode number.
 * @param buffer Destination buffer.
 * @param cap Destination capacity.
 * @return 0 on success, or a negative FS_E* value.
 */
int fs_name(int ino, char *buffer, unsigned cap);
/** @brief Return an inode type without taking the lock.
 *
 * @param ino Inode number.
 * @return FS_TYPE_FILE, FS_TYPE_DIR, or a negative FS_E* value.
 */
int fs_type(int ino);
/** @brief Return an inode size without taking the lock.
 *
 * @param ino Inode number.
 * @return Size in bytes, or a negative FS_E* value.
 */
int fs_size(int ino);
/** @brief Empty a file and release its blocks.
 *
 * @param ino File inode.
 * @return 0 on success, or a negative FS_E* value.
 */
int fs_truncate(int ino);

/** @brief Acquire the filesystem spinlock for compound operations.
 * The lock is not recursive. Do not call operations that acquire it while
 * holding it; use the `_locked` variants below instead.
 */
void fs_lock(void);
/** @brief Release the filesystem spinlock.
 */
void fs_unlock(void);
/** @brief Resolve a path with the filesystem lock already held.
 *
 * @param cwd Working directory inode.
 * @param path Absolute or relative path.
 * @return Inode number, or a negative FS_E* value.
 */
int fs_lookup_locked(int cwd, const char *path);
/** @brief Read bytes with the filesystem lock already held.
 *
 * @param ino File inode.
 * @param off Byte offset.
 * @param buffer Destination buffer.
 * @param len Byte count.
 * @return Bytes copied, 0 at EOF, or a negative FS_E* value.
 */
int fs_read_locked(int ino, unsigned off, void *buffer, unsigned len);
/** @brief Return an inode type with the lock already held.
 *
 * @param ino Inode number.
 * @return FS_TYPE_FILE, FS_TYPE_DIR, or a negative FS_E* value.
 */
int fs_type_locked(int ino);
/** @brief Return an inode size with the lock already held.
 *
 * @param ino Inode number.
 * @return Size in bytes, or a negative FS_E* value.
 */
int fs_size_locked(int ino);

/** @brief Return the number of data blocks in the arena.
 *
 * @return Total block count.
 */
unsigned fs_total_blocks(void);
/** @brief Return the number of free data blocks.
 *
 * @return Free block count.
 */
unsigned fs_free_blocks(void);
/** @brief Return the inode capacity, including the root.
 *
 * @return Total inode count.
 */
unsigned fs_total_inodes(void);
/** @brief Return the number of unused non-root inodes.
 *
 * @return Free inode count.
 */
unsigned fs_free_inodes(void);
/** @} */

#endif
