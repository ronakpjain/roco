#ifndef USER_VI_SCREEN_H
#define USER_VI_SCREEN_H

/** @file
 * @brief ANSI screen, viewport, and key decoder for the standalone vi.
 * @ingroup vi_editor
 * The screen is a fixed 80x24 terminal: 22 text rows, a reverse-video status
 * row, and a message/command row. It does not probe the terminal, and it
 * buffers row output instead of issuing one syscall per byte.
 * @{
 */

/// Fixed terminal width in cells.
#define VI_SCREEN_COLS 80
/// Fixed terminal height in rows.
#define VI_SCREEN_ROWS 24
/// Rows available for document text (status and message take the last two).
#define VI_SCREEN_TEXT_ROWS 22

#define VI_KEY_ESC 27
#define VI_KEY_UP 256
#define VI_KEY_DOWN 257
#define VI_KEY_LEFT 258
#define VI_KEY_RIGHT 259
#define VI_KEY_HOME 260
#define VI_KEY_END 261
#define VI_KEY_DELETE 262
#define VI_KEY_PAGE_UP 263
#define VI_KEY_PAGE_DOWN 264

/** @brief Enter the alternate screen and reset the viewport.
 *
 * Call once before the first draw. It selects readchar() for slot 0 and
 * descriptor 0 reads for a foreground job.
 */
void vi_screen_init(void);

/** @brief Draw the document, status row, and message or command row.
 *
 * The viewport follows `cursor`: it scrolls by whole lines vertically and
 * keeps an eight-column horizontal margin. Rows are compared with the last
 * frame and only changed spans are emitted. Tabs expand to the next eight-
 * column stop; control bytes display as `^X` (DEL as `^?`) and bytes at or
 * above 128 as `\xNN`, so no input byte can corrupt the terminal.
 *
 * The status is padded to the full width and drawn in reverse video. If
 * `command` is nonnull it replaces `message`, and the terminal cursor is
 * placed at its end, so include the prompt (for example ":w"). Otherwise the
 * cursor is placed at `cursor` in the text viewport.
 *
 * @param text Document bytes; may be null when `len` is zero.
 * @param len Document byte count.
 * @param cursor Cursor byte offset, clamped to `len`.
 * @param status Optional status string for the 23rd terminal row.
 * @param message Optional message for the 24th terminal row.
 * @param command Optional command-line text; overrides `message`.
 * @param sel_start First selected byte offset (inclusive).
 * @param sel_end One past the last selected byte (exclusive). A visual
 *                selection is inactive when `sel_start >= sel_end`; pass
 *                zero for both when not in visual mode. The range is
 *                clipped to `len` and highlighted in reverse video.
 */
void vi_screen_draw(const char *text, unsigned len, unsigned cursor,
                    const char *status, const char *message,
                    const char *command, unsigned sel_start,
                    unsigned sel_end);

/** @brief Wait for and decode one key.
 *
 * Ordinary keys return their byte (0–255). Arrow, Home, End, Delete, Page
 * Up, and Page Down return the matching `VI_KEY_*` value. A lone Esc uses a
 * short mtime deadline; if Esc is followed by an ordinary byte, that byte is
 * preserved for the next call.
 *
 * @return Byte value or `VI_KEY_*` constant.
 */
int vi_screen_read(void);

/** @brief Leave the alternate screen and restore a normal cursor. */
void vi_screen_finish(void);

/** @} */

#endif
