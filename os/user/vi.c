#include "lib.h"
#include "vi_buffer.h"
#include "vi_screen.h"

/** @file
 * @brief Standalone Vim-style editor for the ANSI console.
 * @defgroup vi_editor Modal editor
 * Normal and visual mode reuse the same motions. Editing commands splice
 * byte ranges in one document; the screen renders a viewport of that
 * document without changing it.
 * @{
 */

#define PATH_CAP 128
#define COMMAND_CAP 120
#define COUNT_MAX 9999

#define NORMAL 0
#define INSERT 1
#define VISUAL 2
#define VISUAL_LINE 3
#define EX 4
#define FIND 5
static char filename[PATH_CAP];
static char command[COMMAND_CAP];
static char pattern[COMMAND_CAP];
static char reg[VI_CAP];
static const char *message = "";
static int reg_len;
static int reg_line;
static int command_len;
static int mode;
static int count;
static int operator_count;
static int pending;
static int prefix;
static int anchor;
static int goal_column = -1;
static int search_dir = 1;
static int done;

/** Return the smaller of two offsets or counts. */
static int min(int a, int b)
{
    return a < b ? a : b;
}

/** Return the larger of two offsets or counts. */
static int max(int a, int b)
{
    return a > b ? a : b;
}

/** Return the start of the last line, excluding the phantom line after final LF. */
static int last_line(void)
{
    int end = vi_len;
    if (end > 0 && vi_text[end - 1] == '\n')
        --end;
    return vi_line_start(end);
}

/** Clamp an insertion offset to a valid normal-mode character position. */
static int normal_position(int pos)
{
    int start;
    int end;

    pos = max(0, min(pos, vi_len));
    if (pos == vi_len && pos > 0 && vi_text[pos - 1] == '\n')
        --pos;
    start = vi_line_start(pos);
    end = vi_line_end(pos);
    return end == start ? start : min(pos, end - 1);
}

/** Return the first nonblank offset on the line containing pos. */
static int first_nonblank(int pos)
{
    int start = vi_line_start(pos);
    int end = vi_line_end(pos);
    while (start < end && (vi_text[start] == ' ' || vi_text[start] == '\t'))
        ++start;
    return start;
}

/** Return the start of the following line, or the end of the buffer. */
static int next_line(int pos)
{
    int end = vi_line_end(pos);
    if (end < vi_len)
        ++end;
    return end;
}

/** Return the start of a one-based line, clamping to the last line. */
static int line_number(int n)
{
    int pos = 0;
    int last = last_line();
    while (n > 1 && pos < last) {
        pos = next_line(pos);
        --n;
    }
    return pos;
}

/** Classify a byte as whitespace, a word byte, or punctuation. */
static int word_class(int ch)
{
    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
        return 0;
    if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
        (ch >= '0' && ch <= '9') || ch == '_')
        return 1;
    return 2;
}

/** Apply one b, w, or e movement to the given offset. */
static int word_motion(int pos, int key)
{
    int kind;
    if (key == 'b') {
        if (pos > 0)
            --pos;
        while (pos > 0 && word_class(vi_text[pos]) == 0)
            --pos;
        kind = word_class(vi_text[pos]);
        while (pos > 0 && word_class(vi_text[pos - 1]) == kind)
            --pos;
    } else if (key == 'w') {
        if (pos < vi_len) {
            kind = word_class(vi_text[pos]);
            while (pos < vi_len && word_class(vi_text[pos]) == kind)
                ++pos;
        }
        while (pos < vi_len && word_class(vi_text[pos]) == 0)
            ++pos;
    } else if (pos + 1 < vi_len) {
        ++pos;
        while (pos < vi_len && word_class(vi_text[pos]) == 0)
            ++pos;
        if (pos < vi_len) {
            kind = word_class(vi_text[pos]);
            while (pos + 1 < vi_len && word_class(vi_text[pos + 1]) == kind)
                ++pos;
        }
    }
    return pos;
}

/** Move across lines, remembering the requested column for normal motions. */
static int vertical(int pos, int delta, int steps)
{
    int start = vi_line_start(pos);
    int last = last_line();
    int column = pos - start;

    if (mode != INSERT && pending == 0) {
        if (goal_column < 0)
            goal_column = column;
        column = goal_column;
    }
    while (steps-- > 0) {
        if (delta < 0 && start > 0)
            start = vi_line_start(start - 1);
        else if (delta > 0 && start < last)
            start = next_line(start);
        else
            break;
    }
    return min(start + column, vi_line_end(start));
}

/** Resolve a motion to an insertion offset, or -1 for an unknown key.
 * A motion may include the target byte or operate on complete lines.
 * The normal-mode cursor is clamped after the motion is applied.
 */
static int motion(int key, int steps, int *inclusive, int *linewise)
{
    int pos = vi_cursor;
    *inclusive = 0;
    *linewise = 0;
    if (key == 'j' || key == 'k' || key == VI_KEY_DOWN || key == VI_KEY_UP ||
        key == VI_KEY_PAGE_DOWN || key == VI_KEY_PAGE_UP) {
        int down = key == 'j' || key == VI_KEY_DOWN || key == VI_KEY_PAGE_DOWN;
        if (key == VI_KEY_PAGE_DOWN || key == VI_KEY_PAGE_UP)
            steps = min(COUNT_MAX, steps * VI_SCREEN_TEXT_ROWS);
        *linewise = 1;
        return vertical(pos, down ? 1 : -1, steps);
    }
    goal_column = -1;
    if (key == 'h' || key == VI_KEY_LEFT)
        return max(vi_line_start(pos), pos - steps);
    if (key == 'l' || key == ' ' || key == VI_KEY_RIGHT)
        return min(vi_line_end(pos), pos + steps);
    if (key == '0' || key == VI_KEY_HOME)
        return vi_line_start(pos);
    if (key == '^')
        return first_nonblank(pos);
    if (key == '$' || key == VI_KEY_END) {
        while (steps > 1 && pos < last_line()) {
            pos = next_line(pos);
            --steps;
        }
        return vi_line_end(pos);
    }
    if (key == 'w' || key == 'b' || key == 'e') {
        while (steps-- > 0)
            pos = word_motion(pos, key);
        *inclusive = key == 'e';
        return pos;
    }
    return -1;
}

/** Replace a range and move the cursor past the inserted bytes.
 * @return 1 on success, or 0 after setting an error message.
 */
static int splice(int start, int end, const char *text, int len)
{
    if (vi_replace(start, end, text, len) != 0) {
        message = "Could not change buffer (size or memory limit)";
        return 0;
    }
    vi_cursor = start + len;
    return 1;
}

/** Start one undoable insertion session at an insertion offset. */
static int begin_insert(int pos)
{
    if (vi_begin_change() != 0) {
        message = "Could not start undo group";
        return 0;
    }
    vi_cursor = pos;
    mode = INSERT;
    return 1;
}

/** Yank, delete or change a half-open range, optionally linewise.
 * The unnamed register retains line endings independently of undo history.
 */
static void operate(int op, int start, int end, int linewise)
{
    int stop = end;
    int leading_eol = 0;
    if (start == end && !linewise)
        return;
    reg_len = end - start;
    memcpy(reg, vi_text + start, (unsigned)reg_len);
    reg_line = linewise;
    if (op == 'y') {
        vi_cursor = normal_position(start);
        message = linewise ? "Lines yanked" : "Text yanked";
        return;
    }
    if (op == 'c') {
        if (!begin_insert(start))
            return;
        if (linewise && end > start && vi_text[end - 1] == '\n')
            --stop;
    } else if (linewise && end == vi_len && start > 0) {
        leading_eol = vi_text[end - 1] != '\n';
    }
    if (!splice(start - leading_eol, stop, "", 0) && mode == INSERT) {
        vi_end_change();
        mode = NORMAL;
    }
    if (mode != INSERT)
        vi_cursor = normal_position(vi_cursor);
}

/** Convert an operator's motion result into the range it acts on. */
static void apply_motion(int op, int target, int inclusive, int linewise)
{
    int start = min(vi_cursor, target);
    int end = max(vi_cursor, target);
    if (linewise) {
        start = vi_line_start(start);
        end = next_line(end);
    } else if (inclusive && end < vi_len) {
        ++end;
    }
    operate(op, start, end, linewise);
}

/** Write the half-open byte range of the current visual selection. */
static void selection(int *start, int *end)
{
    *start = min(anchor, vi_cursor);
    *end = max(anchor, vi_cursor);
    if (mode == VISUAL_LINE) {
        *start = vi_line_start(*start);
        *end = next_line(*end);
    } else if (*end < vi_len) {
        ++*end;
    }
}

/** Paste the unnamed register, keeping linewise yanks on separate lines. */
static void paste(int before, int times)
{
    int pos = vi_cursor;
    int missing_eol = reg_line && reg_len > 0 && reg[reg_len - 1] != '\n';
    int initial_eol = 0;
    int start;
    int extra;
    if (reg_len == 0 && !reg_line) {
        message = "Register is empty";
        return;
    }
    if (reg_line) {
        pos = before ? vi_line_start(pos) : next_line(pos);
        initial_eol = pos == vi_len && pos > 0 && vi_text[pos - 1] != '\n';
        if (reg_len == 0)
            missing_eol = 1;
    } else if (!before && pos < vi_line_end(pos)) {
        ++pos;
    }
    extra = initial_eol + times * missing_eol;
    if (times * reg_len + extra > VI_CAP - vi_len) {
        message = "Buffer is full";
        return;
    }
    start = pos + initial_eol;
    if (vi_begin_change() != 0) {
        message = "Could not start undo group";
        return;
    }
    if (initial_eol) {
        if (!splice(pos, pos, "\n", 1)) {
            vi_end_change();
            return;
        }
        pos = vi_cursor;
    }
    while (times-- > 0) {
        if (!splice(pos, pos, reg, reg_len))
            break;
        pos = vi_cursor;
        if (missing_eol && !splice(pos, pos, "\n", 1))
            break;
        pos = vi_cursor;
    }
    vi_end_change();
    vi_cursor = normal_position(reg_line ? start : pos - 1);
}

/** Process one insertion-mode key, committing the undo group on Escape. */
static void insert_key(int key)
{
    char ch;
    int pos = vi_cursor;

    if (key == VI_KEY_ESC) {
        vi_end_change();
        mode = NORMAL;
        if (pos > vi_line_start(pos))
            --pos;
        vi_cursor = normal_position(pos);
    } else if (key == 8 || key == 127) {
        if (pos > 0)
            splice(pos - 1, pos, "", 0);
    } else if (key == VI_KEY_DELETE) {
        if (pos < vi_len)
            splice(pos, pos + 1, "", 0);
    } else if (key == VI_KEY_UP || key == VI_KEY_DOWN) {
        vi_cursor = vertical(pos, key == VI_KEY_UP ? -1 : 1, 1);
    } else if (key == VI_KEY_LEFT) {
        vi_cursor = max(0, pos - 1);
    } else if (key == VI_KEY_RIGHT) {
        vi_cursor = min(vi_len, pos + 1);
    } else if (key == VI_KEY_HOME) {
        vi_cursor = vi_line_start(pos);
    } else if (key == VI_KEY_END) {
        vi_cursor = vi_line_end(pos);
    } else if (key == '\r' || key == '\n' || key == '\t' || (key >= 32 && key < 256)) {
        ch = key == '\r' ? '\n' : (char)key;
        splice(pos, pos, &ch, 1);
    }
}

/** Find a literal byte sequence in either direction, wrapping at EOF. */
static void find_pattern(int direction, int steps)
{
    int n = (int)strlen(pattern);
    int pos = vi_cursor;
    if (n == 0) {
        message = "No previous search";
        return;
    }
    while (steps-- > 0) {
        int scanned;
        for (scanned = 0; scanned < vi_len; ++scanned) {
            pos += direction;
            if (pos < 0)
                pos = vi_len - 1;
            else if (pos >= vi_len)
                pos = 0;
            if (pos + n <= vi_len && strncmp(vi_text + pos, pattern, (unsigned)n) == 0)
                break;
        }
        if (scanned == vi_len) {
            message = "Pattern not found";
            return;
        }
    }
    goal_column = -1;
    vi_cursor = normal_position(pos);
}

/** Split one substitution field while allowing an escaped delimiter. */
static char *sub_field(char *field, int delimiter)
{
    char *in = field;
    char *out = field;

    while (*in != 0 && *in != delimiter) {
        if (*in == '\\' && (in[1] == delimiter || in[1] == '\\'))
            ++in;
        *out++ = *in++;
    }
    if (*in == 0)
        return 0;
    *out = 0;
    return in + 1;
}

/** Count or apply literal matches in a line or a whole buffer. */
static int sub_matches(int first, int end, const char *old, const char *new_text,
                       int all_on_line, int apply)
{
    int old_len = (int)strlen(old);
    int new_len = (int)strlen(new_text);
    int pos = first;
    int matches = 0;

    while (pos + old_len <= end) {
        if (strncmp(vi_text + pos, old, (unsigned)old_len) != 0) {
            ++pos;
            continue;
        }
        ++matches;
        if (apply) {
            if (!splice(pos, pos + old_len, new_text, new_len))
                break;
            end += new_len - old_len;
            pos += new_len;
        } else {
            pos += old_len;
        }
        if (!all_on_line)
            pos = next_line(pos);
    }
    return matches;
}

/** Execute :s/old/new/[g] or :%s/old/new/[g] as a single undo group. */
static void substitute(char *fields, int whole)
{
    int pos = vi_cursor;
    int start = whole ? 0 : vi_line_start(pos);
    int end = whole ? vi_len : vi_line_end(pos);
    int delimiter = *fields++;
    char *old = fields;
    char *new_text = sub_field(old, delimiter);
    char *flags = new_text ? sub_field(new_text, delimiter) : 0;
    int matches;
    int delta;

    if (flags == 0 || *old == 0 || (*flags && strcmp(flags, "g") != 0)) {
        message = "Use :s/old/new/[g] or :%s/old/new/[g]";
        return;
    }
    matches = sub_matches(start, end, old, new_text, *flags == 'g', 0);
    if (matches == 0) {
        message = "Pattern not found";
        return;
    }
    delta = (int)strlen(new_text) - (int)strlen(old);
    if (delta > 0 && matches * delta > VI_CAP - vi_len) {
        message = "Buffer is full";
        return;
    }
    if (vi_begin_change() != 0) {
        message = "Could not start undo group";
        return;
    }
    message = "Substitution complete";
    sub_matches(start, end, old, new_text, *flags == 'g', 1);
    vi_end_change();
    strcpy(pattern, old);
    vi_cursor = normal_position(pos);
}

/** Execute a colon command after its prompt has been accepted. */
static void ex_command(void)
{
    char *name = command + 1;
    char *arg;
    int len;
    int force;

    while (*name == ' ')
        ++name;
    if (name[0] == 's' && name[1] == '/') {
        substitute(name + 1, 0);
        return;
    }
    if (name[0] == '%' && name[1] == 's' && name[2] == '/') {
        substitute(name + 2, 1);
        return;
    }
    arg = name;
    while (*arg != 0 && *arg != ' ' && *arg != '\t')
        ++arg;
    if (*arg != 0)
        *arg++ = 0;
    while (*arg == ' ' || *arg == '\t')
        ++arg;
    len = (int)strlen(name);
    force = len > 0 && name[len - 1] == '!';
    if (force)
        name[--len] = 0;

    if (strcmp(name, "w") == 0 || strcmp(name, "wq") == 0 || strcmp(name, "x") == 0) {
        const char *path = *arg != 0 ? arg : filename;
        if (strcmp(name, "x") == 0 && !vi_dirty && *arg == 0) {
            done = 1;
        } else if (*path == 0) {
            message = "No file name";
        } else if (vi_save(path) != 0) {
            message = "Could not write file";
        } else {
            if (*arg != 0)
                strcpy(filename, arg);
            message = "File written";
            done = strcmp(name, "w") != 0;
        }
    } else if (strcmp(name, "q") == 0 && *arg == 0) {
        if (vi_dirty && !force)
            message = "Unsaved changes (use :q! to discard)";
        else
            done = 1;
    } else if (strcmp(name, "e") == 0) {
        const char *path = *arg ? arg : filename;
        if (vi_dirty && !force) {
            message = "Unsaved changes (use :e! to discard)";
        } else if (*path == 0) {
            message = "No file name";
        } else if (vi_load(path) != 0) {
            message = "Could not open file";
        } else if (*arg != 0) {
            strcpy(filename, arg);
        }
    } else if (strcmp(name, "help") == 0) {
        message = "i/a/o insert  v/V select  d/c/y operators  p paste  u/Ctrl-R undo/redo";
    } else if (*name >= '0' && *name <= '9' && *arg == 0) {
        int n = 0;
        while (*name >= '0' && *name <= '9')
            n = min(COUNT_MAX, n * 10 + *name++ - '0');
        if (*name == 0)
            vi_cursor = normal_position(first_nonblank(line_number(n)));
        else
            message = "Invalid line number";
    } else if (*name != 0) {
        message = "Unknown command (try :help)";
    }
}

/** Edit or accept a colon command or search prompt. */
static void command_key(int key)
{
    if (key == VI_KEY_ESC) {
        mode = NORMAL;
    } else if (key == '\n' || key == '\r') {
        command[command_len] = 0;
        if (mode == EX) {
            ex_command();
        } else {
            if (command_len > 1)
                strcpy(pattern, command + 1);
            search_dir = command[0] == '/' ? 1 : -1;
            find_pattern(search_dir, 1);
        }
        mode = NORMAL;
    } else if (key == 127 || key == 8) {
        if (command_len > 1)
            command[--command_len] = 0;
        else
            mode = NORMAL;
    } else if (key >= 32 && key < 127 && command_len < COMMAND_CAP - 1) {
        command[command_len++] = (char)key;
        command[command_len] = 0;
    }
}

/** Initialize a command line with its colon or search prompt character. */
static void start_command(int key)
{
    mode = key == ':' ? EX : FIND;
    command[0] = (char)key;
    command[1] = 0;
    command_len = 1;
}

/** Locate the requested occurrence for a same-line f/F/t/T motion. */
static int find_char(int key, int kind, int steps)
{
    int pos = vi_cursor;
    int direction = kind == 'f' || kind == 't' ? 1 : -1;
    int end = direction > 0 ? vi_line_end(pos) : vi_line_start(pos) - 1;
    while (steps > 0) {
        pos += direction;
        if ((direction > 0 && pos >= end) || (direction < 0 && pos <= end))
            return -1;
        if (vi_text[pos] == key)
            --steps;
    }
    if (kind == 't' || kind == 'T')
        pos -= direction;
    return pos;
}

/** Dispatch normal and visual commands, including counts and pending operators. */
static void normal_key(int key)
{
    int steps;
    int target = -1;
    int inclusive = 0;
    int linewise = 0;
    int pos = vi_cursor;
    int op;

    if (key == VI_KEY_ESC) {
        mode = NORMAL;
        count = pending = prefix = 0;
        return;
    }
    if (prefix == 0 && key >= '0' && key <= '9' && (key != '0' || count != 0)) {
        count = min(COUNT_MAX, count * 10 + key - '0');
        return;
    }
    steps = count > 0 ? count : 1;
    if (pending != 0)
        steps = min(COUNT_MAX, steps * operator_count);
    op = pending;

    if (prefix == 'g') {
        if (key == 'g') {
            target = first_nonblank(line_number(steps));
            linewise = 1;
        }
    } else if (prefix == 'Z') {
        if (key == 'Q') {
            done = 1;
        } else if (key == 'Z') {
            strcpy(command, ":x");
            ex_command();
        }
    } else if (prefix == 'r') {
        int end = min(vi_line_end(pos), pos + steps);
        if (key >= 32 && key < 256 && end > pos && vi_begin_change() == 0) {
            while (pos < end) {
                char ch = (char)key;
                splice(pos, pos + 1, &ch, 1);
                ++pos;
            }
            vi_end_change();
            vi_cursor = normal_position(pos - 1);
        }
    } else if (prefix != 0) {
        target = find_char(key, prefix, steps);
        inclusive = target >= pos;
        if (target < 0)
            message = "Character not found";
    } else if (key == 'g' || key == 'f' || key == 'F' || key == 't' || key == 'T' ||
               (mode == NORMAL && op == 0 && (key == 'Z' || key == 'r'))) {
        prefix = key;
        return;
    } else if (op != 0 && key == op) {
        target = vertical(pos, 1, steps - 1);
        linewise = 1;
    } else if (key == 'G') {
        target = first_nonblank(count > 0 ? line_number(steps) : last_line());
        linewise = 1;
    } else {
        target = motion(key, steps, &inclusive, &linewise);
    }
    if (target >= 0) {
        if (op != 0) {
            /* Vim treats cw on a word like ce. */
            if (op == 'c' && prefix == 0 && key == 'w' && pos < vi_len &&
                word_class(vi_text[pos]) != 0) {
                target = pos;
                if (target + 1 >= vi_len ||
                    word_class(vi_text[target + 1]) != word_class(vi_text[target]))
                    --steps;
                while (steps-- > 0)
                    target = word_motion(target, 'e');
                inclusive = 1;
            }
            apply_motion(op, target, inclusive, linewise);
        } else {
            vi_cursor = normal_position(target);
        }
    } else if (prefix == 0 && op == 0) {
        if (mode == VISUAL || mode == VISUAL_LINE) {
            if (key == 'd' || key == 'x' || key == 'c' || key == 'y') {
                int start, end;
                int whole = mode == VISUAL_LINE;
                selection(&start, &end);
                mode = NORMAL;
                operate(key == 'x' ? 'd' : key, start, end, whole);
            } else if (key == 'v' || key == 'V') {
                int next = key == 'v' ? VISUAL : VISUAL_LINE;
                mode = mode == next ? NORMAL : next;
            }
        } else if (key == 'd' || key == 'c' || key == 'y') {
            pending = key;
            operator_count = steps;
            count = 0;
            return;
        } else if (key == 'D' || key == 'C') {
            apply_motion(key == 'D' ? 'd' : 'c', vi_line_end(pos), 0, 0);
        } else if (key == 'Y') {
            apply_motion('y', vertical(pos, 1, steps - 1), 0, 1);
        } else if (key == 'x' || key == VI_KEY_DELETE) {
            operate('d', pos, min(vi_line_end(pos), pos + steps), 0);
        } else if (key == 'X') {
            operate('d', max(vi_line_start(pos), pos - steps), pos, 0);
        } else if (key == 'i' || key == 'I' || key == 'a' || key == 'A') {
            if (key == 'I')
                pos = first_nonblank(pos);
            else if (key == 'A')
                pos = vi_line_end(pos);
            else if (key == 'a' && pos < vi_line_end(pos))
                ++pos;
            begin_insert(pos);
        } else if (key == 'o' || key == 'O') {
            pos = key == 'o' ? vi_line_end(pos) : vi_line_start(pos);
            if (begin_insert(pos)) {
                if (!splice(pos, pos, "\n", 1)) {
                    vi_end_change();
                    mode = NORMAL;
                } else if (key == 'O') {
                    vi_cursor = pos;
                }
            }
        } else if (key == 'p' || key == 'P') {
            paste(key == 'P', steps);
        } else if (key == 'v' || key == 'V') {
            anchor = pos;
            mode = key == 'v' ? VISUAL : VISUAL_LINE;
        } else if (key == 'u' || key == 18) {
            int result = 0;
            while (steps-- > 0) {
                result = key == 'u' ? vi_undo() : vi_redo();
                if (result != 0)
                    break;
            }
            if (result != 0)
                message = key == 'u' ? "Oldest change" : "Newest change";
            vi_cursor = normal_position(vi_cursor);
        } else if (key == ':' || key == '/' || key == '?') {
            start_command(key);
        } else if (key == 'n' || key == 'N') {
            find_pattern(key == 'n' ? search_dir : -search_dir, steps);
        }
    }
    count = pending = prefix = 0;
}

/** Return the mode indicator used by the screen status line. */
static const char *mode_name(void)
{
    if (mode == INSERT)
        return "-- INSERT --";
    if (mode == VISUAL)
        return "-- VISUAL --";
    if (mode == VISUAL_LINE)
        return "-- VISUAL LINE --";
    return "[NORMAL]";
}

/** Open an optional file, then run the modal key loop until quit or EOF.
 * @return 0 on exit, or 1 if startup failed.
 */
int main(int argc, char **argv)
{
    if (argc > 2) {
        print("Usage: vi [FILE]\n");
        return 1;
    }
    vi_init();
    if (argc == 2) {
        if (strlen(argv[1]) >= PATH_CAP || vi_load(argv[1]) != 0) {
            print("vi: could not open file\n");
            return 1;
        }
        strcpy(filename, argv[1]);
    }
    vi_screen_init();
    while (!done) {
        char status[PATH_CAP + 32];
        int key;
        int start = 0;
        int end = 0;
        if (mode == VISUAL || mode == VISUAL_LINE)
            selection(&start, &end);
        strcpy(status, mode_name());
        strcat(status, vi_dirty ? " [+] " : " ");
        strcat(status, filename[0] ? filename : "[No Name]");
        vi_screen_draw(vi_text, (unsigned)vi_len, (unsigned)vi_cursor,
                       status, message, mode == EX || mode == FIND ? command : 0,
                       (unsigned)start, (unsigned)end);
        key = vi_screen_read();
        message = "";
        if (key == 4) /* The simulator sends EOT when its input closes. */
            break;
        if (mode == INSERT)
            insert_key(key);
        else if (mode == EX || mode == FIND)
            command_key(key);
        else
            normal_key(key);
    }
    vi_screen_finish();
    return 0;
}

/** @} */
