#include "lib.h"
#include "editor.h"
#include "shell_commands.h"

/** @file
 * @brief Interactive shell: line input, history, and command dispatch.
 * @ingroup shell_commands
 * The shell runs in user mode on hart 0. It owns console descriptor 0 and
 * polls `readchar()` so background jobs keep running; command handlers in
 * shell_fs.c, shell_jobs.c, and editor.c do the actual work.
 */

/// Maximum command-line length, including the terminating NUL.
#define LINE_CAP 80
/// Number of retained command-history entries.
#define HIST_COUNT 8

/* Command history for the shell prompt (editor lines are not recorded).
   Up recalls older entries, down moves toward a blank line. */
static char history[HIST_COUNT][LINE_CAP];
static int hist_used;
static int hist_pos;

/** Append a nonempty command to the fixed history ring.
 *
 * @param line Command text; empty lines are ignored.
 */
static void history_push(const char *line)
{
    int i;

    if (*line == 0)
        return;
    if (hist_used == HIST_COUNT) {
        for (i = 1; i < HIST_COUNT; ++i)
            strcpy(history[i - 1], history[i]);
        --hist_used;
    }
    strcpy(history[hist_used], line);
    ++hist_used;
    hist_pos = hist_used;
}

/** Recall the previous or next history entry into the input line.
 *
 * @param line Editable input buffer.
 * @param n Current line length, updated to the recalled length.
 * @param direction -1 for older entries, 1 for newer entries.
 */
static void history_move(char *line, int *n, int direction)
{
    hist_pos += direction;
    if (hist_pos < 0)
        hist_pos = 0;
    if (hist_pos > hist_used)
        hist_pos = hist_used;
    if (hist_pos == hist_used) {
        *n = 0;
    } else {
        strcpy(line, history[hist_pos]);
        *n = (int)strlen(line);
    }
    print("\rroco_os> ");
    line[*n] = 0;
    print(line);
    print("\x1b[K");
}

/* Read the rest of an arrow-key sequence after ESC. Accepts both the
   ANSI form (ESC [ A) and the application-cursor form (ESC O A) that
   xterm-style terminals send after leaving programs like bash. Yields
   while waiting so background jobs keep running; gives up on anything
   unexpected (already-consumed bytes are dropped). */
/** Decode an ANSI or application-cursor arrow sequence after ESC.
 * Yields while waiting so background jobs keep running.
 *
 * @return -1 for Up, 1 for Down, or 0 for any other sequence.
 */
static int read_arrow(void)
{
    int tries = 0;
    int ch;

    while (tries < 5000) {
        ch = readchar();
        if (ch == '[' || ch == 'O')
            break;
        if (ch >= 0)
            return 0;
        if ((tries & 63) == 0)
            yield();
        ++tries;
    }
    if (ch != '[' && ch != 'O')
        return 0;
    tries = 0;
    for (;;) {
        ch = readchar();
        if (ch == 'A')
            return -1;
        if (ch == 'B')
            return 1;
        if (ch >= 0)
            return 0;
        if ((tries & 63) == 0)
            yield();
        ++tries;
        if (tries > 5000)
            return 0;
    }
}

/** Split and dispatch one shell command line.
 *
 * @param line Mutable command text; the command word is NUL-terminated.
 * @param editing Set to 1 when the command enters the editor.
 * @return 1 when the shell should exit, 0 otherwise.
 */
static int command(char *line, int *editing)
{
    char *args;

    while (*line == ' ' || *line == '\t')
        ++line;
    if (*line == 0)
        return 0;
    args = line;
    while (*args != 0 && *args != ' ' && *args != '\t')
        ++args;
    if (*args != 0) {
        *args = 0;
        ++args;
        while (*args == ' ' || *args == '\t')
            ++args;
    }

    if (strcmp(line, "help") == 0)
        print("Commands: help, hart, echo, ls, cat, pwd, cd, mkdir, rmdir, mv, rm, df, run, jobs, ps, kill, sleep, uptime, wait, vi, cc, edit, script, install, exit\n"
        "run PROGRAM [0|1] [-- ARGS...] [&]; vi [FILE]; cc SOURCE OUTPUT\n");
    else if (strcmp(line, "hart") == 0) {
        if (gethart() == 0)
            print("hart 0\n");
        else
            print("hart 1\n");
    } else if (strcmp(line, "echo") == 0) {
        print(args);
        print("\n");
    } else if (strcmp(line, "ls") == 0)
        shell_list_dir(args);
    else if (strcmp(line, "cat") == 0)
        shell_show_file(args);
    else if (strcmp(line, "pwd") == 0)
        shell_show_cwd();
    else if (strcmp(line, "cd") == 0)
        shell_change_dir(args);
    else if (strcmp(line, "mkdir") == 0)
        shell_make_dir(args);
    else if (strcmp(line, "rmdir") == 0)
        shell_remove_dir(args);
    else if (strcmp(line, "mv") == 0)
        shell_move_file(args);
    else if (strcmp(line, "rm") == 0)
        shell_remove_file(args);
    else if (strcmp(line, "df") == 0)
        shell_show_space();
    else if (strcmp(line, "ps") == 0 && *args == 0)
        shell_show_ps();
    else if (strcmp(line, "kill") == 0)
        shell_kill_job(args);
    else if (strcmp(line, "sleep") == 0)
        shell_sleep_ticks(args);
    else if (strcmp(line, "uptime") == 0 && *args == 0)
        shell_show_uptime();
    else if (strcmp(line, "run") == 0)
        shell_run_job(args);
    else if (strcmp(line, "vi") == 0)
        shell_run_tool("/bin/vi", args);
    else if (strcmp(line, "cc") == 0)
        shell_run_tool("/bin/cc", args);
    else if (strcmp(line, "install") == 0)
        shell_install_kernel(args);
    else if (strcmp(line, "jobs") == 0)
        shell_show_job(0);
    else if (strcmp(line, "wait") == 0)
        shell_show_job(1);
    else if (strcmp(line, "edit") == 0) {
        editor_open(args);
        *editing = 1;
        if (*args != 0) {
            print("Editing ");
            print(args);
            print(".\n");
        }
        print("Append text or use .list, .set N text, .del N, .clear, .save, .quit.\n");
    } else if (strcmp(line, "script") == 0 && *args == 0)
        script_run();
    else if (strcmp(line, "exit") == 0)
        return 1;
    else
        print("Unknown command; try help.\n");
    return 0;
}

/** Shell entry point.
 * Prints `/motd`, then consumes console bytes until `exit`, Ctrl-D, or EOF.
 * Arrow keys edit history, backspace removes characters, and Enter hands
 * the line to the dispatcher or the editor.
 *
 * @return 0 after a normal exit, or 1 when started on the wrong hart.
 */
int main(void)
{
    char line[LINE_CAP];
    int n = 0;
    int overflow = 0;
    int saw_cr = 0;
    int ch;
    int editing = 0;

    if (gethart() != 0)
        return 1;
    shell_show_file("/motd");
    print("roco_os user shell; type help.\nroco_os> ");
    for (;;) {
        ch = readchar();
        if (ch < 0)
            continue;
        if (ch == 4)  /* Host EOF is sent as EOT. */
            break;
        if (ch == '\n' && saw_cr) {
            saw_cr = 0;
            continue;
        }
        saw_cr = (ch == '\r');
        if (ch == '\r' || ch == '\n') {
            print("\n");
            if (overflow)
                print("Line too long.\n");
            else {
                /* command() NUL-terminates the command word in place,
                   so keep a copy for history first. */
                char full[LINE_CAP];
                int done;
                line[n] = 0;
                if (editing) {
                    editing = editor_line(line);
                } else {
                    strcpy(full, line);
                    done = command(line, &editing);
                    if (done)
                        break;
                    if (!editing)
                        history_push(full);
                }
            }
            n = 0;
            overflow = 0;
            if (editing)
                print("edit> ");
            else
                print("roco_os> ");
        } else if (ch == 3) {
            n = 0;
            overflow = 0;
            hist_pos = hist_used;
            print(editing ? "^C\nedit> " : "^C\nroco_os> ");
        } else if (!overflow) {
            if (ch == 27 && !editing) {
                int move = read_arrow();
                if (move != 0)
                    history_move(line, &n, move);
            } else if (ch == 8 || ch == 127) {
                if (n > 0) {
                    --n;
                    print("\x08 \x08");
                }
            } else if ((ch >= 32 && ch < 127) || ch == '\t') {
                if (n < LINE_CAP - 1) {
                    line[n] = ch == '\t' ? ' ' : (char)ch;
                    write(1, line + n, 1);
                    ++n;
                } else {
                    overflow = 1;
                }
            }
        }
    }
    print("Bye.\n");
    return 0;
}
