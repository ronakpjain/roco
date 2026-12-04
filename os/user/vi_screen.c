#include "vi_screen.h"
#include "lib.h"

/** @file
 * @brief ANSI screen, viewport, and key decoder for the standalone vi.
 * @ingroup vi_editor
 * The editor owns a contiguous text buffer. `vi_screen_draw` maps that
 * buffer onto a fixed 80x24 terminal, follows the cursor with automatic
 * scrolling, and emits only the rows whose visible cells changed. Rows are
 * assembled in memory so each update is a handful of writes rather than one
 * syscall per byte. `vi_screen_read` decodes xterm arrows and editing keys,
 * including a lone Esc.
 */

#define TAB_WIDTH 8u
#define SCROLL_MARGIN 8u
/* mtime advances at the core clock: a few milliseconds, many UART bytes. */
#define ESC_TICKS 200000u
#define ESC_MAX_BYTES 16

/// Last painted cells, one row per terminal row.
static char previous[VI_SCREEN_ROWS][VI_SCREEN_COLS];
/// Painted length per row, or -1 before the first frame.
static int previous_len[VI_SCREEN_ROWS];
/// Painted selection cell range per row (-1 when the row has no selection).
static int previous_sel_first[VI_SCREEN_ROWS];
static int previous_sel_last[VI_SCREEN_ROWS];
/// First text line shown in the viewport.
static unsigned top_line;
/// First visual column shown in the viewport.
static unsigned left_col;
/// Byte offset of the current row's first cell in the text buffer.
static unsigned line_base;
/// Active selection as a half-open byte range; empty when lo >= hi.
static unsigned sel_lo;
static unsigned sel_hi;
/// Selection range produced by the most recent render_span() call.
static int row_sel_first;
static int row_sel_last;
/// Physical cursor position, so a redraw can restore it without movement.
static int terminal_row;
static int terminal_col;
/// Nonzero after the first changed row hides the cursor.
static int painting;
/// Nonzero when the process owns the console and may use readchar().
static int use_readchar;
/// Byte read while decoding an escape and owed to the next call.
static int pending_key;

/** @brief Append a string to an output buffer.
 * @param out Destination pointer.
 * @param s NUL-terminated source string.
 * @return Pointer just past the copied bytes; no NUL is written.
 */
static char *append(char *out, const char *s)
{
    while (*s)
        *out++ = *s++;
    return out;
}

/** @brief Append a one-based ANSI cursor position.
 * Coordinates fit in two digits for the fixed 24x80 screen.
 * @param out Destination pointer.
 * @param row Zero-based terminal row.
 * @param col Zero-based terminal column.
 * @return Pointer just past the escape sequence.
 */
static char *position(char *out, int row, int col)
{
    ++row;
    ++col;
    *out++ = VI_KEY_ESC;
    *out++ = '[';
    if (row >= 10)
        *out++ = (char)('0' + row / 10);
    *out++ = (char)('0' + row % 10);
    *out++ = ';';
    if (col >= 10)
        *out++ = (char)('0' + col / 10);
    *out++ = (char)('0' + col % 10);
    *out++ = 'H';
    return out;
}

/** @brief Measure the visual width of one input byte.
 * @param byte Input byte value.
 * @param col Current visual column, used for tab stops.
 * @return Number of terminal cells the byte occupies.
 */
static unsigned cell_width(unsigned byte, unsigned col)
{
    if (byte == '\t')
        return TAB_WIDTH - (col & (TAB_WIDTH - 1u));
    if (byte >= 128)
        return 4;
    if (byte < 32 || byte == 127)
        return 2;
    return 1;
}

/** @brief Sum the visual width of a byte span.
 * @param text Input bytes.
 * @param len Byte count.
 * @return Visual cells occupied when the span starts at column zero.
 */
static unsigned visual_width(const char *text, unsigned len)
{
    unsigned col = 0;
    unsigned i;

    for (i = 0; i < len; ++i)
        col += cell_width((unsigned char)text[i], col);
    return col;
}

/** @brief Render one row's visible cells, clipped to the horizontal viewport.
 *
 * Tabs become spaces up to the next tab stop. Controls become `^X` (DEL is
 * `^?`) and bytes at or above 128 become `\xNN`, so every emitted byte is a
 * printable ASCII cell. The selected cell range is left in row_sel_first
 * and row_sel_last.
 *
 * @param out Destination cell buffer.
 * @param text Row bytes.
 * @param len Row byte count.
 * @param left First visual column to keep.
 * @return Number of cells written.
 */
static int render_span(char *out, const char *text, unsigned len, unsigned left)
{
    const char *hex = "0123456789abcdef";
    char cells[TAB_WIDTH];
    unsigned col = 0;
    unsigned limit = left + VI_SCREEN_COLS;
    unsigned width;
    unsigned byte;
    unsigned absolute;
    unsigned i;
    unsigned j;
    int selected;
    int n = 0;

    row_sel_first = -1;
    row_sel_last = -1;
    for (i = 0; i < len && col < limit; ++i) {
        byte = (unsigned char)text[i];
        width = cell_width(byte, col);
        if (col + width <= left) {
            col += width;
            continue;
        }
        absolute = line_base + i;
        selected = sel_lo < sel_hi && absolute >= sel_lo && absolute < sel_hi;
        if (byte == '\t') {
            for (j = 0; j < width; ++j)
                cells[j] = ' ';
        } else if (byte >= 128) {
            cells[0] = '\\';
            cells[1] = 'x';
            cells[2] = hex[byte >> 4];
            cells[3] = hex[byte & 15u];
        } else if (width == 2) {
            cells[0] = '^';
            cells[1] = byte == 127 ? '?' : (char)(byte + '@');
        } else {
            cells[0] = (char)byte;
        }
        for (j = 0; j < width && col < limit; ++j, ++col) {
            if (col >= left) {
                out[n] = cells[j];
                if (selected) {
                    if (row_sel_first < 0)
                        row_sel_first = n;
                    row_sel_last = n;
                }
                ++n;
            }
        }
    }
    return n;
}

/** @brief Emit one changed row, updating the paint cache only after success.
 *
 * A status row is reverse-video across the full width. Other rows reset SGR
 * first and toggle reverse video only over the selection cell range. A
 * selection change repaints the whole row; otherwise only the changed tail
 * is emitted.
 *
 * @param row Terminal row (0..23).
 * @param cells Visible ASCII cells.
 * @param len Cell count.
 */
static void draw_row(int row, const char *cells, int len)
{
    char out[VI_SCREEN_COLS + 64];
    char *p = out;
    char *old = previous[row];
    int sel_first = row_sel_first;
    int sel_last = row_sel_last;
    int start = 0;
    int status = row == VI_SCREEN_TEXT_ROWS;
    int active = 0;
    int want;
    int i;
    int out_len;

    if (sel_first == previous_sel_first[row] && sel_last == previous_sel_last[row]) {
        while (start < len && start < previous_len[row] &&
               cells[start] == old[start])
            ++start;
        if (start == len && len == previous_len[row])
            return;
    }
    if (!painting)
        p = append(p, "\x1b[?25l");
    p = position(p, row, start);
    if (status) {
        p = append(p, "\x1b[7m");
        for (i = start; i < len; ++i)
            *p++ = cells[i];
        p = append(p, "\x1b[0m");
    } else {
        p = append(p, "\x1b[0m");
        for (i = start; i < len; ++i) {
            want = sel_first >= 0 && i >= sel_first && i <= sel_last;
            if (want != active) {
                active = want;
                p = append(p, active ? "\x1b[7m" : "\x1b[0m");
            }
            *p++ = cells[i];
        }
        if (active)
            p = append(p, "\x1b[0m");
    }
    if (len < VI_SCREEN_COLS)
        p = append(p, "\x1b[K");
    painting = 1;
    out_len = (int)(p - out);
    if (write_all(1, out, (unsigned)out_len) == out_len) {
        memcpy(old + start, cells + start, (unsigned)(len - start));
        previous_len[row] = len;
        previous_sel_first[row] = sel_first;
        previous_sel_last[row] = sel_last;
    }
}

/** @brief Enter the alternate screen and reset viewport and paint state. */
void vi_screen_init(void)
{
    int row;

    top_line = 0;
    left_col = 0;
    line_base = 0;
    sel_lo = 0;
    sel_hi = 0;
    row_sel_first = -1;
    row_sel_last = -1;
    terminal_row = -1;
    terminal_col = -1;
    painting = 0;
    pending_key = -1;
    /* readchar is available to slot 0; foreground jobs read descriptor 0. */
    use_readchar = getpid() == 1;
    for (row = 0; row < VI_SCREEN_ROWS; ++row) {
        previous_len[row] = -1;
        previous_sel_first[row] = -1;
        previous_sel_last[row] = -1;
    }
    print("\x1b[?1049h\x1b[0m\x1b[2J\x1b[H");
}

void vi_screen_draw(const char *text, unsigned len, unsigned cursor,
                    const char *status, const char *message,
                    const char *command, unsigned sel_start,
                    unsigned sel_end)
{
    char cells[VI_SCREEN_COLS];
    char out[16];
    char *p;
    unsigned cursor_line = 0;
    unsigned cursor_start = 0;
    unsigned cursor_col;
    unsigned row_start;
    unsigned start;
    unsigned end;
    unsigned i;
    unsigned cmd_len;
    unsigned cmd_left = 0;
    int have_line = 1;
    int row;
    int col;
    int n;

    if (text == 0) {
        text = "";
        len = 0;
    }
    if (cursor > len)
        cursor = len;
    if (sel_start > len)
        sel_start = len;
    if (sel_end > len)
        sel_end = len;
    for (i = 0; i < cursor; ++i) {
        if (text[i] == '\n') {
            ++cursor_line;
            cursor_start = i + 1;
        }
    }
    cursor_col = visual_width(text + cursor_start, cursor - cursor_start);
    if (cursor_line < top_line)
        top_line = cursor_line;
    else if (cursor_line - top_line >= VI_SCREEN_TEXT_ROWS)
        top_line = cursor_line - VI_SCREEN_TEXT_ROWS + 1;
    if (cursor_col < left_col)
        left_col = cursor_col > SCROLL_MARGIN ? cursor_col - SCROLL_MARGIN : 0;
    else if (cursor_col - left_col >= VI_SCREEN_COLS)
        left_col = cursor_col - VI_SCREEN_COLS + 1 + SCROLL_MARGIN;

    /* The top line is at most one viewport above the cursor's line. */
    start = cursor_start;
    for (i = cursor_line; i > top_line; --i) {
        --start;
        while (start > 0 && text[start - 1] != '\n')
            --start;
    }

    sel_lo = sel_start;
    sel_hi = sel_end;
    for (row = 0; row < VI_SCREEN_TEXT_ROWS; ++row) {
        if (have_line) {
            row_start = start;
            end = start;
            while (end < len && text[end] != '\n')
                ++end;
            line_base = row_start;
            n = render_span(cells, text + row_start, end - row_start, left_col);
            /* Show a selected newline as one reverse-video space at EOL. */
            if (end < len && n < VI_SCREEN_COLS && sel_lo < sel_hi &&
                end >= sel_lo && end < sel_hi) {
                unsigned eol_col = visual_width(text + row_start,
                                                end - row_start);
                if (eol_col >= left_col &&
                    eol_col < left_col + VI_SCREEN_COLS) {
                    cells[n] = ' ';
                    if (row_sel_first < 0)
                        row_sel_first = n;
                    row_sel_last = n;
                    ++n;
                }
            }
            if (end == len)
                have_line = 0;
            else
                start = end + 1;
        } else {
            cells[0] = '~';
            n = 1;
            row_sel_first = -1;
            row_sel_last = -1;
        }
        draw_row(row, cells, n);
    }

    /* Status and message never show the text selection. */
    sel_lo = 0;
    sel_hi = 0;
    line_base = 0;
    if (status != 0) {
        n = render_span(cells, status, strlen(status), 0);
    } else {
        n = 0;
        row_sel_first = -1;
        row_sel_last = -1;
    }
    while (n < VI_SCREEN_COLS) {
        cells[n] = ' ';
        ++n;
    }
    draw_row(VI_SCREEN_TEXT_ROWS, cells, n);

    row = (int)(cursor_line - top_line);
    col = (int)(cursor_col - left_col);
    if (command != 0) {
        cmd_len = strlen(command);
        cursor_col = visual_width(command, cmd_len);
        if (cursor_col >= VI_SCREEN_COLS)
            cmd_left = cursor_col - VI_SCREEN_COLS + 1;
        row = VI_SCREEN_ROWS - 1;
        col = (int)(cursor_col - cmd_left);
        n = render_span(cells, command, cmd_len, cmd_left);
    } else if (message != 0) {
        n = render_span(cells, message, strlen(message), 0);
    } else {
        n = 0;
        row_sel_first = -1;
        row_sel_last = -1;
    }
    draw_row(VI_SCREEN_ROWS - 1, cells, n);

    if (painting || row != terminal_row || col != terminal_col) {
        p = position(out, row, col);
        if (painting)
            p = append(p, "\x1b[?25h");
        write_all(1, out, (unsigned)(p - out));
        painting = 0;
        terminal_row = row;
        terminal_col = col;
    }
}

/** @brief Leave the alternate screen and restore a normal cursor. */
void vi_screen_finish(void)
{
    print("\x1b[0m\x1b[?1049l\x1b[?25h");
}

/** @brief Read one input byte without blocking.
 *
 * Prefers readchar() when this process owns the console (pid 1), and uses
 * descriptor 0 for a foreground job.
 *
 * @return Byte value, or -1 when none is ready.
 */
static int input_byte(void)
{
    unsigned char c;

    if (use_readchar)
        return readchar();
    if (read(0, &c, 1) == 1)
        return (int)c;
    return -1;
}

/** @brief Wait for one byte or until the Esc deadline.
 * @param start mtime value captured when the escape started.
 * @return Byte value, or -1 when the deadline expires.
 */
static int escape_byte(unsigned start)
{
    int c;

    do {
        c = input_byte();
        if (c >= 0)
            return c;
        /* Unsigned subtraction also works across the timer's low-word wrap. */
        if (uptime() - start >= ESC_TICKS)
            break;
        yield();
    } while (1);
    return -1;
}

/** @brief Decode the final byte of a CSI/SS3 sequence.
 * @param c Final sequence byte.
 * @param number First numeric parameter, or zero when absent.
 * @return A VI_KEY_* value, or -1 for an unsupported sequence.
 */
static int escape_key(int c, int number)
{
    if (c == 'A')
        return VI_KEY_UP;
    if (c == 'B')
        return VI_KEY_DOWN;
    if (c == 'C')
        return VI_KEY_RIGHT;
    if (c == 'D')
        return VI_KEY_LEFT;
    if (c == 'H')
        return VI_KEY_HOME;
    if (c == 'F')
        return VI_KEY_END;
    if (c == '~') {
        if (number == 1 || number == 7)
            return VI_KEY_HOME;
        if (number == 4 || number == 8)
            return VI_KEY_END;
        if (number == 3)
            return VI_KEY_DELETE;
        if (number == 5)
            return VI_KEY_PAGE_UP;
        if (number == 6)
            return VI_KEY_PAGE_DOWN;
    }
    return -1;
}

/** @brief Consume a CSI or SS3 sequence.
 * @param start mtime value captured when the escape started.
 * @return A VI_KEY_* value, or -1 for an unsupported sequence.
 */
static int read_sequence(unsigned start)
{
    int c;
    int i;
    int number = 0;
    int first_param = 1;
    int valid = 1;

    for (i = 0; i < ESC_MAX_BYTES; ++i) {
        c = escape_byte(start);
        if (c < 0 || c == VI_KEY_ESC) {
            pending_key = c;
            return VI_KEY_ESC;
        }
        if (c >= '@' && c <= '~')
            return valid ? escape_key(c, number) : -1;
        if (c == ';') {
            first_param = 0;
        } else if (c >= '0' && c <= '9') {
            if (first_param && number < 1000)
                number = number * 10 + c - '0';
        } else {
            valid = 0;
        }
    }
    return -1;
}

/** @brief Wait for and decode one key.
 *
 * Ordinary keys are returned as their byte (0–255). Arrow, Home, End,
 * Delete, Page Up, and Page Down keys use VI_KEY_* codes. When Esc is
 * followed by an ordinary byte instead of `[` or `O`, the byte is retained
 * for the next call, so `Esc` then a command is not lost.
 *
 * @return Byte value or VI_KEY_* constant.
 */
int vi_screen_read(void)
{
    unsigned start;
    int c;

    for (;;) {
        c = pending_key;
        pending_key = -1;
        while (c < 0) {
            c = input_byte();
            if (c < 0)
                yield();
        }
        if (c != VI_KEY_ESC)
            return c;

        start = uptime();
        c = escape_byte(start);
        if (c != '[' && c != 'O') {
            /* An ordinary key arriving after Esc belongs to the next read. */
            pending_key = c;
            return VI_KEY_ESC;
        }
        c = read_sequence(start);
        if (c >= 0)
            return c;
    }
}
