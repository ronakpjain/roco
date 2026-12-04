#define VI_BUFFER_IMPLEMENTATION
#include "vi_buffer.h"
#include "lib.h"

/** @file
 * @brief Vim-like text buffer, file I/O, and undo history.
 * @ingroup vi_buffer
 * The document is a single global byte array so the freestanding roco_cc
 * subset can compile it: that compiler has no struct or enum support. Undo
 * metadata is one flat int array and the saved byte pool is a separate heap
 * block. Both are allocated on first use.
 */

/* Filesystem capacities enforced by the kernel path and name limits. */
#define VI_PATH_CAP 96
#define VI_NAME_CAP 24

/* Number of undo entries and bytes reserved for redo data. */
#define VI_HISTORY_EDITS 64
#define VI_HISTORY_BYTES (VI_CAP + 512)

/* Stack-friendly staging for aliased edits and replay swaps. */
#define VI_SCRATCH 1024

/* Four words per edit: start, removed, inserted, and byte-pool offset. */
#define VI_META_WORDS 4

char vi_text[VI_CAP + 1];
int vi_len;
int vi_cursor;
int vi_dirty;

static char vi_scratch[VI_SCRATCH];
static int *vi_meta;
static char *vi_bytes;
static int history_len;
static int history_pos;
static int saved_pos;

/* A new total 0 means the last load was new or empty, which defaults to EOL.
   A loaded nonempty file without an LF leaves this at 0. */
static int save_eol;

/* Aggregate edit for vi_begin_change()/vi_end_change(). */
static int group_open;
static int group_changed;
static int group_prefix;
static int group_suffix;
static int group_old_offset;
static int group_old_len;

/** @brief Return the start field of an edit. */
static int edit_start(int index)
{
    return vi_meta[index * VI_META_WORDS + 0];
}

/** @brief Return the removed byte count of an edit. */
static int edit_removed(int index)
{
    return vi_meta[index * VI_META_WORDS + 1];
}

/** @brief Return the inserted byte count of an edit. */
static int edit_inserted(int index)
{
    return vi_meta[index * VI_META_WORDS + 2];
}

/** @brief Return the byte-pool offset of an edit. */
static int edit_offset(int index)
{
    return vi_meta[index * VI_META_WORDS + 3];
}

/** @brief Store all four words of an edit. */
static void edit_set(int index, int start, int removed, int inserted, int offset)
{
    int *edit = vi_meta + index * VI_META_WORDS;
    edit[0] = start;
    edit[1] = removed;
    edit[2] = inserted;
    edit[3] = offset;
}

/** @brief Return the first byte-pool offset after an edit's reserved slot. */
static int edit_end(int index)
{
    int capacity = edit_removed(index);
    if (edit_inserted(index) > capacity)
        capacity = edit_inserted(index);
    return edit_offset(index) + capacity;
}

/** @brief Return the end of committed history bytes. */
static int history_used(void)
{
    if (history_len == 0)
        return 0;
    return edit_end(history_len - 1);
}

/** @brief Allocate undo metadata and the byte pool once. */
static int ensure_history(void)
{
    if (vi_meta != 0)
        return 0;
    vi_meta = (int *)malloc((unsigned)(VI_HISTORY_EDITS * VI_META_WORDS) *
                            (unsigned)sizeof(int));
    vi_bytes = (char *)malloc((unsigned)VI_HISTORY_BYTES);
    if (vi_meta == 0 || vi_bytes == 0) {
        if (vi_meta != 0)
            free(vi_meta);
        if (vi_bytes != 0)
            free(vi_bytes);
        vi_meta = 0;
        vi_bytes = 0;
        return -1;
    }
    return 0;
}

/** @brief Reset the document, history positions, and open group state. */
static void reset_document(int len, int eol)
{
    vi_text[len] = 0;
    vi_len = len;
    vi_cursor = 0;
    vi_dirty = 0;
    save_eol = eol;
    history_len = 0;
    history_pos = 0;
    saved_pos = 0;
    group_open = 0;
    group_changed = 0;
    group_prefix = 0;
    group_suffix = 0;
    group_old_offset = 0;
    group_old_len = 0;
}

/** @brief Start a new empty document and reset undo history. */
void vi_init(void)
{
    reset_document(0, 1);
}

/** @brief Classify a path as existing file, new file, or invalid.
 *
 * The syscall layer collapses filesystem errors into -1, so this checks the
 * parent directory before treating a failed lookup as a new file. It also
 * enforces the kernel's leaf-name limit early.
 *
 * @param path Candidate path.
 * @param info Receives stat words for an existing path or its parent.
 * @return 0 for an existing file, 1 for a missing file, or -1 for an error.
 */
static int file_status(const char *path, int *info)
{
    char parent[VI_PATH_CAP];
    int len = (int)strlen(path);
    int cut = len;

    if (len == 0 || len >= VI_PATH_CAP)
        return -1;
    while (cut > 0 && path[cut - 1] != '/')
        --cut;
    if (len == cut || len - cut >= VI_NAME_CAP ||
        strcmp(path + cut, ".") == 0 || strcmp(path + cut, "..") == 0)
        return -1;
    if (stat(path, info) == 0)
        return info[STAT_TYPE] == FS_FILE ? 0 : -1;
    if (cut == 0)
        strcpy(parent, ".");
    else {
        memcpy(parent, path, (unsigned)cut);
        parent[cut] = 0;
    }
    if (stat(parent, info) != 0 || info[STAT_TYPE] != FS_DIR)
        return -1;
    return 1;
}

/** @brief Load a file into the document. */
int vi_load(const char *path)
{
    int info[4];
    int status;
    int len = 0;
    int fd;
    int count;

    if (path == 0 || *path == 0) {
        reset_document(0, 1);
        return 0;
    }
    status = file_status(path, info);
    if (status < 0 || (status == 0 && info[STAT_SIZE] > VI_CAP))
        return -1;
    if (status == 0) {
        fd = open(path, O_RDONLY);
        if (fd < 0)
            return -1;
        /* The history byte pool is large enough to stage a full file. */
        if (ensure_history() != 0) {
            close(fd);
            return -1;
        }
        do {
            count = read(fd, vi_bytes + len, VI_CAP + 1 - len);
            if (count > 0)
                len += count;
        } while (count > 0 && len <= VI_CAP);
        if (close(fd) != 0 || count < 0 || len > VI_CAP) {
            /* Staging may have overwritten old redo bytes. */
            history_len = 0;
            history_pos = 0;
            saved_pos = -1;
            group_open = 0;
            group_changed = 0;
            return -1;
        }
        memcpy(vi_text, vi_bytes, (unsigned)len);
    }
    /* A loaded no-EOL file keeps that state. Empty and new files default on. */
    reset_document(len, len == 0 || vi_text[len - 1] == '\n');
    return 0;
}

/** @brief Save the document to a file. */
int vi_save(const char *path)
{
    char work[TEMP_DIR_CAP];
    char staged[TEMP_DIR_CAP + 4];
    int info[4];
    int fd;
    int ok;
    int closed;
    int result = -1;

    if (path == 0 || file_status(path, info) < 0 || make_temp_dir(work) != 0)
        return -1;

    strcpy(staged, work);
    strcat(staged, "/new");
    fd = open(staged, O_WRONLY | O_CREAT);
    if (fd >= 0) {
        ok = write_all(fd, vi_text, (unsigned)vi_len) == vi_len;
        if (ok && save_eol && vi_len > 0 && vi_len < VI_CAP &&
            vi_text[vi_len - 1] != '\n')
            ok = write_all(fd, "\n", 1) == 1;
        closed = close(fd);
        if (ok && closed == 0 && replace_file(staged, path) == 0) {
            saved_pos = history_pos;
            vi_dirty = 0;
            result = 0;
        }
    }
    unlink(staged);
    rmdir(work);
    return result;
}

/** @brief Drop the oldest history entry and move later data down.
 *
 * During an open group the pending old bytes follow the committed entries, so
 * they move left by the same amount. This keeps the group aggregate intact.
 */
static void drop_history_entry(void)
{
    int tail = history_used();
    int drop = edit_end(0);
    int i;

    if (group_changed)
        tail = group_old_offset + group_old_len;
    for (i = drop; i < tail; ++i)
        vi_bytes[i - drop] = vi_bytes[i];
    for (i = 1; i < history_len; ++i)
        edit_set(i - 1, edit_start(i), edit_removed(i), edit_inserted(i),
                 edit_offset(i) - drop);
    --history_len;
    --history_pos;
    if (saved_pos >= 0) {
        if (saved_pos == 0)
            saved_pos = -1;
        else
            --saved_pos;
    }
    if (group_changed)
        group_old_offset -= drop;
}

/** @brief Make room for group bytes and optionally one more edit.
 *
 * Committed history is discarded from the oldest end. The open group is never
 * split because it has no committed entry yet.
 *
 * @param extra Additional byte-pool bytes needed.
 * @param need_entry Nonzero when an edit slot must be free.
 * @return 0 when room exists, or -1 when the request cannot fit.
 */
static int make_group_room(int extra, int need_entry)
{
    while (history_len > 0 &&
           ((need_entry && history_len == VI_HISTORY_EDITS) ||
            group_old_offset + group_old_len + extra > VI_HISTORY_BYTES))
        drop_history_entry();
    if ((need_entry && history_len == VI_HISTORY_EDITS) ||
        group_old_offset + group_old_len + extra > VI_HISTORY_BYTES)
        return -1;
    return 0;
}

/** @brief Move an edit's tail bytes and update the cursor.
 *
 * @param start First replaced byte.
 * @param end One past the last replaced byte.
 * @param text Replacement bytes; must not overlap the moved destination in a
 * way that corrupts the source.
 * @param count Replacement byte count.
 */
static void splice(int start, int end, const char *text, int count)
{
    int shift = start + count - end;
    int i;

    if (shift > 0) {
        for (i = vi_len - 1; i >= end; --i)
            vi_text[i + shift] = vi_text[i];
    } else if (shift < 0) {
        for (i = end; i < vi_len; ++i)
            vi_text[i + shift] = vi_text[i];
    }
    if (count > 0)
        memcpy(vi_text + start, text, (unsigned)count);
    vi_len += shift;
    vi_text[vi_len] = 0;

    if (vi_cursor >= end)
        vi_cursor += shift;
    else if (vi_cursor >= start)
        vi_cursor = start + count;
}

/** @brief Fold one replacement into the open group's aggregate edit.
 *
 * The group becomes one replacement over the union of its changed ranges.
 * Bytes from the pre-group document are copied out before the splice and kept
 * in the history byte pool. The post-group side stays in `vi_text`.
 *
 * @param start First replaced byte.
 * @param end One past the last replaced byte in the current document.
 * @return 0 on success, or -1 when history space cannot be reserved.
 */
static int record_group_edit(int start, int end)
{
    int flen = vi_len;
    int middle_end = flen - group_suffix;
    int prepend = 0;
    int append = 0;

    if (!group_changed) {
        int removed = end - start;

        if (saved_pos > history_pos)
            saved_pos = -1;
        history_len = history_pos;
        group_changed = 1;
        group_prefix = start;
        group_suffix = flen - end;
        group_old_offset = history_used();
        group_old_len = removed;
        if (removed != 0) {
            if (make_group_room(removed, 0) != 0)
                return -1;
            memcpy(vi_bytes + group_old_offset, vi_text + start,
                   (unsigned)removed);
        }
        return 0;
    }
    if (start < group_prefix) {
        prepend = group_prefix - start;
        group_prefix = start;
    }
    if (end > middle_end) {
        append = end - middle_end;
        group_suffix = flen - end;
    }
    if (prepend != 0 || append != 0) {
        int i;

        if (make_group_room(prepend + append, 0) != 0)
            return -1;
        if (prepend != 0) {
            for (i = group_old_len - 1; i >= 0; --i)
                vi_bytes[group_old_offset + prepend + i] =
                    vi_bytes[group_old_offset + i];
            memcpy(vi_bytes + group_old_offset, vi_text + start,
                   (unsigned)prepend);
            group_old_len += prepend;
        }
        if (append != 0) {
            memcpy(vi_bytes + group_old_offset + group_old_len,
                   vi_text + middle_end, (unsigned)append);
            group_old_len += append;
        }
    }
    return 0;
}

/** @brief Compare the group's old middle with the current middle. */
static int same_middle(int start, int removed, int inserted, const char *old_bytes)
{
    const char *current;
    int i;

    if (removed != inserted)
        return 0;
    current = vi_text + start;
    for (i = 0; i < removed && old_bytes[i] == current[i]; ++i)
        ;
    return i == removed;
}

/** @brief Begin one undoable change group. */
int vi_begin_change(void)
{
    if (group_open)
        return -1;
    if (ensure_history() != 0)
        return -1;
    group_open = 1;
    group_changed = 0;
    return 0;
}

/** @brief Finish the current undoable change group. */
int vi_end_change(void)
{
    int old_len;
    int inserted;
    int capacity;

    if (!group_open)
        return -1;
    group_open = 0;
    if (!group_changed) {
        group_old_len = 0;
        return 0;
    }
    old_len = group_old_len;
    inserted = vi_len - group_prefix - group_suffix;
    capacity = old_len > inserted ? old_len : inserted;
    if (make_group_room(capacity - old_len, 1) != 0) {
        group_changed = 0;
        group_old_len = 0;
        return -1;
    }
    if (same_middle(group_prefix, old_len, inserted,
                    vi_bytes + group_old_offset)) {
        vi_dirty = saved_pos != history_pos;
        group_changed = 0;
        group_old_len = 0;
        return 0;
    }
    edit_set(history_len, group_prefix, old_len, inserted, group_old_offset);
    ++history_len;
    ++history_pos;
    vi_dirty = 1;
    group_changed = 0;
    group_old_len = 0;
    return 0;
}

/** @brief Splice text into the document. */
int vi_replace(int start, int end, const char *text, int count)
{
    char *copy = 0;
    const char *source = text;
    int removed;
    int capacity;
    int i;

    if (start < 0 || end < start || end > vi_len || count < 0 ||
        count > VI_CAP - vi_len + (end - start) ||
        (count > 0 && text == 0))
        return -1;
    removed = end - start;
    if (count == removed) {
        for (i = 0; i < count && text[i] == vi_text[start + i]; ++i)
            ;
        if (i == count)
            return 0;
    }
    if (ensure_history() != 0)
        return -1;
    /* Preserve aliased source bytes before moving the document tail. Small
       insert sessions use static scratch; an oversized alias uses the heap. */
    if (count > 0 && text >= vi_text && text <= vi_text + VI_CAP) {
        if (count <= VI_SCRATCH)
            copy = vi_scratch;
        else {
            copy = (char *)malloc((unsigned)count);
            if (copy == 0)
                return -1;
        }
        memcpy(copy, text, (unsigned)count);
        source = copy;
    }
    if (group_open) {
        if (record_group_edit(start, end) != 0) {
            if (copy != 0 && copy != vi_scratch)
                free(copy);
            return -1;
        }
        splice(start, end, source, count);
        vi_dirty = 1;
        if (copy != 0 && copy != vi_scratch)
            free(copy);
        return 0;
    }
    if (saved_pos > history_pos)
        saved_pos = -1;
    history_len = history_pos;
    capacity = removed > count ? removed : count;
    while (history_len == VI_HISTORY_EDITS ||
           history_used() + capacity > VI_HISTORY_BYTES) {
        if (history_len == 0) {
            if (copy != 0 && copy != vi_scratch)
                free(copy);
            return -1;
        }
        drop_history_entry();
    }
    edit_set(history_len, start, removed, count, history_used());
    memcpy(vi_bytes + edit_offset(history_len), vi_text + start,
           (unsigned)removed);
    splice(start, end, source, count);
    ++history_len;
    ++history_pos;
    vi_dirty = 1;
    if (copy != 0 && copy != vi_scratch)
        free(copy);
    return 0;
}

/** @brief Move the document tail to make room or close a gap.
 *
 * @param from First suffix byte.
 * @param shift Signed byte adjustment.
 */
static void shift_tail(int from, int shift)
{
    int i;

    if (shift > 0) {
        for (i = vi_len - 1; i >= from; --i)
            vi_text[i + shift] = vi_text[i];
    } else if (shift < 0) {
        for (i = from; i < vi_len; ++i)
            vi_text[i + shift] = vi_text[i];
    }
}

/** @brief Replay one edit in the given direction.
 *
 * Swaps the current document slice with the history slot in bounded chunks,
 * then expands or contracts the document. This avoids a full-size temporary.
 *
 * @param index Edit index.
 * @param remove Bytes present in the document before replay.
 * @param insert Bytes restored from the history pool.
 */
static void replay(int index, int remove, int insert)
{
    char *saved = vi_bytes + edit_offset(index);
    int start = edit_start(index);
    int common = remove < insert ? remove : insert;
    int offset;
    int n;
    int i;

    for (offset = 0; offset < common; offset += VI_SCRATCH) {
        n = common - offset;
        if (n > VI_SCRATCH)
            n = VI_SCRATCH;
        memcpy(vi_scratch, saved + offset, (unsigned)n);
        memcpy(saved + offset, vi_text + start + offset, (unsigned)n);
        memcpy(vi_text + start + offset, vi_scratch, (unsigned)n);
    }
    if (insert > remove) {
        shift_tail(start + remove, insert - remove);
        for (i = 0; i < insert - remove; ++i)
            vi_text[start + remove + i] = saved[remove + i];
        vi_len += insert - remove;
    } else if (remove > insert) {
        /* Keep the bytes being removed for a later redo. */
        memcpy(saved + insert, vi_text + start + insert,
               (unsigned)(remove - insert));
        shift_tail(start + remove, insert - remove);
        vi_len -= remove - insert;
    }
    vi_text[vi_len] = 0;
    vi_cursor = start;
    vi_dirty = history_pos != saved_pos;
}

/** @brief Undo the most recent edit or change group. */
int vi_undo(void)
{
    int index;

    if (group_open || history_pos == 0)
        return -1;
    --history_pos;
    index = history_pos;
    replay(index, edit_inserted(index), edit_removed(index));
    return 0;
}

/** @brief Redo the most recently undone edit or change group. */
int vi_redo(void)
{
    int index;

    if (group_open || history_pos == history_len)
        return -1;
    index = history_pos;
    ++history_pos;
    replay(index, edit_removed(index), edit_inserted(index));
    return 0;
}

/** @brief Clamp an offset to the document. */
static int clamp_offset(int at)
{
    if (at < 0)
        return 0;
    if (at > vi_len)
        return vi_len;
    return at;
}

/** @brief Find the first byte of the line containing an offset. */
int vi_line_start(int at)
{
    at = clamp_offset(at);
    while (at > 0 && vi_text[at - 1] != '\n')
        --at;
    return at;
}

/** @brief Find the end of the line containing an offset. */
int vi_line_end(int at)
{
    at = clamp_offset(at);
    while (at < vi_len && vi_text[at] != '\n')
        ++at;
    return at;
}
