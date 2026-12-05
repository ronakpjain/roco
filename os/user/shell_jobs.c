#include "lib.h"
#include "shell_commands.h"

/** @file
 * @brief Shell job and timer commands: run, jobs, wait, ps, kill, sleep, uptime.
 * @ingroup shell_commands
 * Job slots are published by the shell through SYS_RUN_JOB, SYS_SPAWN,
 * SYS_JOB_STATUS, SYS_KILL, and SYS_FG. The display name is tracked only
 * in user memory; the kernel owns the actual slot state.
 */

static void job_line(const char *name, int state);
static const char *slot_name(int slot);

/// Shell-side display name for each job slot.
static char job_name[3][32];

/** Split arguments in place and NUL-terminate the argument vector.
 * Only an unquoted final ampersand requests background execution.
 * @return Argument count, or -1 for invalid quoting or too many arguments.
 */
static int split_args(char *args, const char **argv, int capacity, int *background)
{
    char *out = args;
    int count = 0;

    *background = 0;
    while (*args != 0) {
        int quote = 0;
        while (*args == ' ' || *args == '\t')
            ++args;
        if (*args == 0)
            break;
        if (*args == '&' && (args[1] == 0 || args[1] == ' ' || args[1] == '\t')) {
            ++args;
            while (*args == ' ' || *args == '\t')
                ++args;
            if (*args != 0)
                return -1;
            *background = 1;
            break;
        }
        if (count == capacity)
            return -1;
        argv[count++] = out;
        while (*args != 0) {
            int ch = *args;
            if (quote == 0 && (ch == ' ' || ch == '\t')) {
                ++args;
                break;
            }
            ++args;
            if (ch == quote) {
                quote = 0;
            } else if (quote == 0 && (ch == '\'' || ch == '"')) {
                quote = ch;
            } else {
                if (ch == '\\' && quote != '\'') {
                    if (*args == 0)
                        return -1;
                    ch = *args++;
                }
                *out++ = (char)ch;
            }
        }
        if (quote != 0)
            return -1;
        *out++ = 0;
    }
    argv[count] = 0;
    return count;
}

/** Yield while a foreground job is active, then return its terminal state. */
static int wait_for_slot(int slot)
{
    int state;
    do {
        state = syscall(SYS_JOB_STATUS, slot, 0);
        if (state == JOB_ACTIVE || state == JOB_ACTIVE + 1)
            yield();
    } while (state == JOB_ACTIVE || state == JOB_ACTIVE + 1);
    return state;
}

void shell_install_kernel(char *args)
{
    const char *argv[3];
    int background;
    int count = split_args(args, argv, 2, &background);
    int persistent = count == 2 && strcmp(argv[0], "-f") == 0;
    int result;

    if (background || (count != 1 && !persistent)) {
        print("Usage: install [-f] PACKET\n");
        return;
    }
    /* A successful install reboots and never returns here. */
    result = syscall(SYS_INSTALL, (int)argv[persistent], persistent);
    print("install: failed (");
    print_num(result);
    print(").\n");
}

/** Run a shell tool on hart 0 with the console and wait for it to finish. */
void shell_run_tool(const char *path, char *args)
{
    const char *argv[9];
    const char *name = path + 5; /* All shell tools are under /bin. */
    int background;
    int slot;
    int state;

    argv[0] = path;
    if (split_args(args, argv + 1, 7, &background) < 0 || background) {
        print("Invalid tool arguments.\n");
        return;
    }
    slot = spawnfg(path, 0, argv);
    if (slot == JOB_BUSY) {
        print("No free job slot; wait for a job to finish.\n");
        return;
    }
    if (slot != JOB_WORKER && slot != JOB_COUNTDOWN) {
        print("Could not start tool.\n");
        return;
    }
    strcpy(job_name[slot], name);
    state = wait_for_slot(slot);
    if (state != JOB_DONE)
        job_line(name, state);
}

/** Print which hart a launch was assigned to.
 * @param hart Target hart (0 or 1).
 */
static void started_on(int hart)
{
    if (hart == 0)
        print("Started on hart 0.\n");
    else
        print("Started on hart 1.\n");
}

/** Parse and launch `run PROGRAM [0|1] [-- ARGS...] [&]`.
 * Bundled worker/countdown names use the fixed job ids; any other name is
 * treated as a path under `/bin` (or an absolute path) and spawned into a
 * free slot. A foreground launch hands the console to the job and waits.
 */
void shell_run_job(char *args)
{
    char prog[80];
    char path[96];
    const char *argv[9];
    int n = 0;
    int id = 0;
    int result;
    int hart = 1;
    int background = 0;
    int slot = 0;
    int argc = 0;

    while (*args != 0 && *args != ' ' && *args != '\t') {
        if (n + 1 < 80)
            prog[n++] = *args;
        ++args;
    }
    prog[n] = 0;
    while (*args == ' ' || *args == '\t')
        ++args;
    if ((*args == '0' || *args == '1') &&
        (args[1] == ' ' || args[1] == '\t' || args[1] == '&' ||
         args[1] == 0)) {
        hart = *args - '0';
        ++args;
        while (*args == ' ' || *args == '\t')
            ++args;
    }
    if (args[0] == '-' && args[1] == '-' &&
        (args[2] == 0 || args[2] == ' ' || args[2] == '\t'))
        argc = split_args(args + 2, argv + 1, 7, &background);
    else
        argc = split_args(args, argv + 1, 0, &background);
    if (argc < 0 || prog[0] == 0) {
        print("Usage: run PROGRAM [0|1] [-- ARGS...] [&]\n");
        return;
    }
    if (argc == 0 && strcmp(prog, "worker") == 0)
        id = JOB_WORKER;
    else if (argc == 0 && strcmp(prog, "countdown") == 0)
        id = JOB_COUNTDOWN;
    if (id != 0) {
        result = syscall(SYS_RUN_JOB, id, hart);
        if (result == 0) {
            strcpy(job_name[id], prog);
            slot = id;
        } else if (result == JOB_BUSY)
            print("That program is already active.\n");
        else
            print("Could not start job.\n");
        if (slot == 0)
            return;
        if (background)
            started_on(hart);
        else if (syscall(SYS_FG, slot, 0) == 0)
            shell_show_job(1);
        else
            print("Could not start job.\n");
        return;
    }
    if (strchr(prog, '/') != 0)
        strcpy(path, prog);
    else {
        strcpy(path, "/bin/");
        strcat(path, prog);
    }
    {
        int info[4];
        if (stat(path, info) != 0 || info[STAT_TYPE] != FS_FILE) {
            print("No such program.\n");
            return;
        }
    }
    argv[0] = path;
    if (background)
        result = spawnv(path, hart, argv);
    else
        result = spawnfg(path, hart, argv);
    if (result == JOB_WORKER || result == JOB_COUNTDOWN)
        slot = result;
    else if (result == JOB_BUSY)
        print("No free job slot; wait for a job to finish.\n");
    else
        print("Could not start job.\n");
    if (slot == 0)
        return;
    strncpy(job_name[slot], prog, sizeof(job_name[slot]) - 1);
    if (background)
        started_on(hart);
    else
        job_line(slot_name(slot), wait_for_slot(slot));
}

/* ps always prints a line per pid, including slots no job owns: a killed
   or never-used slot reports itself idle instead of leaving the "pid N "
   prefix dangling. jobs/wait keep their compact form via job_line(). */
/** Print one `ps` line, including idle slots.
 * @param pid Process id to display.
 * @param slot Job slot index.
 * @param status Value from SYS_JOB_STATUS.
 */
static void ps_line(int pid, int slot, int status)
{
    print("pid ");
    print_num(pid);
    print(" ");
    if (status != JOB_IDLE) {
        job_line(slot_name(slot), status);
        return;
    }
    print(slot_name(slot));
    print(": idle.\n");
}

/** Print the shell and both job slots with their current state. */
void shell_show_ps(void)
{
    print("pid 1 shell: active on hart 0.\n");
    ps_line(2, JOB_WORKER, syscall(SYS_JOB_STATUS, JOB_WORKER, 0));
    ps_line(3, JOB_COUNTDOWN, syscall(SYS_JOB_STATUS, JOB_COUNTDOWN, 0));
}

/** Parse `kill <pid>` and retire the job slot.
 */
void shell_kill_job(char *args)
{
    int pid = 0;

    while (*args >= '0' && *args <= '9') {
        pid = pid * 10 + (*args - '0');
        ++args;
    }
    while (*args == ' ' || *args == '\t')
        ++args;
    if (pid < 2 || pid > 3 || *args != 0)
        print("Usage: kill <pid>\n");
    else if (syscall(SYS_KILL, pid, 0) != 0)
        print("kill: failed.\n");
}

/** Parse `sleep <ticks>` and park the calling task.
 */
void shell_sleep_ticks(char *args)
{
    unsigned ticks = 0;

    if (*args < '0' || *args > '9') {
        print("Usage: sleep <ticks>\n");
        return;
    }
    while (*args >= '0' && *args <= '9') {
        ticks = ticks * 10u + (unsigned)(*args - '0');
        ++args;
    }
    while (*args == ' ' || *args == '\t')
        ++args;
    if (*args != 0) {
        print("Usage: sleep <ticks>\n");
        return;
    }
    sleep(ticks);
}

/** Print the low 32 bits of `mtime`. */
void shell_show_uptime(void)
{
    print("ticks ");
    print_unum(uptime());
    print("\n");
}

/** Return the display name for a job slot.
 * @param slot Job slot index.
 * @return Program name, defaulting to worker or countdown.
 */
static const char *slot_name(int slot)
{
    if (job_name[slot][0] != 0)
        return job_name[slot];
    if (slot == JOB_WORKER)
        return "worker";
    return "countdown";
}

/** Print one job status line from a SYS_JOB_STATUS value.
 * @param name Display name.
 * @param state JOB_IDLE, JOB_ACTIVE+hart, JOB_DONE+status, or JOB_FAULT+cause.
 */
static void job_line(const char *name, int state)
{
    if (state == JOB_IDLE)
        return;
    print(name);
    if (state == JOB_ACTIVE)
        print(": active on hart 0.\n");
    else if (state == JOB_ACTIVE + 1)
        print(": active on hart 1.\n");
    else if (state == JOB_DONE)
        print(": completed successfully.\n");
    else if (state >= JOB_FAULT) {
        print(": stopped by a user-mode fault (cause ");
        print_num(state - JOB_FAULT);
        print(").\n");
    }
    else
        print(": failed.\n");
}

/** Print current job status, optionally waiting for active jobs.
 */
void shell_show_job(int wait)
{
    int worker;
    int countdown;
    do {
        worker = syscall(SYS_JOB_STATUS, JOB_WORKER, 0);
        countdown = syscall(SYS_JOB_STATUS, JOB_COUNTDOWN, 0);
    } while (wait && (worker == JOB_ACTIVE || worker == JOB_ACTIVE + 1 ||
                      countdown == JOB_ACTIVE || countdown == JOB_ACTIVE + 1));

    if (worker == JOB_IDLE && countdown == JOB_IDLE)
        print("No job yet.\n");
    job_line(slot_name(JOB_WORKER), worker);
    job_line(slot_name(JOB_COUNTDOWN), countdown);
}
