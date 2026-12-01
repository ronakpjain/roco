#include "lib.h"
#include "shell_commands.h"

/** @file
 * @brief Shell filesystem commands: cat, ls, pwd, cd, mkdir, rmdir, mv, rm, df.
 * @ingroup shell_commands
 * These handlers use the same user syscall wrappers as programs under
 * `/bin`; they never access kernel data directly.
 */

/** Print a file to descriptor 1.
 */
void shell_show_file(const char *path)
{
    char buffer[128];
    int fd;
    int n;

    fd = open(path, O_RDONLY);
    if (fd < 0) {
        print("cat: cannot open ");
        print(path);
        print(".\n");
        return;
    }
    for (;;) {
        n = read(fd, buffer, sizeof(buffer));
        if (n <= 0)
            break;
        write(1, buffer, n);
    }
    close(fd);
}

/** List a directory, one `d name` or `- name` line per entry.
 */
void shell_list_dir(char *path)
{
    char name[32];
    int fd;
    int type;
    int index;

    if (*path == 0)
        path = ".";
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        print("ls: cannot open ");
        print(path);
        print(".\n");
        return;
    }
    for (index = 0; ; ++index) {
        type = readdir(fd, index, name, sizeof(name));
        if (type == 0)
            break;
        if (type < 0) {
            print("ls: not a directory.\n");
            break;
        }
        if (type == FS_DIR)
            print("d ");
        else
            print("- ");
        print(name);
        print("\n");
    }
    close(fd);
}

/** Print the absolute working directory. */
void shell_show_cwd(void)
{
    char path[96];
    if (getcwd(path, sizeof(path)) == 0) {
        print(path);
        print("\n");
    } else
        print("pwd: failed.\n");
}

/** Change the working directory.
 */
void shell_change_dir(char *path)
{
    if (*path == 0)
        path = "/";
    if (chdir(path) != 0) {
        print("cd: cannot enter ");
        print(path);
        print(".\n");
    }
}

/** Create a directory.
 */
void shell_make_dir(char *path)
{
    if (*path == 0)
        print("Usage: mkdir <path>\n");
    else if (mkdir(path) != 0)
        print("mkdir: cannot create directory.\n");
}

/** Remove an empty directory.
 */
void shell_remove_dir(char *path)
{
    if (*path == 0)
        print("Usage: rmdir <path>\n");
    else if (rmdir(path) != 0)
        print("rmdir: cannot remove directory.\n");
}

/** Move a file or directory to a second path.
 */
void shell_move_file(char *args)
{
    char *from = args;
    char *to = args;

    while (*to != 0 && *to != ' ' && *to != '\t')
        ++to;
    if (*to == 0) {
        print("Usage: mv <from> <to>\n");
        return;
    }
    *to = 0;
    ++to;
    while (*to == ' ' || *to == '\t')
        ++to;
    if (*from == 0 || *to == 0) {
        print("Usage: mv <from> <to>\n");
        return;
    }
    if (rename(from, to) != 0)
        print("mv: cannot move file.\n");
}

/** Remove a file.
 */
void shell_remove_file(char *path)
{
    if (*path == 0)
        print("Usage: rm <path>\n");
    else if (unlink(path) != 0)
        print("rm: cannot remove file.\n");
}

/** Print free block and inode counts from SYS_FSINFO. */
void shell_show_space(void)
{
    int info[4];
    if (fsinfo(info) != 0) {
        print("df: failed.\n");
        return;
    }
    print("blocks ");
    print_num(info[1]);
    print("/");
    print_num(info[0]);
    print(" free, inodes ");
    print_num(info[3]);
    print("/");
    print_num(info[2]);
    print(" free\n");
}
