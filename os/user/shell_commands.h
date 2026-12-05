#ifndef ROCO_OS_SHELL_COMMANDS_H
#define ROCO_OS_SHELL_COMMANDS_H

/** @file
 * @brief Shell command handlers shared by shell.c and the command modules.
 * @defgroup shell_commands User shell
 * Each handler receives the raw argument tail from the command dispatcher.
 * Commands print their own diagnostics and return no status; the shell
 * keeps running after an invalid argument or a failed operation.
 * @{
 */

/* Filesystem commands (shell_fs.c). */
/** @brief Print a file to the console.
 *
 * @param path File path.
 */
void shell_show_file(const char *path);
/** @brief List a directory.
 *
 * @param path Directory path, or an empty string for the current directory.
 */
void shell_list_dir(char *path);
/** @brief Print the current working directory.
 */
void shell_show_cwd(void);
/** @brief Change the working directory.
 *
 * @param path Directory path; empty means the root.
 */
void shell_change_dir(char *path);
/** @brief Create a directory.
 *
 * @param path New directory path.
 */
void shell_make_dir(char *path);
/** @brief Remove an empty directory.
 *
 * @param path Directory path.
 */
void shell_remove_dir(char *path);
/** @brief Move a file or directory.
 *
 * @param args Source and destination paths.
 */
void shell_move_file(char *args);
/** @brief Remove a file.
 *
 * @param path File path.
 */
void shell_remove_file(char *path);
/** @brief Print free block and inode counts.
 */
void shell_show_space(void);

/* Job and timer commands (shell_jobs.c). */
/** @brief Launch a bundled or /bin program in the background or foreground.
 *
 * @param args Program name, optional hart, and optional &.
 */
void shell_run_job(char *args);
/** @brief Run a bundled interactive tool with arguments and console access. */
void shell_run_tool(const char *path, char *args);

/** Install a boot packet from the filesystem and reboot. */
void shell_install_kernel(char *args);
/** @brief Print one status line for the shell and each job slot.
 */
void shell_show_ps(void);
/** @brief Stop a job by pid.
 *
 * @param args Process id text.
 */
void shell_kill_job(char *args);
/** @brief Sleep for a number of timer ticks.
 *
 * @param args Decimal tick count.
 */
void shell_sleep_ticks(char *args);
/** @brief Print the low 32 bits of mtime.
 */
void shell_show_uptime(void);
/** @brief Print job status, optionally waiting for active jobs.
 *
 * @param wait Nonzero to wait for active jobs to finish.
 */
void shell_show_job(int wait);

/** @} */

#endif
