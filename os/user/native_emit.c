#include "native_emit.h"
#include "syscall.h"
#include "lib.h"

/** @file
 * @brief RV32IMA code emitter and packed-image writer for the guest compiler.
 * @ingroup native_compiler
 *
 * RV32IMA code emitter for the guest C compiler.
 *
 * Text and data are streamed to two RAM-filesystem scratch files so the
 * compiler itself does not need a large output buffer inside its user
 * address space.  Branch and call sites are patched in the text file after
 * the frontend has laid out labels.  The ordinary layout keeps the
 * historical 32 KiB text / 8 KiB data image; NC_LAYOUT_BUILDER emits the
 * flag-5 image with 512 KiB text at 0x00400000 and 64 KiB data at
 * 0x00480000.  NC_LAYOUT_KERNEL emits five entry trampolines at
 * 0x10010000 and is published flat behind a 64 KiB platform template, with
 * no executable header or syscall builtins.  Conditional branches are
 * lowered to an inverse branch plus a JAL so text growth cannot overrun the
 * 4 KiB branch range.
 *
 * The generated program keeps the standard ILP32 ABI.  s0 is the frame
 * pointer, a0/a1 are the stack-machine accumulator and right operand, and
 * the expression stack moves sp itself in 16-byte slots.  Moving sp means a
 * call can never overlap live caller temporaries: the callee allocates its
 * frame below the current sp, while caller values live at or above sp.  The
 * 16-byte slot also keeps sp 16-byte aligned at every call.  s1 remains
 * callee-saved for ABI compatibility but the emitter does not use it.
 */

/* Registers. */
#define R_ZERO 0
#define R_RA 1
#define R_SP 2
#define R_T0 5
#define R_T1 6
#define R_T2 7
#define R_S0 8
#define R_S1 9
#define R_A0 10
#define R_A1 11
#define R_A2 12
#define R_A3 13
#define R_A4 14
#define R_A5 15
#define R_A6 16
#define R_A7 17

/* Opcodes. */
#define OPC_LUI 0x37
#define OPC_AUIPC 0x17
#define OPC_JAL 0x6f
#define OPC_JALR 0x67
#define OPC_BRANCH 0x63
#define OPC_LOAD 0x03
#define OPC_STORE 0x23
#define OPC_OP_IMM 0x13
#define OPC_OP 0x33
#define INSN_ECALL 0x00000073

/* Each compile owns a fresh directory from make_temp_dir(), so two cc
 * jobs cannot see or remove each other's scratch files.  The directory
 * name is 15 bytes plus NUL; each member adds "/t", "/d", or "/i". */
#define NC_TEMP_PATH_CAP (TEMP_DIR_CAP + 4)

#define NC_TEXT_BUF_WORDS 64
#define NC_DATA_BUF_BYTES 256
#define NC_COPY_BYTES 128
/// Kernel SYS_WRITE cap for a regular file; larger writes are split.
#define NC_WRITE_CHUNK 4096

static int nc_text_fd = -1;
static int nc_data_fd = -1;
static char nc_dir[TEMP_DIR_CAP];
static char nc_text_path[NC_TEMP_PATH_CAP];
static char nc_data_path[NC_TEMP_PATH_CAP];
static char nc_image_path[NC_TEMP_PATH_CAP];
static int nc_started;
static int nc_finished;
static int nc_failed;
static int nc_main_set;
static const char *nc_err_text;

static int nc_text_limit_words = NC_TEXT_MAX_WORDS;
static int nc_data_limit_bytes = NC_DATA_MAX_BYTES;
static int nc_data_base_addr = NC_DATA_BASE;
static unsigned nc_header_flags = NC_EXEC_FLAG_VALID;
static int nc_layout = NC_LAYOUT_LEGACY;
static int nc_kernel_entry_target[NC_KERNEL_ENTRY_SLOTS];

static int nc_text_used;
static unsigned nc_text_buf[NC_TEXT_BUF_WORDS];
static int nc_text_count;

static int nc_data_bytes;
static unsigned char nc_data_buf[NC_DATA_BUF_BYTES];
static int nc_data_count;

static int nc_builtin_pos[NC_BUILTIN_MAX + 1];
static int nc_last_call_word;
static int nc_last_branch_word;

/** @brief Round a byte count up to an alignment. */
static int align_up(int value, int alignment)
{
    if (alignment <= 1)
        return value;
    return (value + alignment - 1) & ~(alignment - 1);
}

/** @brief Record the first emitter error. */
static void nc_fail(const char *message)
{
    if (!nc_failed) {
        nc_err_text = message;
        nc_failed = 1;
    }
}

/** @brief Return the last emitter error text.
 * @return Never-null diagnostic string.
 */
const char *nc_error(void)
{
    if (nc_err_text == (const char *)0)
        return "no error";
    return nc_err_text;
}

/** @brief Read exactly a requested byte count from a regular file. */
static int read_full(int fd, void *buffer, int length)
{
    char *p = (char *)buffer;
    int done = 0;

    while (done < length) {
        int n = read(fd, p + done, length - done);
        if (n == SYS_AGAIN) {
            yield();
            continue;
        }
        if (n <= 0)
            return -1;
        done += n;
    }
    return done;
}

/** @brief Write all bytes, splitting requests at the kernel's 4 KiB cap.
 *
 * @param fd Destination descriptor.
 * @param buffer Source bytes.
 * @param length Byte count.
 * @return 0 on success, or -1 on a short/error write.
 */
static int write_full(int fd, const void *buffer, int length)
{
    const char *p = (const char *)buffer;
    int left = length;

    while (left > 0) {
        int chunk = left > NC_WRITE_CHUNK ? NC_WRITE_CHUNK : left;
        int n = write(fd, p, chunk);
        if (n == SYS_AGAIN) {
            yield();
            continue;
        }
        if (n <= 0)
            return -1;
        p += n;
        left -= n;
    }
    return 0;
}

/** @brief Flush buffered text words to the scratch file. */
static void nc_flush_text(void)
{
    if (nc_text_count == 0)
        return;
    if (write_full(nc_text_fd, nc_text_buf, nc_text_count * 4) != 0)
        nc_fail("cannot write compiler text stream");
    nc_text_count = 0;
}

/** @brief Flush buffered data bytes to the scratch file. */
static void nc_flush_data(void)
{
    if (nc_data_count == 0)
        return;
    if (write_full(nc_data_fd, nc_data_buf, nc_data_count) != 0)
        nc_fail("cannot write compiler data stream");
    nc_data_count = 0;
}

/** @brief Append one machine word to the text stream. */
static void put_word(int word)
{
    if (nc_failed)
        return;
    if (nc_text_used >= nc_text_limit_words) {
        nc_fail("program text exceeds the selected layout limit");
        return;
    }
    nc_text_buf[nc_text_count] = (unsigned)word;
    nc_text_count++;
    nc_text_used++;
    if (nc_text_count == NC_TEXT_BUF_WORDS)
        nc_flush_text();
}

/** @brief Encode an RV32 R-type instruction. */
static int enc_r(int rd, int rs1, int rs2, int funct3, int funct7, int opcode)
{
    return (funct7 << 25) | (rs2 << 20) | (rs1 << 15) |
           (funct3 << 12) | (rd << 7) | opcode;
}

/** @brief Encode an RV32 I-type instruction. */
static int enc_i(int rd, int rs1, int funct3, int opcode, int imm)
{
    return ((imm & 0xfff) << 20) | (rs1 << 15) |
           (funct3 << 12) | (rd << 7) | opcode;
}

/** @brief Encode an RV32 S-type store instruction. */
static int enc_s(int rs2, int rs1, int funct3, int opcode, int imm)
{
    unsigned u = (unsigned)imm;
    return (((int)((u >> 5) & 0x7f)) << 25) | (rs2 << 20) | (rs1 << 15) |
           (funct3 << 12) | (((int)(u & 0x1f)) << 7) | opcode;
}

/** @brief Encode an RV32 B-type branch instruction. */
static int enc_b(int rs1, int rs2, int funct3, int imm)
{
    unsigned u = (unsigned)imm;
    return (((int)((u >> 12) & 1)) << 31) |
           (((int)((u >> 5) & 0x3f)) << 25) |
           (rs2 << 20) | (rs1 << 15) | (funct3 << 12) |
           (((int)((u >> 1) & 0xf)) << 8) |
           (((int)((u >> 11) & 1)) << 7) | OPC_BRANCH;
}

/** @brief Encode an RV32 U-type instruction. */
static int enc_u(int rd, int opcode, int imm20)
{
    return ((imm20 & 0xfffff) << 12) | (rd << 7) | opcode;
}

/** @brief Encode an RV32 J-type jump instruction. */
static int enc_j(int rd, int imm)
{
    unsigned u = (unsigned)imm;
    return (((int)((u >> 20) & 1)) << 31) |
           (((int)((u >> 1) & 0x3ff)) << 21) |
           (((int)((u >> 11) & 1)) << 20) |
           (((int)((u >> 12) & 0xff)) << 12) |
           (rd << 7) | OPC_JAL;
}

/** @brief Emit an R-type ALU instruction. */
static void emit_r(int rd, int rs1, int rs2, int funct3, int funct7)
{
    put_word(enc_r(rd, rs1, rs2, funct3, funct7, OPC_OP));
}

/** @brief Emit an OP-IMM instruction. */
static void emit_i(int rd, int rs1, int funct3, int imm)
{
    put_word(enc_i(rd, rs1, funct3, OPC_OP_IMM, imm));
}

/** @brief Emit a load instruction. */
static void emit_load(int rd, int base, int funct3, int imm)
{
    put_word(enc_i(rd, base, funct3, OPC_LOAD, imm));
}

/** @brief Emit a store instruction. */
static void emit_store(int rs2, int base, int funct3, int imm)
{
    put_word(enc_s(rs2, base, funct3, OPC_STORE, imm));
}

/** @brief Emit a conditional branch and range-check its displacement. */
static void emit_branch(int rs1, int rs2, int funct3, int offset)
{
    if ((offset < -4096) || (offset > 4094)) {
        nc_fail("branch target is out of range");
        return;
    }
    put_word(enc_b(rs1, rs2, funct3, offset));
}

/** @brief Emit a JAL and range-check its displacement. */
static void emit_jal(int rd, int offset)
{
    if ((offset < -1048576) || (offset > 1048574)) {
        nc_fail("jump target is out of range");
        return;
    }
    put_word(enc_j(rd, offset));
}

/** @brief Materialize a 32-bit constant in a register. */
static void emit_li(int rd, int value)
{
    if ((value >= -2048) && (value <= 2047)) {
        emit_i(rd, R_ZERO, 0, value);
        return;
    }
    {
        unsigned u = (unsigned)value;
        int hi = (int)((u + 0x800u) >> 12);
        int lo = (int)(u - ((unsigned)hi << 12));
        put_word(enc_u(rd, OPC_LUI, hi));
        emit_i(rd, rd, 0, lo);
    }
}

/** @brief Emit ADD rd, rs1, rs2. */
static void emit_add(int rd, int rs1, int rs2)
{
    emit_r(rd, rs1, rs2, 0, 0);
}

/** @brief Emit SUB rd, rs1, rs2. */
static void emit_sub(int rd, int rs1, int rs2)
{
    emit_r(rd, rs1, rs2, 0, 0x20);
}

/** @brief Push one register onto the emitter expression stack.
 *
 * Each value occupies a full 16-byte slot so architectural sp stays
 * 16-byte aligned at calls and callee frames never overlap live temps.
 */
static void push_reg(int reg)
{
    emit_i(R_SP, R_SP, 0, -16);
    emit_store(reg, R_SP, 2, 0);
}

/** @brief Pop one expression-stack value into a register. */
static void pop_reg(int reg)
{
    emit_load(reg, R_SP, 2, 0);
    emit_i(R_SP, R_SP, 0, 16);
}

/** @brief Push the accumulator onto the expression stack. */
static void push_a0(void)
{
    push_reg(R_A0);
}

/** @brief Return the ABI register for an argument index. */
static int arg_reg(int index)
{
    if (index == 0)
        return R_A0;
    if (index == 1)
        return R_A1;
    if (index == 2)
        return R_A2;
    if (index == 3)
        return R_A3;
    if (index == 4)
        return R_A4;
    if (index == 5)
        return R_A5;
    if (index == 6)
        return R_A6;
    return R_A7;
}

/** @brief Form the address of a byte offset inside the current frame. */
static void local_addr(int rd, int offset)
{
    emit_i(rd, R_S0, 0, -NC_LOCAL_SAVE_BYTES);
    if (offset != 0) {
        if (offset <= 2047) {
            emit_i(rd, rd, 0, -offset);
        } else {
            emit_li(R_T0, offset);
            emit_sub(rd, rd, R_T0);
        }
    }
}

/** @brief Pop two values, apply an ALU operation, and push the result. */
static void emit_binary(int funct3, int funct7)
{
    pop_reg(R_A1);
    pop_reg(R_A0);
    emit_r(R_A0, R_A0, R_A1, funct3, funct7);
    push_a0();
}

/** @brief Pop two values and push a normalized comparison result. */
static void emit_compare(int funct3, int invert)
{
    pop_reg(R_A1);
    pop_reg(R_A0);
    emit_r(R_A0, R_A0, R_A1, funct3, 0);
    if (invert)
        emit_i(R_A0, R_A0, 4, 1);
    push_a0();
}

/** @brief Emit a standard frame prologue and reset the expression stack. */
static void emit_func_begin(int local_bytes)
{
    int frame = align_up(NC_LOCAL_SAVE_BYTES + local_bytes, 16);

    if (local_bytes < 0) {
        nc_fail("function frame size is negative");
        return;
    }
    emit_li(R_T0, frame);
    emit_sub(R_SP, R_SP, R_T0);
    emit_li(R_T0, frame);
    emit_add(R_T0, R_SP, R_T0);
    emit_store(R_RA, R_T0, 2, -4);
    emit_store(R_S0, R_T0, 2, -8);
    emit_store(R_S1, R_T0, 2, -12);
    emit_i(R_S0, R_T0, 0, 0);
}

/** @brief Restore the frame and return to the caller. */
static void emit_epilogue(void)
{
    emit_i(R_SP, R_S0, 0, 0);
    emit_load(R_S1, R_S0, 2, -12);
    emit_load(R_RA, R_S0, 2, -4);
    emit_load(R_S0, R_S0, 2, -8);
    put_word(enc_i(R_ZERO, R_RA, 0, OPC_JALR, 0));
}

/** @brief Emit the fixed startup stub at text word zero. */
static void emit_prelude(void)
{
    /* Word 0 is patched by nc_set_main(). */
    emit_jal(R_RA, 0);
    emit_li(R_A7, SYS_EXIT);
    put_word(INSN_ECALL);
    emit_jal(R_ZERO, 0);
}

/** @brief Emit a leaf syscall wrapper: a7 = number, ecall, ret.
 *
 * The standard user syscall ABI already places arguments in a0-a3 and the
 * result in a0, so plain read/open/close/... builtins need no shuffling.
 */
static void emit_builtin_syscall(int number)
{
    emit_li(R_A7, number);
    put_word(INSN_ECALL);
    put_word(enc_i(R_ZERO, R_RA, 0, OPC_JALR, 0));
}

/** @brief Emit the SYS_WRITE builtin wrapper. */
static void emit_builtin_write(void)
{
    emit_builtin_syscall(SYS_WRITE);
}

/** @brief Emit the SYS_EXIT builtin wrapper. */
static void emit_builtin_exit(void)
{
    emit_li(R_A7, SYS_EXIT);
    put_word(INSN_ECALL);
    emit_jal(R_ZERO, 0);
}

/** @brief Emit the one-character console builtin. */
static void emit_builtin_putchar(void)
{
    emit_i(R_SP, R_SP, 0, -16);
    emit_store(R_A0, R_SP, 2, 12);
    emit_li(R_A0, 1);
    emit_i(R_A1, R_SP, 0, 12);
    emit_li(R_A2, 1);
    emit_li(R_A7, SYS_WRITE);
    put_word(INSN_ECALL);
    emit_i(R_SP, R_SP, 0, 16);
    put_word(enc_i(R_ZERO, R_RA, 0, OPC_JALR, 0));
}

/** @brief Emit the string console builtin; puts also appends a newline.
 *
 * After a successful SYS_WRITE this tail-jumps to the already-emitted
 * putchar builtin with a0 = 10.  The tail jump preserves ra, so putchar's
 * return value becomes puts' return value.  A negative write result falls
 * through to the normal return and stays -1.
 */
static void emit_builtin_puts(void)
{
    int loop;
    int newline;
    int putchar_pos;

    emit_i(R_T2, R_A0, 0, 0);
    emit_i(R_T0, R_A0, 0, 0);
    loop = nc_text_used;
    emit_load(R_T1, R_T0, 4, 0);       /* lbu */
    emit_branch(R_T1, R_ZERO, 0, 12);  /* done is three words ahead */
    emit_i(R_T0, R_T0, 0, 1);
    emit_jal(R_ZERO, -12);             /* back to the lbu */
    emit_sub(R_A2, R_T0, R_T2);
    emit_li(R_A0, 1);
    emit_i(R_A1, R_T2, 0, 0);
    emit_li(R_A7, SYS_WRITE);
    put_word(INSN_ECALL);
    newline = nc_text_used + 2;        /* bge, ret, then the newline path */
    emit_branch(R_A0, R_ZERO, 5, (newline - nc_text_used) * 4);
    put_word(enc_i(R_ZERO, R_RA, 0, OPC_JALR, 0));
    emit_li(R_A0, 10);
    putchar_pos = nc_builtin_pos[NC_BUILTIN_PUTCHAR];
    emit_jal(R_ZERO, (putchar_pos - nc_text_used) * 4);
}

/** @brief Build one member path inside the compiler's private directory.
 *
 * @param destination Destination buffer of NC_TEMP_PATH_CAP bytes.
 * @param name One-character member name.
 */
static void nc_path(char *destination, const char *name)
{
    strcpy(destination, nc_dir);
    strcat(destination, "/");
    strcat(destination, name);
}

/** @brief Close and remove only this compile's scratch files and directory.
 *
 * The directory came from make_temp_dir(), so concurrent compilers never
 * share a path and a failed start cannot remove another job's files.
 */
static void nc_cleanup(void)
{
    if (nc_text_fd >= 0) {
        close(nc_text_fd);
        nc_text_fd = -1;
    }
    if (nc_data_fd >= 0) {
        close(nc_data_fd);
        nc_data_fd = -1;
    }
    if (nc_text_path[0] != 0)
        unlink(nc_text_path);
    if (nc_data_path[0] != 0)
        unlink(nc_data_path);
    if (nc_image_path[0] != 0)
        unlink(nc_image_path);
    if (nc_dir[0] != 0)
        rmdir(nc_dir);
    nc_text_path[0] = 0;
    nc_data_path[0] = 0;
    nc_image_path[0] = 0;
    nc_dir[0] = 0;
}

/** @brief Select the text/data limits and header flags for a layout. */
static void nc_configure_layout(int layout)
{
    nc_layout = layout;
    if (layout == NC_LAYOUT_BUILDER) {
        nc_text_limit_words = NC_BUILDER_TEXT_MAX_WORDS;
        nc_data_limit_bytes = NC_BUILDER_DATA_BYTES;
        nc_data_base_addr = NC_BUILDER_DATA_BASE;
        nc_header_flags = NC_EXEC_FLAGS_BUILDER;
    } else if (layout == NC_LAYOUT_KERNEL) {
        nc_text_limit_words = NC_KERNEL_TEXT_MAX_WORDS;
        nc_data_limit_bytes = NC_KERNEL_DATA_MAX_BYTES;
        nc_data_base_addr = NC_KERNEL_DATA_BASE;
        nc_header_flags = NC_EXEC_FLAG_VALID;
    } else {
        nc_text_limit_words = NC_TEXT_MAX_WORDS;
        nc_data_limit_bytes = NC_DATA_MAX_BYTES;
        nc_data_base_addr = NC_DATA_BASE;
        nc_header_flags = NC_EXEC_FLAG_VALID;
    }
}

/** Reset counters and labels after scratch resources have been released. */
static void nc_reset(void)
{
    int i;

    nc_started = 0;
    nc_finished = 0;
    nc_failed = 0;
    nc_main_set = 0;
    nc_err_text = (const char *)0;
    nc_text_used = 0;
    nc_text_count = 0;
    nc_data_bytes = 0;
    nc_data_count = 0;
    i = 0;
    while (i <= NC_BUILTIN_MAX) {
        nc_builtin_pos[i] = -1;
        ++i;
    }
    i = 0;
    while (i < NC_KERNEL_ENTRY_SLOTS) {
        nc_kernel_entry_target[i] = -1;
        ++i;
    }
    nc_last_call_word = -1;
    nc_last_branch_word = -1;
    nc_configure_layout(NC_LAYOUT_LEGACY);
}

/** @brief Reset the emitter for one output layout.
 *
 * See native_emit.h for the layout contract and return values.
 */
int nc_begin_layout(int layout)
{
    nc_cleanup();
    nc_reset();
    if (layout != NC_LAYOUT_LEGACY && layout != NC_LAYOUT_BUILDER &&
        layout != NC_LAYOUT_KERNEL) {
        nc_fail("unknown output layout");
        nc_started = 1;
        return NC_ERR;
    }
    nc_configure_layout(layout);
    if (make_temp_dir(nc_dir) != 0) {
        nc_fail("cannot create compiler temporary directory");
        nc_started = 1;
        return NC_ERR;
    }
    nc_path(nc_text_path, "t");
    nc_path(nc_data_path, "d");
    nc_path(nc_image_path, "i");
    nc_text_fd = open(nc_text_path, O_RDWR | O_CREAT | O_TRUNC);
    nc_data_fd = open(nc_data_path, O_RDWR | O_CREAT | O_TRUNC);
    if (nc_text_fd < 0 || nc_data_fd < 0) {
        nc_fail("cannot create compiler scratch files");
        nc_cleanup();
        nc_started = 1;
        return NC_ERR;
    }
    nc_started = 1;
    if (layout == NC_LAYOUT_KERNEL) {
        int slot = 0;
        while (slot < NC_KERNEL_ENTRY_SLOTS) {
            emit_jal(R_ZERO, 0);
            ++slot;
        }
        return nc_failed ? NC_ERR : NC_OK;
    }

    emit_prelude();

    nc_builtin_pos[NC_BUILTIN_WRITE] = nc_text_used;
    emit_builtin_write();
    nc_builtin_pos[NC_BUILTIN_EXIT] = nc_text_used;
    emit_builtin_exit();
    nc_builtin_pos[NC_BUILTIN_PUTCHAR] = nc_text_used;
    emit_builtin_putchar();
    nc_builtin_pos[NC_BUILTIN_PUTS] = nc_text_used;
    emit_builtin_puts();

    nc_builtin_pos[NC_BUILTIN_READ] = nc_text_used;
    emit_builtin_syscall(SYS_READ);
    nc_builtin_pos[NC_BUILTIN_OPEN] = nc_text_used;
    emit_builtin_syscall(SYS_OPEN);
    nc_builtin_pos[NC_BUILTIN_CLOSE] = nc_text_used;
    emit_builtin_syscall(SYS_CLOSE);
    nc_builtin_pos[NC_BUILTIN_SEEK] = nc_text_used;
    emit_builtin_syscall(SYS_SEEK);
    nc_builtin_pos[NC_BUILTIN_STAT] = nc_text_used;
    emit_builtin_syscall(SYS_STAT);
    nc_builtin_pos[NC_BUILTIN_FSTAT] = nc_text_used;
    emit_builtin_syscall(SYS_FSTAT);
    nc_builtin_pos[NC_BUILTIN_MKDIR] = nc_text_used;
    emit_builtin_syscall(SYS_MKDIR);
    nc_builtin_pos[NC_BUILTIN_RMDIR] = nc_text_used;
    emit_builtin_syscall(SYS_RMDIR);
    nc_builtin_pos[NC_BUILTIN_UNLINK] = nc_text_used;
    emit_builtin_syscall(SYS_UNLINK);
    nc_builtin_pos[NC_BUILTIN_UPTIME] = nc_text_used;
    emit_builtin_syscall(SYS_UPTIME);
    nc_builtin_pos[NC_BUILTIN_GETPID] = nc_text_used;
    emit_builtin_syscall(SYS_GETPID);
    nc_builtin_pos[NC_BUILTIN_REPLACE_FILE] = nc_text_used;
    emit_builtin_syscall(SYS_REPLACE_FILE);
    nc_builtin_pos[NC_BUILTIN_YIELD] = nc_text_used;
    emit_builtin_syscall(SYS_YIELD);
    nc_builtin_pos[NC_BUILTIN_SBRK] = nc_text_used;
    emit_builtin_syscall(SYS_SBRK);
    return nc_failed ? NC_ERR : NC_OK;
}

/** @brief Reset the emitter and emit the startup stub plus builtins.
 * @return NC_OK on success, or NC_ERR when a private temp directory
 * cannot be created.
 */
int nc_begin(void)
{
    return nc_begin_layout(NC_LAYOUT_LEGACY);
}

/** @brief Emit one stack-machine or data operation.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_emit(int op, int operand)
{
    if (!nc_started) {
        if (nc_begin() != NC_OK)
            return NC_ERR;
    }
    if (nc_failed)
        return NC_ERR;

    if (op == NC_OP_NOP) {
        return NC_OK;
    }
    if (op == NC_OP_IMM) {
        emit_li(R_A0, operand);
        push_a0();
    } else if (op == NC_OP_PUSH) {
        push_a0();
    } else if (op == NC_OP_POP) {
        pop_reg(R_A0);
    } else if (op == NC_OP_DUP) {
        emit_load(R_A0, R_SP, 2, 0);
        push_a0();
    } else if (op == NC_OP_SWAP) {
        emit_load(R_A0, R_SP, 2, 0);
        emit_load(R_A1, R_SP, 2, 16);
        emit_store(R_A0, R_SP, 2, 16);
        emit_store(R_A1, R_SP, 2, 0);
    } else if (op == NC_OP_DROP) {
        emit_i(R_SP, R_SP, 0, 16);
    } else if (op == NC_OP_LOAD8 || op == NC_OP_LOAD8S ||
               op == NC_OP_LOAD16 || op == NC_OP_LOAD16S ||
               op == NC_OP_LOAD32) {
        int funct3 = 2;
        pop_reg(R_A0);
        if (op == NC_OP_LOAD8)
            funct3 = 4;
        else if (op == NC_OP_LOAD8S)
            funct3 = 0;
        else if (op == NC_OP_LOAD16)
            funct3 = 5;
        else if (op == NC_OP_LOAD16S)
            funct3 = 1;
        emit_load(R_A0, R_A0, funct3, 0);
        push_a0();
    } else if (op == NC_OP_STORE8 || op == NC_OP_STORE16 ||
               op == NC_OP_STORE32 || op == NC_OP_STORE8_KEEP ||
               op == NC_OP_STORE16_KEEP || op == NC_OP_STORE32_KEEP) {
        int funct3 = 2;
        int keep = 0;
        if (op == NC_OP_STORE8 || op == NC_OP_STORE8_KEEP)
            funct3 = 0;
        else if (op == NC_OP_STORE16 || op == NC_OP_STORE16_KEEP)
            funct3 = 1;
        if (op == NC_OP_STORE8_KEEP || op == NC_OP_STORE16_KEEP ||
            op == NC_OP_STORE32_KEEP)
            keep = 1;
        pop_reg(R_A1);
        pop_reg(R_A0);
        emit_store(R_A1, R_A0, funct3, 0);
        if (keep)
            push_reg(R_A1);
    } else if (op == NC_OP_LEA_LOCAL) {
        local_addr(R_A0, operand);
        push_a0();
    } else if (op == NC_OP_LOAD_LOCAL) {
        local_addr(R_A0, operand);
        emit_load(R_A0, R_A0, 2, 0);
        push_a0();
    } else if (op == NC_OP_STORE_LOCAL) {
        pop_reg(R_A0);
        local_addr(R_T1, operand);
        emit_store(R_A0, R_T1, 2, 0);
    } else if (op == NC_OP_LEA_DATA) {
        emit_li(R_A0, nc_data_base_addr + operand);
        push_a0();
    } else if (op == NC_OP_LOAD_ARG) {
        if (operand < 0 || operand >= NC_MAX_ARGS)
            nc_fail("argument index is out of range");
        else
            push_reg(arg_reg(operand));
    } else if (op == NC_OP_ADD) {
        emit_binary(0, 0);
    } else if (op == NC_OP_SUB) {
        emit_binary(0, 0x20);
    } else if (op == NC_OP_MUL) {
        emit_binary(0, 1);
    } else if (op == NC_OP_DIV) {
        emit_binary(4, 1);
    } else if (op == NC_OP_DIVU) {
        emit_binary(5, 1);
    } else if (op == NC_OP_REM) {
        emit_binary(6, 1);
    } else if (op == NC_OP_REMU) {
        emit_binary(7, 1);
    } else if (op == NC_OP_AND) {
        emit_binary(7, 0);
    } else if (op == NC_OP_OR) {
        emit_binary(6, 0);
    } else if (op == NC_OP_XOR) {
        emit_binary(4, 0);
    } else if (op == NC_OP_SLL) {
        emit_binary(1, 0);
    } else if (op == NC_OP_SRL) {
        emit_binary(5, 0);
    } else if (op == NC_OP_SRA) {
        emit_binary(5, 0x20);
    } else if (op == NC_OP_NEG) {
        pop_reg(R_A0);
        emit_sub(R_A0, R_ZERO, R_A0);
        push_a0();
    } else if (op == NC_OP_NOT) {
        pop_reg(R_A0);
        emit_i(R_A0, R_A0, 4, -1);
        push_a0();
    } else if (op == NC_OP_LNOT) {
        pop_reg(R_A0);
        emit_i(R_A0, R_A0, 3, 1);
        push_a0();
    } else if (op == NC_OP_EQ) {
        pop_reg(R_A1);
        pop_reg(R_A0);
        emit_r(R_A0, R_A0, R_A1, 4, 0);
        emit_i(R_A0, R_A0, 3, 1);
        push_a0();
    } else if (op == NC_OP_NE) {
        pop_reg(R_A1);
        pop_reg(R_A0);
        emit_r(R_A0, R_A0, R_A1, 4, 0);
        emit_r(R_A0, R_ZERO, R_A0, 3, 0);
        push_a0();
    } else if (op == NC_OP_LT) {
        emit_compare(2, 0);
    } else if (op == NC_OP_GE) {
        emit_compare(2, 1);
    } else if (op == NC_OP_GT) {
        pop_reg(R_A1);
        pop_reg(R_A0);
        emit_r(R_A0, R_A1, R_A0, 2, 0);
        push_a0();
    } else if (op == NC_OP_LE) {
        pop_reg(R_A1);
        pop_reg(R_A0);
        emit_r(R_A0, R_A1, R_A0, 2, 0);
        emit_i(R_A0, R_A0, 4, 1);
        push_a0();
    } else if (op == NC_OP_LTU) {
        emit_compare(3, 0);
    } else if (op == NC_OP_GEU) {
        emit_compare(3, 1);
    } else if (op == NC_OP_GTU) {
        pop_reg(R_A1);
        pop_reg(R_A0);
        emit_r(R_A0, R_A1, R_A0, 3, 0);
        push_a0();
    } else if (op == NC_OP_LEU) {
        pop_reg(R_A1);
        pop_reg(R_A0);
        emit_r(R_A0, R_A1, R_A0, 3, 0);
        emit_i(R_A0, R_A0, 4, 1);
        push_a0();
    } else if (op == NC_OP_SEXT8) {
        pop_reg(R_A0);
        emit_i(R_A0, R_A0, 1, 24);
        emit_i(R_A0, R_A0, 5, 0x400 | 24);
        push_a0();
    } else if (op == NC_OP_SEXT16) {
        pop_reg(R_A0);
        emit_i(R_A0, R_A0, 1, 16);
        emit_i(R_A0, R_A0, 5, 0x400 | 16);
        push_a0();
    } else if (op == NC_OP_ZEXT8) {
        pop_reg(R_A0);
        emit_i(R_A0, R_A0, 7, 255);
        push_a0();
    } else if (op == NC_OP_ZEXT16) {
        pop_reg(R_A0);
        emit_i(R_A0, R_A0, 1, 16);
        emit_i(R_A0, R_A0, 5, 16);
        push_a0();
    } else if (op == NC_OP_JMP) {
        int pos = nc_text_used;
        int offset = 0;
        if (operand >= 0)
            offset = (operand - pos) * 4;
        emit_jal(R_ZERO, offset);
    } else if (op == NC_OP_JZ || op == NC_OP_JNZ) {
        int jal_pos;
        int offset = 0;
        pop_reg(R_A0);
        /* Conditional branches have a +/-4 KiB range, which a large stage
           easily exceeds.  Emit an inverse branch over an unconditional
           JAL and expose the JAL as the patch site (the last word), matching
           the frontend's cc_out_jump() contract. */
        if (op == NC_OP_JZ)
            emit_branch(R_A0, R_ZERO, 1, 8); /* not zero: skip the JAL */
        else
            emit_branch(R_A0, R_ZERO, 0, 8); /* zero: skip the JAL */
        jal_pos = nc_text_used;
        nc_last_branch_word = jal_pos;
        if (operand >= 0)
            offset = (operand - jal_pos) * 4;
        emit_jal(R_ZERO, offset);
    } else if (op == NC_OP_CALL) {
        int i;
        if (operand < 0 || operand > NC_MAX_ARGS) {
            nc_fail("call has more than eight arguments");
        } else {
            i = operand - 1;
            while (i >= 0) {
                pop_reg(arg_reg(i));
                --i;
            }
            nc_last_call_word = nc_text_used;
            emit_jal(R_RA, 0);
            push_a0();
        }
    } else if (op == NC_OP_RET) {
        pop_reg(R_A0);
        emit_epilogue();
    } else if (op == NC_OP_RET_VOID) {
        emit_i(R_A0, R_ZERO, 0, 0);
        emit_epilogue();
    } else if (op == NC_OP_FUNC_BEGIN) {
        emit_func_begin(operand);
    } else if (op == NC_OP_DATA_BYTE) {
        if (nc_data_bytes >= nc_data_limit_bytes) {
            nc_fail("program data exceeds the selected layout limit");
        } else {
            nc_data_buf[nc_data_count] = (unsigned char)(operand & 0xff);
            nc_data_count++;
            nc_data_bytes++;
            if (nc_data_count == NC_DATA_BUF_BYTES)
                nc_flush_data();
        }
    } else if (op == NC_OP_DATA_HALF) {
        nc_emit(NC_OP_DATA_BYTE, operand & 0xff);
        nc_emit(NC_OP_DATA_BYTE, (operand >> 8) & 0xff);
    } else if (op == NC_OP_DATA_WORD) {
        nc_emit(NC_OP_DATA_BYTE, operand & 0xff);
        nc_emit(NC_OP_DATA_BYTE, (operand >> 8) & 0xff);
        nc_emit(NC_OP_DATA_BYTE, (operand >> 16) & 0xff);
        nc_emit(NC_OP_DATA_BYTE, (operand >> 24) & 0xff);
    } else if (op == NC_OP_DATA_ZERO) {
        int i = 0;
        while (i < operand) {
            nc_emit(NC_OP_DATA_BYTE, 0);
            ++i;
        }
    } else if (op == NC_OP_DATA_ALIGN) {
        nc_data_align(operand);
    } else {
        nc_fail("unknown emitter operation");
    }
    return nc_failed ? NC_ERR : NC_OK;
}

/** @brief Return the current text insertion position.
 * @return Number of text words emitted so far.
 */
int nc_position(void)
{
    return nc_text_used;
}

/** @brief Return the emitted text word count.
 * @return Number of text words emitted so far.
 */
int nc_text_words(void)
{
    return nc_text_used;
}

/** @brief Return the emitted data byte count.
 * @return Number of data bytes emitted so far.
 */
int nc_data_size(void)
{
    return nc_data_bytes;
}

/** @brief Return the absolute base address of the selected data window. */
int nc_data_base(void)
{
    return nc_data_base_addr;
}

/** @brief Patch an already-allocated data initializer in place.
 *
 * Flushes the stream buffer first, writes the little-endian value at the
 * requested offset, then restores the scratch descriptor to the stream end.
 * That leaves nc_data_bytes and all later appends untouched.
 */
int nc_data_value_at(int offset, int size, unsigned value)
{
    unsigned char bytes[4];
    int i;

    if (!nc_started) {
        if (nc_begin() != NC_OK)
            return NC_ERR;
    }
    if (nc_failed)
        return NC_ERR;
    if (size != 1 && size != 2 && size != 4) {
        nc_fail("data initializer width must be 1, 2, or 4");
        return NC_ERR;
    }
    if (offset < 0 || offset > nc_data_bytes - size) {
        nc_fail("data initializer is outside allocated data");
        return NC_ERR;
    }
    nc_flush_data();
    if (nc_failed)
        return NC_ERR;
    i = 0;
    while (i < size) {
        bytes[i] = (unsigned char)((value >> (8 * i)) & 0xffu);
        ++i;
    }
    if (seek(nc_data_fd, offset, SEEK_SET) < 0) {
        nc_fail("cannot seek to data initializer");
        return NC_ERR;
    }
    if (write_full(nc_data_fd, bytes, size) != 0) {
        nc_fail("cannot write data initializer");
        return NC_ERR;
    }
    if (seek(nc_data_fd, nc_data_bytes, SEEK_SET) < 0) {
        nc_fail("cannot restore compiler data stream");
        return NC_ERR;
    }
    return NC_OK;
}

/** @brief Patch a 32-bit data initializer in place. */
int nc_data_word_at(int offset, unsigned value)
{
    return nc_data_value_at(offset, 4, value);
}

/** @brief Return the text word index of a generated builtin.
 * @return Word index, or -1 for an unknown id.
 */
int nc_builtin(int id)
{
    if (nc_layout == NC_LAYOUT_KERNEL)
        return -1;
    if (id < 0 || id > NC_BUILTIN_MAX)
        return -1;
    return nc_builtin_pos[id];
}

/** @brief Return the argument count expected by a builtin.
 * @return Argument count, or -1 for an unknown id.
 */
int nc_builtin_arity(int id)
{
    if (nc_layout == NC_LAYOUT_KERNEL)
        return -1;
    if (id >= NC_BUILTIN_WRITE && id <= NC_BUILTIN_PUTS) {
        if (id == NC_BUILTIN_WRITE)
            return 3;
        if (id == NC_BUILTIN_EXIT)
            return 1;
        if (id == NC_BUILTIN_PUTCHAR)
            return 1;
        return 1; /* puts */
    }
    if (id == NC_BUILTIN_READ || id == NC_BUILTIN_SEEK)
        return 3;
    if (id == NC_BUILTIN_OPEN || id == NC_BUILTIN_STAT ||
        id == NC_BUILTIN_FSTAT || id == NC_BUILTIN_REPLACE_FILE)
        return 2;
    if (id == NC_BUILTIN_CLOSE || id == NC_BUILTIN_MKDIR ||
        id == NC_BUILTIN_RMDIR || id == NC_BUILTIN_UNLINK ||
        id == NC_BUILTIN_SBRK)
        return 1;
    if (id == NC_BUILTIN_UPTIME || id == NC_BUILTIN_GETPID ||
        id == NC_BUILTIN_YIELD)
        return 0;
    return -1;
}

/** @brief Read one word from the text scratch file. */
static int read_word_at(int offset, int *value)
{
    unsigned char bytes[4];
    if (seek(nc_text_fd, offset, SEEK_SET) < 0)
        return -1;
    if (read_full(nc_text_fd, bytes, 4) != 4)
        return -1;
    *value = (int)((unsigned)bytes[0] | ((unsigned)bytes[1] << 8) |
                   ((unsigned)bytes[2] << 16) | ((unsigned)bytes[3] << 24));
    return 0;
}

/** @brief Write one word to the text scratch file. */
static int write_word_at(int offset, int value)
{
    unsigned char bytes[4];
    if (seek(nc_text_fd, offset, SEEK_SET) < 0)
        return -1;
    bytes[0] = (unsigned char)(value & 0xff);
    bytes[1] = (unsigned char)((value >> 8) & 0xff);
    bytes[2] = (unsigned char)((value >> 16) & 0xff);
    bytes[3] = (unsigned char)((value >> 24) & 0xff);
    if (write_full(nc_text_fd, bytes, 4) != 0)
        return -1;
    return 0;
}

/** @brief Patch a branch or jal to an absolute text word target.
 */
void nc_patch(int at, int target)
{
    int old;
    int opcode;
    int offset;

    if (nc_failed)
        return;
    if (!nc_started) {
        nc_fail("patch before nc_begin");
        return;
    }
    if (at < 0 || at >= nc_text_used) {
        nc_fail("patch position is outside the program");
        return;
    }
    if (target < 0 || target > nc_text_used) {
        nc_fail("patch target is outside the program");
        return;
    }
    nc_flush_text();
    if (nc_failed)
        return;
    if (read_word_at(at * 4, &old) != 0) {
        nc_fail("cannot read patch site");
        return;
    }
    opcode = old & 0x7f;
    /* A frontend that records nc_position() just before NC_OP_CALL points
       at the first argument pop, not at the jal.  Accept that spelling by
       scanning the call's short pop sequence for its jal. */
    if (opcode != OPC_JAL && opcode != OPC_BRANCH) {
        int scan = at + 1;
        int limit = at + 2 * NC_MAX_ARGS + 2;
        while (scan < nc_text_used && scan <= limit) {
            if (read_word_at(scan * 4, &old) != 0) {
                nc_fail("cannot read patch site");
                return;
            }
            if ((old & 0x7f) == OPC_JAL || (old & 0x7f) == OPC_BRANCH) {
                at = scan;
                opcode = old & 0x7f;
                break;
            }
            ++scan;
        }
    }
    offset = (target - at) * 4;
    if (opcode == OPC_JAL) {
        if ((offset < -1048576) || (offset > 1048574)) {
            nc_fail("jump target is out of range");
            return;
        }
        old = (old & 0xfff) | enc_j(0, offset);
    } else if (opcode == OPC_BRANCH) {
        if ((offset < -4096) || (offset > 4094)) {
            nc_fail("branch target is out of range");
            return;
        }
        old = (old & 0x01fff07f) | enc_b(0, 0, 0, offset);
    } else {
        nc_fail("patch site is not a branch or jal");
        return;
    }
    if (write_word_at(at * 4, old) != 0) {
        nc_fail("cannot write patch site");
        return;
    }
    if (seek(nc_text_fd, nc_text_used * 4, SEEK_SET) < 0) {
        nc_fail("cannot restore compiler text stream");
        return;
    }
    if (at == 0)
        nc_main_set = 1;
}

/** @brief Record main and patch the startup jal at word zero.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_set_main(int target)
{
    if (target < 0 || target >= nc_text_used) {
        nc_fail("main position is outside the program");
        return NC_ERR;
    }
    nc_main_set = 1;
    nc_patch(0, target);
    if (nc_failed)
        return NC_ERR;
    nc_main_set = 1;
    return NC_OK;
}

/** @brief Patch one kernel entry trampoline to a generated text word.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_set_kernel_entry(int slot, int target_word)
{
    if (nc_layout != NC_LAYOUT_KERNEL) {
        nc_fail("kernel entry requires the kernel layout");
        return NC_ERR;
    }
    if (!nc_started) {
        nc_fail("kernel entry before nc_begin_layout");
        return NC_ERR;
    }
    if (nc_failed)
        return NC_ERR;
    if (slot < 0 || slot >= NC_KERNEL_ENTRY_SLOTS) {
        nc_fail("kernel entry slot is out of range");
        return NC_ERR;
    }
    if (target_word < NC_KERNEL_ENTRY_SLOTS ||
        target_word > nc_text_used ||
        target_word >= nc_text_limit_words) {
        nc_fail("kernel entry target is outside generated text");
        return NC_ERR;
    }
    nc_patch(slot, target_word);
    if (nc_failed)
        return NC_ERR;
    nc_kernel_entry_target[slot] = target_word;
    return NC_OK;
}

/** @brief Patch an emitted JAL x0 to an absolute platform address.
 *
 * The text stream is flushed before the patch site is read, and the scratch
 * descriptor is returned to the end of the stream after every write, so a
 * later emission appends after the patch instead of overwriting it.
 *
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_patch_kernel_call(int at, unsigned address)
{
    int old;
    int offset;
    int site;

    if (nc_layout != NC_LAYOUT_KERNEL) {
        nc_fail("kernel call requires the kernel layout");
        return NC_ERR;
    }
    if (!nc_started) {
        nc_fail("kernel call before nc_begin_layout");
        return NC_ERR;
    }
    if (nc_failed)
        return NC_ERR;
    if (at < 0 || at >= nc_text_used) {
        nc_fail("kernel call site is outside generated text");
        return NC_ERR;
    }
    if ((address & 3u) != 0u) {
        nc_fail("kernel call address is not word-aligned");
        return NC_ERR;
    }
    if (address < (unsigned)NC_KERNEL_IMAGE_BASE ||
        address >= (unsigned)NC_KERNEL_TEXT_BASE) {
        nc_fail("kernel call address is outside the platform template");
        return NC_ERR;
    }
    nc_flush_text();
    if (nc_failed)
        return NC_ERR;
    if (read_word_at(at * 4, &old) != 0) {
        nc_fail("cannot read kernel call site");
        return NC_ERR;
    }
    if ((old & 0x7f) != OPC_JAL) {
        nc_fail("kernel call site is not a jal");
        return NC_ERR;
    }
    site = NC_KERNEL_TEXT_BASE + at * 4;
    offset = (int)address - site;
    if ((offset < -1048576) || (offset > 1048574)) {
        nc_fail("kernel call target is out of range");
        return NC_ERR;
    }
    old = enc_j((old >> 7) & 31, offset);
    if (write_word_at(at * 4, old) != 0) {
        nc_fail("cannot write kernel call site");
        return NC_ERR;
    }
    if (seek(nc_text_fd, nc_text_used * 4, SEEK_SET) < 0) {
        nc_fail("cannot restore compiler text stream");
        return NC_ERR;
    }
    return NC_OK;
}

/** @brief Emit a call and optionally patch its target immediately.
 * @return Call-site word index, or -1 on error.
 */
int nc_call(int target, int argc)
{
    int site;
    if (nc_emit(NC_OP_CALL, argc) != NC_OK)
        return -1;
    site = nc_last_call_word;
    if (site < 0)
        return -1;
    if (target >= 0) {
        nc_patch(site, target);
        if (nc_failed)
            return -1;
    }
    return site;
}

/** @brief Emit an unconditional jump.
 * @return Jump-site word index, or -1 on error.
 */
int nc_jump(int target)
{
    int pos = nc_text_used;
    if (nc_emit(NC_OP_JMP, target) != NC_OK)
        return -1;
    return pos;
}

/** @brief Emit a conditional branch on the popped top of stack.
 * @return Branch-site word index, or -1 on error.
 */
int nc_branch(int op, int target)
{
    if (nc_emit(op, target) != NC_OK)
        return -1;
    return nc_last_branch_word;
}

/** @brief Pad the data stream to an alignment.
 * @return New data size, or -1 on overflow.
 */
int nc_data_align(int alignment)
{
    if (alignment <= 1)
        return nc_data_bytes;
    while ((nc_data_bytes % alignment) != 0) {
        if (nc_emit(NC_OP_DATA_BYTE, 0) != NC_OK)
            return -1;
    }
    return nc_data_bytes;
}

/** @brief Append zeroed storage with an alignment.
 * @return Starting data offset, or -1 on overflow.
 */
int nc_data_alloc(int bytes, int alignment)
{
    int start;
    int i;

    if (bytes < 0) {
        nc_fail("negative data allocation");
        return -1;
    }
    if (nc_data_align(alignment) < 0)
        return -1;
    start = nc_data_bytes;
    i = 0;
    while (i < bytes) {
        if (nc_emit(NC_OP_DATA_BYTE, 0) != NC_OK)
            return -1;
        ++i;
    }
    return start;
}

/** @brief Append raw bytes to the data stream.
 * @return Starting data offset, or -1 on overflow.
 */
int nc_data_blob(const void *pointer, int length)
{
    const unsigned char *p = (const unsigned char *)pointer;
    int start;
    int i;

    if (length < 0) {
        nc_fail("negative data length");
        return -1;
    }
    start = nc_data_bytes;
    i = 0;
    while (i < length) {
        if (nc_emit(NC_OP_DATA_BYTE, (int)p[i]) != NC_OK)
            return -1;
        ++i;
    }
    return start;
}

/** @brief Append a NUL-terminated string to the data stream.
 * @return Starting data offset, or -1 on overflow.
 */
int nc_data_string(const char *string)
{
    int start;
    int i = 0;

    if (string == (const char *)0) {
        nc_fail("null string in data section");
        return -1;
    }
    start = nc_data_bytes;
    while (string[i] != 0) {
        if (nc_emit(NC_OP_DATA_BYTE, (int)(unsigned char)string[i]) != NC_OK)
            return -1;
        ++i;
    }
    if (nc_emit(NC_OP_DATA_BYTE, 0) != NC_OK)
        return -1;
    return start;
}

/** @brief Copy an exact byte count between scratch files. */
static int copy_exact(int from, int to, int length)
{
    unsigned char buffer[NC_COPY_BYTES];
    int left = length;

    if (seek(from, 0, SEEK_SET) < 0)
        return -1;
    while (left > 0) {
        int chunk = left < NC_COPY_BYTES ? left : NC_COPY_BYTES;
        if (read_full(from, buffer, chunk) != chunk)
            return -1;
        if (write_full(to, buffer, chunk) != 0)
            return -1;
        left -= chunk;
    }
    return 0;
}

/** @brief Assemble a flat kernel image after the text and data streams.
 *
 * The platform file supplies the first NC_KERNEL_PLATFORM_BYTES of the
 * image.  Generated text follows at NC_KERNEL_TEXT_BASE, then zero padding
 * reaches NC_KERNEL_DATA_OFFSET, and the writable data stream ends the file.
 *
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_finish_kernel(const char *platform_path)
{
    int platform_fd;
    int image_fd;
    int info[4];
    unsigned image_bytes;
    unsigned char zero;
    int i;

    if (nc_layout != NC_LAYOUT_KERNEL) {
        nc_fail("kernel finish requires the kernel layout");
        return NC_ERR;
    }
    if (nc_finished)
        return nc_failed ? NC_ERR : NC_OK;
    if (!nc_started) {
        nc_fail("kernel finish before nc_begin_layout");
        return NC_ERR;
    }
    i = 0;
    while (i < NC_KERNEL_ENTRY_SLOTS) {
        if (nc_kernel_entry_target[i] < 0) {
            nc_fail("kernel entry slot was never populated");
            return NC_ERR;
        }
        if (nc_kernel_entry_target[i] >= nc_text_used) {
            nc_fail("kernel entry target is outside generated text");
            return NC_ERR;
        }
        ++i;
    }
    nc_flush_text();
    nc_flush_data();
    if (nc_failed)
        return NC_ERR;
    nc_data_align(4);
    nc_flush_data();
    if (nc_failed)
        return NC_ERR;
    if (nc_text_used > nc_text_limit_words) {
        nc_fail("program text exceeds the kernel text limit");
        return NC_ERR;
    }
    if (nc_data_bytes > nc_data_limit_bytes) {
        nc_fail("program data exceeds the kernel data limit");
        return NC_ERR;
    }
    if (platform_path == (const char *)0 || platform_path[0] == 0) {
        nc_fail("empty platform template path");
        return NC_ERR;
    }
    platform_fd = open(platform_path, O_RDONLY);
    if (platform_fd < 0) {
        nc_fail("cannot open platform template");
        return NC_ERR;
    }
    if (fstat(platform_fd, info) != 0 || info[STAT_TYPE] != FS_FILE ||
        info[STAT_SIZE] != NC_KERNEL_PLATFORM_BYTES) {
        close(platform_fd);
        nc_fail("platform template is not exactly 64 KiB");
        return NC_ERR;
    }

    image_bytes = (unsigned)NC_KERNEL_DATA_OFFSET + (unsigned)nc_data_bytes;
    image_fd = open(nc_image_path, O_RDWR | O_CREAT | O_TRUNC);
    if (image_fd < 0) {
        close(platform_fd);
        nc_fail("cannot create kernel image in the temp directory");
        return NC_ERR;
    }
    zero = 0;
    if (seek(image_fd, (int)(image_bytes - 1u), SEEK_SET) < 0 ||
        write_full(image_fd, &zero, 1) != 0 ||
        seek(image_fd, 0, SEEK_SET) < 0) {
        close(platform_fd);
        close(image_fd);
        nc_fail("cannot allocate kernel image extent");
        return NC_ERR;
    }
    if (copy_exact(platform_fd, image_fd, NC_KERNEL_PLATFORM_BYTES) != 0) {
        close(platform_fd);
        close(image_fd);
        nc_fail("cannot copy platform template");
        return NC_ERR;
    }
    close(platform_fd);
    if (copy_exact(nc_text_fd, image_fd, nc_text_used * 4) != 0) {
        close(image_fd);
        nc_fail("cannot copy generated kernel text");
        return NC_ERR;
    }
    /* The reserved extent is already zero-filled between text and data. */
    if (seek(image_fd, NC_KERNEL_DATA_OFFSET, SEEK_SET) < 0 ||
        copy_exact(nc_data_fd, image_fd, nc_data_bytes) != 0) {
        close(image_fd);
        nc_fail("cannot copy generated kernel data");
        return NC_ERR;
    }
    close(image_fd);
    nc_finished = 1;
    return NC_OK;
}

/** @brief Write the padded header plus text and data scratch streams.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_finish(void)
{
    int image_fd;
    unsigned header[4];
    unsigned image_bytes;
    unsigned char zero;

    if (nc_layout == NC_LAYOUT_KERNEL) {
        nc_fail("kernel images require nc_finish_kernel");
        return NC_ERR;
    }
    if (nc_finished)
        return nc_failed ? NC_ERR : NC_OK;
    if (!nc_started) {
        nc_fail("finish before nc_begin");
        return NC_ERR;
    }
    if (!nc_main_set) {
        nc_fail("main was never placed (call nc_set_main)");
        return NC_ERR;
    }
    nc_flush_text();
    nc_flush_data();
    if (nc_failed)
        return NC_ERR;
    nc_data_align(4);
    nc_flush_data();
    if (nc_failed)
        return NC_ERR;
    if (nc_data_bytes > nc_data_limit_bytes) {
        nc_fail("program data exceeds the selected layout limit");
        return NC_ERR;
    }

    /* The filesystem grows a file by allocating a new contiguous extent and
       copying the old contents.  Extending a 150-250 KiB builder image in
       4 KiB writes would repeat that copy and can fragment badly when the
       seed compiler is also resident.  Reserve the exact final extent once
       with a one-byte write at the last offset, then fill it in place. */
    image_bytes = 16u + (unsigned)nc_text_used * 4u +
                  (unsigned)nc_data_bytes;
    image_fd = open(nc_image_path, O_RDWR | O_CREAT | O_TRUNC);
    if (image_fd < 0) {
        nc_fail("cannot create compiler image in the temp directory");
        return NC_ERR;
    }
    zero = 0;
    if (seek(image_fd, (int)(image_bytes - 1u), SEEK_SET) < 0 ||
        write_full(image_fd, &zero, 1) != 0 ||
        seek(image_fd, 0, SEEK_SET) < 0) {
        close(image_fd);
        nc_fail("cannot allocate compiler image extent");
        return NC_ERR;
    }
    header[0] = 0x4f434f52u;
    header[1] = (unsigned)nc_text_used;
    header[2] = (unsigned)(nc_data_bytes / 4);
    header[3] = nc_header_flags;
    /* Header is little-endian on the target; keep it explicit. */
    {
        unsigned char bytes[16];
        int i;
        i = 0;
        while (i < 4) {
            unsigned word = header[i];
            bytes[i * 4 + 0] = (unsigned char)(word & 0xff);
            bytes[i * 4 + 1] = (unsigned char)((word >> 8) & 0xff);
            bytes[i * 4 + 2] = (unsigned char)((word >> 16) & 0xff);
            bytes[i * 4 + 3] = (unsigned char)((word >> 24) & 0xff);
            ++i;
        }
        if (write_full(image_fd, bytes, 16) != 0) {
            close(image_fd);
            nc_fail("cannot write compiler image header");
            return NC_ERR;
        }
    }
    if (copy_exact(nc_text_fd, image_fd, nc_text_used * 4) != 0 ||
        copy_exact(nc_data_fd, image_fd, nc_data_bytes) != 0) {
        close(image_fd);
        nc_fail("cannot assemble compiler image");
        return NC_ERR;
    }
    close(image_fd);
    nc_finished = 1;
    return NC_OK;
}

/** @brief Replace the output path with the finished image.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_publish(const char *path)
{
    if (!nc_finished) {
        nc_fail("publish before nc_finish");
        return NC_ERR;
    }
    if (path == (const char *)0 || path[0] == 0) {
        nc_fail("empty output path");
        return NC_ERR;
    }
    if (replace_file(nc_image_path, path) != 0) {
        nc_fail("cannot replace compiler output");
        return NC_ERR;
    }
    nc_cleanup();
    return NC_OK;
}

/** @brief Discard this compile's scratch files and temporary directory. */
void nc_abort(void)
{
    nc_cleanup();
    nc_reset();
}
