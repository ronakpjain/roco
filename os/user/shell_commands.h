#ifndef ROCO_OS_SHELL_COMMANDS_H
#define ROCO_OS_SHELL_COMMANDS_H

/* Filesystem commands (shell_fs.c). */
void shell_show_file(const char *path);
void shell_list_dir(char *path);
void shell_show_cwd(void);
void shell_change_dir(char *path);
void shell_make_dir(char *path);
void shell_remove_dir(char *path);
void shell_move_file(char *args);
void shell_remove_file(char *path);
void shell_show_space(void);

/* Job and timer commands (shell_jobs.c). */
void shell_run_job(char *args);
void shell_show_ps(void);
void shell_kill_job(char *args);
void shell_sleep_ticks(char *args);
void shell_show_uptime(void);
void shell_show_job(int wait);

#endif
