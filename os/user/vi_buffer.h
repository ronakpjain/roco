#ifndef VI_BUFFER_H
#define VI_BUFFER_H

/** @file
 * @brief Vim-like text buffer, file I/O, and undo history.
 * @defgroup vi_buffer Text buffer
 * The editor owns one document in `vi_text`. `vi_len` is authoritative and
 * `vi_text[vi_len]` is kept NUL-terminated. Offsets are byte offsets in
 * `[0, vi_len]`; `vi_cursor` is a byte offset as well. `vi_dirty` is nonzero
 * when the document differs from the last successful load or save.
 *
 * The buffer stores at most `VI_CAP` bytes. Files larger than that fail to
 * load, and a replace that would grow past it fails without changing text.
 * Load and save are the only functions that touch the filesystem. A missing
 * file with an existing parent directory loads as a new empty document.
 * @{
 */

/// Maximum document size in bytes. One extra byte holds the NUL sentinel.
#define VI_CAP 4096

/* The implementation defines these before any extern declaration so
   roco_cc emits global rather than local symbols for the exported state. */
#ifndef VI_BUFFER_IMPLEMENTATION
/// NUL-terminated document bytes; `vi_text[vi_len]` is always zero.
extern char vi_text[VI_CAP + 1];
/// Number of bytes in the document, from 0 through `VI_CAP`.
extern int vi_len;
/// Cursor byte offset in `[0, vi_len]`.
extern int vi_cursor;
/// Nonzero when the document has unsaved changes.
extern int vi_dirty;
#endif

/** @brief Start a new empty document and reset undo history. */
void vi_init(void);

/** @brief Load a file into the document.
 *
 * A null or empty path, or a missing file under an existing directory, opens
 * a new empty document. Files larger than `VI_CAP`, directories, invalid
 * paths, and read errors return -1 and leave the current document unchanged.
 * A successful load resets the cursor, dirty flag, and undo history.
 *
 * @param path Path resolved from the working directory.
 * @return 0 on success, or -1 on error.
 */
int vi_load(const char *path);

/** @brief Save the document to a file.
 *
 * The save is staged in a private directory and published with rename where
 * the filesystem permits. The kernel's rename does not replace an existing
 * entry, so an existing target is first renamed aside and restored if
 * publication fails. A failure never truncates the target in place.
 *
 * New and empty documents gain a final LF when they are nonempty and lack
 * one, matching Vim's default. A file loaded without a final LF keeps that
 * state and is saved byte-for-byte unless edited. Saving clears `vi_dirty`.
 *
 * @param path Destination path.
 * @return 0 on success, or -1 on error.
 */
int vi_save(const char *path);

/** @brief Splice text into the document.
 *
 * Replaces `[start, end)` with `count` bytes from `text`. The cursor is
 * adjusted so it remains in range: offsets after the range move by the
 * length change, and offsets inside it go to the end of the inserted text.
 * The inserted bytes may alias `vi_text`; a zero-length no-op succeeds.
 *
 * @param start First replaced byte.
 * @param end One past the last replaced byte.
 * @param text Replacement bytes, or null when `count` is zero.
 * @param count Replacement byte count.
 * @return 0 on success, or -1 for invalid bounds, capacity overflow, or
 * unavailable history storage.
 */
int vi_replace(int start, int end, const char *text, int count);

/** @brief Begin one undoable change group.
 *
 * All `vi_replace` calls until `vi_end_change` form one undo step, which is
 * how an insert session is undone with a single `u`. The group is folded into
 * one aggregate edit; typing does not consume one history entry per key.
 * Nested begins fail and leave the open group untouched.
 *
 * @return 0 on success, or -1 when a group is already open or history
 * storage cannot be allocated.
 */
int vi_begin_change(void);

/** @brief Finish the current undoable change group.
 *
 * Closing an empty or net-zero group records no history entry. A group whose
 * aggregate cannot be stored is still closed; its edits remain in the
 * document but are not undoable as a unit.
 *
 * @return 0 after closing a group, or -1 when no group is open.
 */
int vi_end_change(void);

/** @brief Undo the most recent edit or change group.
 *
 * The cursor moves to the start of the replayed edit. Undo fails while a
 * change group is open.
 *
 * @return 0 on success, or -1 when there is nothing to undo.
 */
int vi_undo(void);

/** @brief Redo the most recently undone edit or change group.
 *
 * The cursor moves to the start of the replayed edit. Redo fails while a
 * change group is open.
 *
 * @return 0 on success, or -1 when there is nothing to redo.
 */
int vi_redo(void);

/** @brief Find the first byte of the line containing an offset.
 *
 * Offsets outside the document are clamped.
 *
 * @param at Byte offset.
 * @return Byte offset of the line start.
 */
int vi_line_start(int at);

/** @brief Find the end of the line containing an offset.
 *
 * The returned offset is the LF byte or `vi_len`; it never includes the LF.
 * Offsets outside the document are clamped.
 *
 * @param at Byte offset.
 * @return Byte offset of the line end.
 */
int vi_line_end(int at);

/** @} */

#endif
