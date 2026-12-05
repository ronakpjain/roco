#include "native_cc.h"
#include "native_emit.h"
#include "syscall.h"
#include "lib.h"

/** @file
 * @brief Guest C compiler driver: read SOURCE, compile, publish OUTPUT.
 * @defgroup native_compiler Native C compiler
 * @ingroup user_runtime
 * @{
 *
 * `cc SOURCE OUTPUT` reads a source file from the RAM filesystem, runs the
 * freestanding frontend in native_cc.c, and publishes the packed roco
 * executable through native_emit.c.  `cc -B SOURCE OUTPUT` selects the
 * builder image layout (flag 5: 256 KiB text, 64 KiB data) instead of the
 * ordinary image ABI.  The image is assembled in a private directory from
 * make_temp_dir() and published with replace_file() only after the whole
 * compile succeeds, so a diagnostic never clobbers a previously working
 * binary and concurrent cc jobs never share scratch paths.
 *
 * A builder-loaded seed compiler has a 128 KiB heap and accepts up to
 * 120 KiB of preprocessed source.  The source is rejected before
 * allocation when it exceeds that bound, so the frontend's parse state and
 * the emitter's scratch streams keep their own memory budgets.
 */

/// Largest source file the driver accepts in its heap workspace.
#define CC_MAX_SOURCE (120 * 1024)
/// Kernel SYS_WRITE cap; diagnostics larger than this are split.
#define CC_WRITE_CHUNK 4096

/** @brief Write a diagnostic string to descriptor 2 in bounded chunks.
 *
 * @param text NUL-terminated message.
 */
static void err(const char *text)
{
    const char *p = text;
    int left = (int)strlen(text);

    while (left > 0) {
        int chunk = left > CC_WRITE_CHUNK ? CC_WRITE_CHUNK : left;
        int n = write(2, p, chunk);
        if (n == SYS_AGAIN) {
            yield();
            continue;
        }
        if (n <= 0)
            return;
        p += n;
        left -= n;
    }
}

/** @brief Write a nonnegative decimal integer to descriptor 2.
 *
 * @param value Value to print.
 */
static void err_num(int value)
{
    char digits[12];
    int n = 0;

    if (value == 0) {
        write(2, "0", 1);
        return;
    }
    while (value > 0 && n < 12) {
        digits[n] = (char)('0' + value % 10);
        value = value / 10;
        ++n;
    }
    while (n > 0) {
        --n;
        write(2, digits + n, 1);
    }
}

/** @brief Report a frontend diagnostic with its source line and column.
 *
 * The caller must still own `source`; the offset is clamped to the source
 * length so an error at end of file still reports a valid location.
 *
 * @param path Source path shown in the diagnostic.
 * @param source Source bytes.
 * @param length Source length in bytes.
 * @param offset Byte offset reported by the frontend.
 * @param message Frontend diagnostic text.
 */
static void report_source_error(const char *path, const char *source,
                                int length, int offset, const char *message)
{
    int line = 1;
    int column = 1;
    int i = 0;

    if (offset < 0)
        offset = 0;
    if (offset > length)
        offset = length;
    while (i < offset) {
        if (source[i] == '\n') {
            ++line;
            column = 1;
        } else {
            ++column;
        }
        ++i;
    }
    err("cc: ");
    err(path);
    err(":");
    err_num(line);
    err(":");
    err_num(column);
    err(": error: ");
    err(message);
    err("\n");
}

/** @brief Read at most capacity bytes from a regular file.
 *
 * @param fd Source descriptor.
 * @param buffer Destination bytes.
 * @param capacity Maximum byte count.
 * @return Bytes read, or -1 on failure.
 */
static int read_source(int fd, char *buffer, int capacity)
{
    int done = 0;

    while (done < capacity) {
        int n = read(fd, buffer + done, capacity - done);
        if (n == SYS_AGAIN) {
            yield();
            continue;
        }
        if (n < 0)
            return -1;
        if (n == 0)
            break;
        done += n;
    }
    return done;
}

/** Read a complete regular text input and append its terminator. */
static char *load_text(const char *path, int limit, int *length)
{
    int info[4];
    int fd;
    int size;
    int got;
    char *text;

    if (stat(path, info) != 0 || info[STAT_TYPE] != FS_FILE)
        return (char *)0;
    size = info[STAT_SIZE];
    if (size < 0 || size > limit)
        return (char *)0;
    text = (char *)malloc((unsigned)(size + 1));
    if (text == (char *)0)
        return text;
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        free(text);
        return (char *)0;
    }
    got = read_source(fd, text, size);
    close(fd);
    if (got != size) {
        free(text);
        return (char *)0;
    }
    text[got] = 0;
    *length = got;
    return text;
}

/** @brief Compile one source file into a user executable or a kernel image.
 *
 * @param argc Argument count.
 * @param argv Source, output, and the platform inputs for `-K`.
 * @return 0 on success, or 1 after printing a diagnostic.
 */
int main(int argc, char **argv)
{
    const char *source_path;
    const char *output_path;
    const char *platform_path = (const char *)0;
    char *source;
    char *symbols = (char *)0;
    int got;
    int result;
    int layout = NC_LAYOUT_LEGACY;

    if (argc == 3) {
        source_path = argv[1];
        output_path = argv[2];
    } else if (argc == 4 && strcmp(argv[1], "-B") == 0) {
        layout = NC_LAYOUT_BUILDER;
        source_path = argv[2];
        output_path = argv[3];
    } else if (argc == 6 && strcmp(argv[1], "-K") == 0) {
        int symbols_length;
        layout = NC_LAYOUT_KERNEL;
        source_path = argv[2];
        platform_path = argv[3];
        output_path = argv[5];
        symbols = load_text(argv[4], 4096, &symbols_length);
        if (symbols == (char *)0) {
            err("cc: cannot read platform symbols: ");
            err(argv[4]);
            err("\n");
            return 1;
        }
    } else {
        err("cc: usage: cc [-B] SOURCE OUTPUT\n");
        err("           cc -K SOURCE PLATFORM SYMBOLS OUTPUT\n");
        return 1;
    }

    source = load_text(source_path, CC_MAX_SOURCE, &got);
    if (source == (char *)0) {
        err("cc: cannot read source (limit 122880 bytes): ");
        err(source_path);
        err("\n");
        free(symbols);
        return 1;
    }

    if (nc_begin_layout(layout) != NC_OK) {
        err("cc: cannot start code generator: ");
        err(nc_error());
        err("\n");
        free(source);
        free(symbols);
        nc_abort();
        return 1;
    }
    if (layout == NC_LAYOUT_KERNEL)
        result = nc_compile_kernel(source, got, symbols);
    else
        result = nc_compile(source, got);
    free(symbols);
    if (result != 0) {
        if (nc_compile_error()) {
            report_source_error(source_path, source, got,
                                nc_compile_error_offset(),
                                nc_compile_error_message());
        } else {
            err("cc: backend error: ");
            err(nc_error());
            err("\n");
        }
        free(source);
        nc_abort();
        return 1;
    }
    free(source);
    result = layout == NC_LAYOUT_KERNEL ? nc_finish_kernel(platform_path) : nc_finish();
    if (result != NC_OK) {
        err("cc: cannot finalize output: ");
        err(nc_error());
        err("\n");
        nc_abort();
        return 1;
    }
    if (nc_publish(output_path) != NC_OK) {
        err("cc: cannot write output: ");
        err(nc_error());
        err("\n");
        nc_abort();
        return 1;
    }
    return 0;
}

/** @} */
