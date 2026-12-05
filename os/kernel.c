/** @file
 * @brief Supervisor kernel: process slots, Sv32 mappings, and trap dispatch.
 *
 * @details
 * Machine-mode startup in `boot.S` clears BSS, mounts the root filesystem,
 * and releases hart 1. Each hart enters `supervisor_main()` in S mode with
 * its own 8 KiB stack, installs a private Sv32 root page table, and returns
 * to U mode through `sret`. User `ecall` traps and timer interrupts land in
 * `s_trap_vector` (`supervisor.S`), which saves a frame and calls
 * `supervisor_trap()`.
 *
 * The kernel identity-maps the first 8 MiB of SDRAM for supervisor use.
 * The boot testbench backs the same range:
 *
 * - `0x10000000` kernel image, loaded by the UART bootloader.
 * - `0x10080000`, `0x1009c000`, `0x100b8000` one 112 KiB legacy/large slab.
 * - `0x100fd000`, `0x100ff000` supervisor stack tops for harts 1 and 0.
 * - `0x10100000` + slot * 768 KiB builder slabs, three ending at `0x10340000`.
 * - `0x10400000` 2 MiB filesystem arena ending at `0x10600000`.
 * - `0x10600000` installation payload through `0x1067ffff`, followed by
 *   its length word at `0x10680000` and trampoline at `0x10681000`.
 *
 * The three root/leaf page-table pairs live in kernel BSS (`page_tables`),
 * one 8 KiB pair per slot.
 *
 * Each user slab backs the same virtual layout (text, data, heap, guard,
 * stack) described in `user/syscall.h`. The page tables map only that slab
 * plus supervisor-only identity windows for RAM and MMIO.
 *
 * A trap frame is an array of 32-bit words. `TF_*` values are word indexes;
 * `supervisor.S` uses the equivalent byte offsets. `TF_SAVED` words are
 * enough to resume a user context: the 32 integer registers plus `sepc`
 * (`TF_PC`), while `TF_WORDS` rounds the on-stack frame up to the size the
 * assembly reserves. Keep both sides synchronized.
 *
 * @note The console image runs three slots: the shell on hart 0 and two job
 * slots that either hart may own. The default and probe images run one
 * fixed program per hart, so their slot number is the hart number.
 *
 * @defgroup kernel_core Supervisor kernel
 * @{
 */
#define ROCO_KERNEL
#include "user/syscall.h"
#include "kernel_fs.h"
#include "kernel_install.h"

/// Sv32 page size and the user slab spacing.
#define PAGE_SIZE 4096u
/* Legacy and large images share the 112 KiB slabs. Builder images use
   separate 768 KiB slabs. */
#define USER_RAM 0x10080000u
#define USER_STRIDE USER_LARGE_SLOT_BYTES
#define USER_BUILDER_RAM 0x10100000u
#define EXEC_HEADER_BYTES 16u

/// Process layouts selected by executable header flags.
#define SLOT_LAYOUT_LEGACY 0u
#define SLOT_LAYOUT_LARGE 1u
#define SLOT_LAYOUT_BUILDER 2u

/** @name Sv32 page-table entry bits
 * The SoC MMU stores physical addresses as `pa >> 2` in the PTE payload.
 * @{ */
#define PTE_V 0x01u
#define PTE_R 0x02u
#define PTE_W 0x04u
#define PTE_X 0x08u
#define PTE_U 0x10u
#define PTE_A 0x40u
#define PTE_D 0x80u
#define PTE_RW (PTE_R | PTE_W)
/** @} */

/* Memory-mapped UART, timer, and testbench-exit registers. */
#define REG(addr) (*(volatile unsigned *)(addr))
#define UART_DATA REG(0x80000000u)
#define UART_STATUS REG(0x80000004u)
#define MTIME_LOW REG(0x80000018u)
#define MTIME_HIGH REG(0x8000001cu)
#define TOHOST REG(0x80001000u)

/** @name Trap frame word indexes
 * Slot 0 is the hart id, slots 1-31 follow the integer register numbers,
 * and slot 32 holds `sepc`. The assembly frame has `TF_WORDS` words.
 * @{ */
#define TF_HART 0
#define TF_A0 10
#define TF_A1 11
#define TF_A2 12
#define TF_A3 13
#define TF_A7 17
#define TF_PC 32
#define TF_SAVED 33
#define TF_WORDS 36
/** @} */
/// `scause` value for a supervisor timer interrupt (interrupt bit plus 5).
#define TICK_CAUSE 0x80000005u
/// Time-slice length in `mtime` ticks (20,000 at the simulated clock).
#define SLICE_TICKS 20000u
/// Console-image process slots: shell, worker slot, countdown slot.
#define MAX_PROCS 3
/// Per-process file descriptor table size, including the three console fds.
#define MAX_FDS 8
/// Largest single console write accepted from user mode.
#define MAX_CONSOLE_WRITE 256u
/// Largest single file write accepted from user mode.
#define MAX_FILE_WRITE 4096u
/// Maximum argv entries accepted by spawnv/execv/spawnfg, excluding NULL.
#define MAX_ARGV 32u
/// Maximum bytes of argument text copied for one launch, including NULs.
#define MAX_ARG_BYTES 1024u

/// Descriptor table entry states.
#define FD_FREE 0
#define FD_CONSOLE 1
#define FD_FILE 2

/// Header word at offset 0 of every packed executable (`ROCO`).
#define EXEC_MAGIC 0x4f434f52u
/// Header flags accepted by this loader: valid image and either extended layout.
#define EXEC_FLAGS_KNOWN \
    (USER_EXEC_FLAG_VALID | USER_EXEC_FLAG_LARGE | USER_EXEC_FLAG_BUILDER)

extern unsigned page_tables[6144];
extern const unsigned rootfs_count;
extern const unsigned rootfs_entries[256];
extern const char rootfs_names[8192];
extern const unsigned rootfs_data[FS_IMAGE_WORDS];

/* Assembly entry points from boot.S and supervisor.S. */
void enable_paging(unsigned satp_value);
unsigned read_stval(void);
void machine_fatal(unsigned hart, unsigned epc, unsigned cause, unsigned tval,
                   unsigned sp);
void enter_user(unsigned pc, unsigned user_sp, unsigned kernel_sp, unsigned hart);
void restart_worker(unsigned stack_top, unsigned hart);
void resume_worker(unsigned stack_top, unsigned *context);
void clear_tick(void);
void spin_lock(unsigned *lock);
void spin_unlock(unsigned *lock);
void set_scratch(unsigned stack_top);
static void arm_tick(unsigned hart);
static int stage_launch(unsigned dest_slot, unsigned src_slot, unsigned cwd,
                        const char *path, unsigned argv_va);
static void init_context(unsigned slot, unsigned *context, unsigned hart,
                         unsigned *cwd_out);
static void setup_space(unsigned slot, unsigned layout);
void flush_icache(void);

/* Non-console images stop when both fixed programs exit successfully. Only
   the owning hart writes its slot; 0 means running, 1 means success. */
static volatile unsigned completed[2];
/* The shell publishes JOB_ACTIVE + target hart in one store. Only that
   hart may run the slot and publish completion, allowing reuse on either.
   JOB_IDLE, JOB_DONE+status, and JOB_FAULT+cause are terminal states. */
static volatile unsigned job_state[MAX_PROCS];
/// Kill requests from the shell to hart 1, cleared by hart 1 after retirement.
static volatile unsigned kill_pending[MAX_PROCS];
/// Saved-context flag per slot: 1 resumes `contexts`, 0 reloads the program.
static unsigned saved[MAX_PROCS];
/// Saved integer register file and PC for a preempted slot.
static unsigned contexts[MAX_PROCS * TF_SAVED];
/// Slot currently executing on each hart, or 0 before the first dispatch.
static unsigned current[2];

/*
 * The UART is one shared console: both harts can reach it and the host can
 * send a byte at any time. uart_lock serializes every register access, and
 * only the owning process may write. Background jobs that want their output
 * must redirect it to a file; this keeps a shell prompt and a foreground
 * command's output free of unrelated lines.
 */
static unsigned uart_lock;
/// PID (slot + 1) allowed to write the console; 1 is the shell.
static unsigned console_owner = 1;

/// Per-slot descriptor state: FD_FREE, FD_CONSOLE, or FD_FILE.
static unsigned fd_kind[MAX_PROCS][MAX_FDS];
/// Inode number for an FD_FILE descriptor.
static unsigned fd_obj[MAX_PROCS][MAX_FDS];
/// Current byte offset for an FD_FILE descriptor.
static unsigned fd_off[MAX_PROCS][MAX_FDS];
/// Open flags, including the O_APPEND/O_TRUNC/O_CREAT bits.
static unsigned fd_flags[MAX_PROCS][MAX_FDS];
/// Per-process working directory inode.
static unsigned proc_cwd[MAX_PROCS];
/// Program inode currently assigned to a slot.
static unsigned proc_ino[MAX_PROCS];
/* Serializes instruction-cache shootdowns: fence.i flushes both harts'
   caches and TLBs, so only one hart may fence at a time. */
static unsigned fence_lock;
/// `mtime` value when the slot called sleep().
static unsigned sleep_start[MAX_PROCS];
/// Requested sleep duration in ticks; 0 means not sleeping.
static unsigned sleep_ticks[MAX_PROCS];
/// Program break for sbrk(), inside the slot's heap.
static unsigned proc_brk[MAX_PROCS];
/// Active process layout for the slot: legacy, large, or builder.
static unsigned slot_layout[MAX_PROCS];

/*
 * Staged launch state. spawnv/execv/spawnfg copy the caller's path and argv
 * into kernel BSS before publishing or resetting the slot, then init_context()
 * copies them onto the new user stack. This keeps argument text alive across
 * the slab wipe that a fresh launch performs. launch_lock protects one slot's
 * staging while the shell on one hart and a worker on the other inspect it.
 */
static char launch_args[MAX_PROCS][MAX_ARG_BYTES];
static char launch_paths[MAX_PROCS][FS_MAX_PATH];
static unsigned launch_argc[MAX_PROCS];
static unsigned launch_arg_len[MAX_PROCS];
static unsigned launch_path_len[MAX_PROCS];
/// Working directory inherited by the slot's next fresh launch.
static unsigned launch_cwd[MAX_PROCS];
/// Nonzero when the caller supplied an explicit argv vector, even if empty.
static unsigned launch_argv_set[MAX_PROCS];
static unsigned launch_lock;

/// True when /bin/shell was present in the mounted image.
static int is_console;

/** @brief Return true when the mounted image contains the interactive shell.
 *
 * @return True when the image contains the shell.
 */
static int console_image(void)
{
    return is_console;
}

/** @brief Return the text window size for a process layout.
 *
 * @param layout SLOT_LAYOUT_* value.
 * @return Text bytes.
 */
static unsigned layout_text_bytes(unsigned layout)
{
    if (layout == SLOT_LAYOUT_BUILDER)
        return USER_BUILDER_TEXT_BYTES;
    if (layout == SLOT_LAYOUT_LARGE)
        return USER_LARGE_TEXT_BYTES;
    return USER_TEXT_BYTES;
}

/** @brief Return the data base for a process layout.
 *
 * @param layout SLOT_LAYOUT_* value.
 * @return Virtual data base.
 */
static unsigned layout_data_base(unsigned layout)
{
    if (layout == SLOT_LAYOUT_BUILDER)
        return USER_BUILDER_DATA_BASE;
    if (layout == SLOT_LAYOUT_LARGE)
        return USER_LARGE_DATA_BASE;
    return USER_DATA_BASE;
}

/** @brief Return the data window size for a process layout.
 *
 * @param layout SLOT_LAYOUT_* value.
 * @return Data bytes.
 */
static unsigned layout_data_bytes(unsigned layout)
{
    if (layout == SLOT_LAYOUT_BUILDER)
        return USER_BUILDER_DATA_BYTES;
    if (layout == SLOT_LAYOUT_LARGE)
        return USER_LARGE_DATA_BYTES;
    return USER_DATA_BYTES;
}

/** @brief Return the heap base for a process layout.
 *
 * @param layout SLOT_LAYOUT_* value.
 * @return Virtual heap base.
 */
static unsigned layout_heap_base(unsigned layout)
{
    if (layout == SLOT_LAYOUT_BUILDER)
        return USER_BUILDER_HEAP_BASE;
    if (layout == SLOT_LAYOUT_LARGE)
        return USER_LARGE_HEAP_BASE;
    return USER_HEAP_BASE;
}

/** @brief Return the heap size for a process layout.
 *
 * @param layout SLOT_LAYOUT_* value.
 * @return Heap bytes.
 */
static unsigned layout_heap_bytes(unsigned layout)
{
    if (layout == SLOT_LAYOUT_BUILDER)
        return USER_BUILDER_HEAP_BYTES;
    if (layout == SLOT_LAYOUT_LARGE)
        return USER_LARGE_HEAP_BYTES;
    return USER_HEAP_BYTES;
}

/** @brief Return the stack base for a process layout.
 *
 * @param layout SLOT_LAYOUT_* value.
 * @return Virtual stack base.
 */
static unsigned layout_stack_base(unsigned layout)
{
    if (layout == SLOT_LAYOUT_BUILDER)
        return USER_BUILDER_STACK_BASE;
    if (layout == SLOT_LAYOUT_LARGE)
        return USER_LARGE_STACK_BASE;
    return USER_STACK_BASE;
}

/** @brief Return the top of user space for a process layout.
 *
 * @param layout SLOT_LAYOUT_* value.
 * @return Virtual end of user space.
 */
static unsigned layout_top(unsigned layout)
{
    if (layout == SLOT_LAYOUT_BUILDER)
        return USER_BUILDER_TOP;
    if (layout == SLOT_LAYOUT_LARGE)
        return USER_LARGE_TOP;
    return USER_TOP;
}

/** @brief Return the page count for each mapped window in a layout.
 *
 * @param layout SLOT_LAYOUT_* value.
 * @param window 0 text, 1 data, 2 heap, 3 stack.
 * @return Page count.
 */
static unsigned layout_pages(unsigned layout, unsigned window)
{
    if (layout == SLOT_LAYOUT_BUILDER) {
        if (window == 0)
            return USER_BUILDER_TEXT_PAGES;
        if (window == 1)
            return USER_BUILDER_DATA_PAGES;
        if (window == 2)
            return USER_BUILDER_HEAP_PAGES;
        return USER_BUILDER_STACK_PAGES;
    }
    if (layout == SLOT_LAYOUT_LARGE) {
        if (window == 0)
            return USER_LARGE_TEXT_PAGES;
        if (window == 1)
            return USER_LARGE_DATA_PAGES;
        if (window == 2)
            return USER_LARGE_HEAP_PAGES;
        return USER_LARGE_STACK_PAGES;
    }
    if (window == 0)
        return USER_TEXT_PAGES;
    if (window == 1)
        return USER_DATA_PAGES;
    if (window == 2)
        return USER_HEAP_PAGES;
    return USER_STACK_PAGES;
}

/** @brief Return the physical backing base for a slot and layout.
 *
 * @param slot Process slot index.
 * @param layout SLOT_LAYOUT_* value.
 * @return Physical SDRAM base.
 */
static unsigned layout_ram_base(unsigned slot, unsigned layout)
{
    if (layout == SLOT_LAYOUT_BUILDER)
        return USER_BUILDER_RAM + slot * USER_BUILDER_SLOT_BYTES;
    return USER_RAM + slot * USER_STRIDE;
}

/** @brief Return the physical slab size for a process layout.
 *
 * @param layout SLOT_LAYOUT_* value.
 * @return Slab bytes.
 */
static unsigned layout_slot_bytes(unsigned layout)
{
    return layout == SLOT_LAYOUT_BUILDER ? USER_BUILDER_SLOT_BYTES : USER_STRIDE;
}

/** @brief Return the text window size for a slot's active layout.
 *
 * @param slot Process slot index.
 * @return Text bytes.
 */
static unsigned slot_text_bytes(unsigned slot)
{
    return layout_text_bytes(slot_layout[slot]);
}

/** @brief Return the data base for a slot's active layout.
 *
 * @param slot Process slot index.
 * @return Virtual data base.
 */
static unsigned slot_data_base(unsigned slot)
{
    return layout_data_base(slot_layout[slot]);
}

/** @brief Return the data window size for a slot's active layout.
 *
 * @param slot Process slot index.
 * @return Data bytes.
 */
static unsigned slot_data_bytes(unsigned slot)
{
    return layout_data_bytes(slot_layout[slot]);
}

/** @brief Return the heap base for a slot's active layout.
 *
 * @param slot Process slot index.
 * @return Virtual heap base.
 */
static unsigned slot_heap_base(unsigned slot)
{
    return layout_heap_base(slot_layout[slot]);
}

/** @brief Return the heap size for a slot's active layout.
 *
 * @param slot Process slot index.
 * @return Heap bytes.
 */
static unsigned slot_heap_bytes(unsigned slot)
{
    return layout_heap_bytes(slot_layout[slot]);
}

/** @brief Return the stack base for a slot's active layout.
 *
 * @param slot Process slot index.
 * @return Virtual stack base.
 */
static unsigned slot_stack_base(unsigned slot)
{
    return layout_stack_base(slot_layout[slot]);
}

/** @brief Return the top of user space for a slot's active layout.
 *
 * @param slot Process slot index.
 * @return Virtual end of user space.
 */
static unsigned slot_top(unsigned slot)
{
    return layout_top(slot_layout[slot]);
}

/** @brief Return the physical backing base for a slot's active layout.
 *
 * @param slot Process slot index.
 * @return Physical SDRAM base.
 */
static unsigned slot_ram_base(unsigned slot)
{
    return layout_ram_base(slot, slot_layout[slot]);
}

/** @brief Return true for the two fixed job IDs the shell can submit directly.
 *
 * @param id Job id (JOB_WORKER or JOB_COUNTDOWN).
 * @return True for a supported job id.
 */
static int valid_job(unsigned id)
{
    return id == JOB_WORKER || id == JOB_COUNTDOWN;
}

/** @brief A slot stays busy until it completes, faults, or is killed.
 * A sleeping job is still active and must not be reused for a new launch.

 *
 * @param id Process slot index.
 * @return True while the slot is active or sleeping.
 */
static int job_active(unsigned id)
{
    return job_state[id] == JOB_ACTIVE || job_state[id] == JOB_ACTIVE + 1u;
}

/** @brief Fence the instruction cache after loading new code.
 * FENCE.I is a remote shootdown: it writes back the requesting hart's
 * D-cache and invalidates both harts' I-caches and TLBs. fence_lock
 * serializes those maintenance windows so two loads cannot overlap their
 * fences.

 *
 */
static void load_fence(void)
{
    spin_lock(&fence_lock);
    flush_icache();
    spin_unlock(&fence_lock);
}

/** Program the per-hart compare register for the next time slice.
 * The high word is parked first so a wrap cannot fire an early interrupt.
 * `clear_tick()` drops any pending STIP before the new deadline is armed.
 *
 * @param hart Hart id (0 or 1).
 */
static void arm_tick(unsigned hart)
{
    unsigned hi;
    unsigned lo;
    unsigned next;
    volatile unsigned *cmp = (volatile unsigned *)(0x80000020u + hart * 0x40u);

    cmp[1] = 0xffffffffu;
    clear_tick();
    do {
        hi = MTIME_HIGH;
        lo = MTIME_LOW;
    } while (hi != MTIME_HIGH);
    next = lo + SLICE_TICKS;
    cmp[0] = next;
    cmp[1] = hi + (next < lo);
}

/** Encode a leaf PTE for physical address `pa`.
 * The SoC MMU consumes `pa >> 2` directly, so this differs from the
 * architectural Sv32 `ppn << 10` encoding. `PTE_V` is always set.
 *
 * @param pa Physical address.
 * @param flags PTE permission bits.
 * @return Encoded page-table entry.
 */
static unsigned pte(unsigned pa, unsigned flags)
{
    return (pa >> 2) | flags | PTE_V;
}

/* The APB bridge holds a UART data write until the TX FIFO has room, so
   the store itself is the only wait needed. Polling the status register
   first doubled the MMIO traffic for every character. */
static void put_byte(char c);

/** @brief Print `w` as eight lowercase hexadecimal digits.
 *
 * @param w Word to print.
 */
static void put_hex(unsigned w)
{
    int i;
    for (i = 7; i >= 0; --i) {
        unsigned n = (w >> (unsigned)(i * 4)) & 15u;
        put_byte((char)(n < 10u ? '0' + n : 'a' + n - 10u));
    }
}

/*
 * Crash diagnostics.
 *
 * A fatal trap reports the faulting context over the UART: the cause, the
 * faulting address, the register file, and a backtrace of the faulting
 * stack. Backtraces walk the frame records roco_cc emits ([s0+12] holds
 * the return address, [s0+8] the caller's s0) and resolve addresses with
 * the symbol tables linked in by tools/mksyms.py.
 *
 * Everything here writes the UART directly: a crash may interrupt any
 * kernel path, including one that already holds the console lock.
 */
/// Maximum program tables generated by tools/mksyms.py.
#define CRASH_MAX_PROGRAMS 16
/// Maximum symbols per kernel or user program table.
#define CRASH_MAX_SYMBOLS 1024
/// Maximum frames printed by the frame-pointer walk.
#define CRASH_MAX_FRAMES 16
/// Maximum stack words printed by the fallback scanner.
#define CRASH_SCAN_FRAMES 8
/// Supervisor stack size, matching the boot.S allocation.
#define CRASH_STACK_BYTES 8192u

/* roco_cc cannot declare an array of unknown size, but these bounds are
   only for indexing: the count tables say how much was really linked. */
extern const unsigned crash_kernel_text[2];
extern const unsigned crash_kernel_sym_count;
extern const unsigned crash_kernel_sym_addrs[CRASH_MAX_SYMBOLS];
extern const char *crash_kernel_sym_names[CRASH_MAX_SYMBOLS];
extern const unsigned crash_program_count;
extern const char *crash_program_paths[CRASH_MAX_PROGRAMS];
extern const unsigned crash_program_text_start[CRASH_MAX_PROGRAMS];
extern const unsigned crash_program_text_end[CRASH_MAX_PROGRAMS];
extern const unsigned crash_program_sym_count[CRASH_MAX_PROGRAMS];
extern const unsigned *crash_program_sym_addrs[CRASH_MAX_PROGRAMS];
extern const char **crash_program_sym_names[CRASH_MAX_PROGRAMS];
extern unsigned crash_stack_tops[2];

/* Active backtrace context. A crash prints one report and halts (or retires
   the faulting job), so plain globals keep the unwinder's signature small. */
static const unsigned *trace_addrs;
static const char **trace_names;
static unsigned trace_count;
static unsigned trace_text_lo;
static unsigned trace_text_hi;
static unsigned trace_va_base;
static unsigned trace_pa_base;
static unsigned trace_stack_lo;
static unsigned trace_stack_hi;

/* Inode of each /bin program in the symbol tables; 0 when this image does
   not contain it. Resolved at boot so a crash never takes filesystem locks. */
static unsigned crash_prog_ino[CRASH_MAX_PROGRAMS];
/* Set while a crash report is printing so the other hart stops writing. */
static volatile unsigned panic_mode;

static char *user_alias(unsigned slot, unsigned addr);

/** Return an ABI register name from fixed five-byte entries. */
static const char *crash_reg_name(unsigned reg)
{
    unsigned offset = (reg & 7u) * 5u;
    if (reg < 8u)
        return "zero\0ra\0\0\0sp\0\0\0gp\0\0\0tp\0\0\0t0\0\0\0t1\0\0\0t2\0\0" + offset;
    if (reg < 16u)
        return "s0\0\0\0s1\0\0\0a0\0\0\0a1\0\0\0a2\0\0\0a3\0\0\0a4\0\0\0a5\0\0" + offset;
    if (reg < 24u)
        return "a6\0\0\0a7\0\0\0s2\0\0\0s3\0\0\0s4\0\0\0s5\0\0\0s6\0\0\0s7\0\0" + offset;
    return "s8\0\0\0s9\0\0\0s10\0\0s11\0\0t3\0\0\0t4\0\0\0t5\0\0\0t6\0\0" + offset;
}

/** @brief Print a NUL-terminated string directly to the UART.
 *
 * @param s NUL-terminated string.
 */
static void put_str(const char *s)
{
    while (*s != 0)
        put_byte(*s++);
}

/** @brief Print `v` as an unsigned decimal number.
 *
 * @param v Value to print.
 */
static void put_dec(unsigned v)
{
    char digits[10];
    int at = 10;

    do {
        --at;
        digits[at] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0);
    while (at < 10) {
        put_byte(digits[at]);
        ++at;
    }
}

/** @brief Print `w` as hexadecimal without leading zeroes.
 *
 * @param w Word to print.
 */
static void put_hex_min(unsigned w)
{
    int i = 7;

    while (i > 0 && ((w >> (unsigned)(i * 4)) & 15u) == 0)
        --i;
    for (; i >= 0; --i) {
        unsigned n = (w >> (unsigned)(i * 4)) & 15u;
        put_byte((char)(n < 10u ? '0' + n : 'a' + n - 10u));
    }
}

/** @brief Return a human-readable name for a synchronous `scause` value.
 *
 * @param cause Synchronous `scause` value.
 * @return Cause name, or 0 when the cause is unknown.
 */
static const char *crash_cause_name(unsigned cause)
{
    if (cause == 0u)
        return "instruction address misaligned";
    if (cause == 1u)
        return "instruction access fault";
    if (cause == 2u)
        return "illegal instruction";
    if (cause == 3u)
        return "breakpoint";
    if (cause == 4u)
        return "load address misaligned";
    if (cause == 5u)
        return "load access fault";
    if (cause == 6u)
        return "store address misaligned";
    if (cause == 7u)
        return "store access fault";
    if (cause == 8u)
        return "user-mode ecall";
    if (cause == 9u)
        return "supervisor-mode ecall";
    if (cause == 12u)
        return "instruction page fault";
    if (cause == 13u)
        return "load page fault";
    if (cause == 15u)
        return "store page fault";
    return 0;
}

/** Find the function containing `pc` in an ascending address table.
 * Returns the symbol name and stores the byte offset in `offset`, or
 * returns 0 when `pc` precedes the first symbol.
 */
static const char *crash_symbol(unsigned pc, const unsigned *addrs,
                                const char **names, unsigned count,
                                unsigned *offset)
{
    unsigned lo = 0;
    unsigned hi = count;

    while (lo < hi) {
        unsigned mid = (lo + hi) / 2u;
        if (addrs[mid] <= pc)
            lo = mid + 1u;
        else
            hi = mid;
    }
    if (lo == 0)
        return 0;
    *offset = pc - addrs[lo - 1u];
    return names[lo - 1u];
}

/** @brief Print `name+0xoffset` for `pc`, or nothing when it is not in text.
 *
 * @param pc Program counter to resolve.
 * @param addrs Ascending symbol addresses.
 * @param names Symbol name table.
 * @param count Number of symbols.
 */
static void crash_where(unsigned pc, const unsigned *addrs, const char **names,
                        unsigned count)
{
    unsigned offset = 0;
    const char *name;

    name = crash_symbol(pc, addrs, names, count, &offset);
    if (name != 0) {
        put_str("  ");
        put_str(name);
        put_str("+0x");
        put_hex_min(offset);
    }
}

/** @brief Read a stack word through the backtrace translation.
 * Stack words live either in the identity-mapped kernel image or in a
 * user slot's backing RAM; both are reached as pa_base + (addr - va_base).
 *
 * @param va_base Virtual base of the stack window.
 * @param pa_base Physical base backing the window.
 * @param lo Lowest valid stack address.
 * @param hi One past the highest valid stack address.
 * @param addr Virtual address to read.
 * @param value Receives the stack word.
 * @return 1 when the word was read, 0 when the address is outside the window.
 */
static int crash_peek(unsigned va_base, unsigned pa_base, unsigned lo,
                      unsigned hi, unsigned addr, unsigned *value)
{
    if (hi < 4u || addr < lo || addr > hi - 4u)
        return 0;
    *value = *(volatile unsigned *)(pa_base + (addr - va_base));
    return 1;
}

/** @brief Select the symbol table and text bounds for the next backtrace.
 *
 * @param addrs Symbol address table.
 * @param names Symbol name table.
 * @param count Number of symbols.
 * @param text_lo Lowest text address.
 * @param text_hi One past the highest text address.
 */
static void crash_trace_target(const unsigned *addrs, const char **names,
                               unsigned count, unsigned text_lo,
                               unsigned text_hi)
{
    trace_addrs = addrs;
    trace_names = names;
    trace_count = count;
    trace_text_lo = text_lo;
    trace_text_hi = text_hi;
}

/** @brief Select the stack window and its backing-RAM translation for a backtrace.
 *
 * @param va_base Virtual base of the stack window.
 * @param pa_base Physical base backing the window.
 * @param stack_lo Lowest stack address.
 * @param stack_hi One past the highest stack address.
 */
static void crash_trace_stack(unsigned va_base, unsigned pa_base,
                              unsigned stack_lo, unsigned stack_hi)
{
    trace_va_base = va_base;
    trace_pa_base = pa_base;
    trace_stack_lo = stack_lo;
    trace_stack_hi = stack_hi;
}

/** @brief Print one numbered backtrace frame.
 *
 * @param index Frame number.
 * @param pc Program counter for the frame.
 */
static void crash_frame(unsigned index, unsigned pc)
{
    put_str("      #");
    put_dec(index);
    put_byte(' ');
    put_hex(pc);
    crash_where(pc, trace_addrs, trace_names, trace_count);
    put_byte('\n');
}

/** Walk roco_cc frame records starting at `pc`, `fp`, and `sp`.
 * Each record stores the return address at `[fp+12]` and the caller's
 * frame pointer at `[fp+8]`. Returns the number of frames printed,
 * including the faulting PC.
 *
 * @param pc Faulting program counter.
 * @param fp Frame pointer.
 * @param sp Stack pointer.
 * @return Number of frames printed.
 */
static unsigned crash_unwind(unsigned pc, unsigned fp, unsigned sp)
{
    unsigned frames = 1;
    unsigned ra;
    unsigned next;

    crash_frame(0, pc);
    for (;;) {
        if (frames >= CRASH_MAX_FRAMES || trace_stack_hi < 16u)
            break;
        if (fp < trace_stack_lo || fp > trace_stack_hi - 16u ||
            (fp & 3u) != 0)
            break;
        if (!crash_peek(trace_va_base, trace_pa_base, trace_stack_lo,
                        trace_stack_hi, fp + 12u, &ra))
            break;
        if (ra < trace_text_lo || ra >= trace_text_hi)
            break;
        /* A return address points just past the call: name the call site. */
        crash_frame(frames, ra);
        if (!crash_peek(trace_va_base, trace_pa_base, trace_stack_lo,
                        trace_stack_hi, fp + 8u, &next))
            break;
        if (next <= fp)
            break;
        fp = next;
        ++frames;
    }
    return frames;
}

/** @brief Fallback for a corrupted frame chain.
 * Report stack words that point into text. Slower and noisier than
 * crash_unwind(), but it still names code.

 *
 * @param from First stack address to inspect.
 * @return Number of candidate words printed.
 */
static unsigned crash_scan(unsigned from)
{
    unsigned addr = from & ~3u;
    unsigned printed = 0;
    unsigned value;

    if (addr < trace_stack_lo)
        addr = trace_stack_lo;
    while (trace_stack_hi >= 4u && addr <= trace_stack_hi - 4u &&
           printed < CRASH_SCAN_FRAMES) {
        if (crash_peek(trace_va_base, trace_pa_base, trace_stack_lo,
                       trace_stack_hi, addr, &value) &&
            value >= trace_text_lo && value < trace_text_hi) {
            put_str("      ? ");
            put_hex(addr);
            put_str(" -> ");
            put_hex(value);
            crash_where(value, trace_addrs, trace_names, trace_count);
            put_byte('\n');
            ++printed;
        }
        addr += 4u;
    }
    return printed;
}

/** @brief Return the `/bin` path whose inode is loaded in `slot`.
 *
 * @param slot Process slot index.
 * @return Program path, or 0 when the inode is unknown.
 */
static const char *crash_program_path(unsigned slot)
{
    unsigned ino = proc_ino[slot];
    unsigned i;

    if (ino == 0)
        return 0;
    for (i = 0; i < crash_program_count && i < CRASH_MAX_PROGRAMS; ++i)
        if (crash_prog_ino[i] == ino)
            return crash_program_paths[i];
    return 0;
}

/** @brief Print all 32 integer registers, four per line.
 *
 * @param frame Trap frame to print.
 */
static void crash_registers(unsigned *frame)
{
    unsigned i;
    unsigned r;

    for (i = 0; i < 32; i += 4) {
        for (r = i; r < i + 4u; ++r) {
            put_byte(' ');
            put_str(crash_reg_name(r));
            put_byte(' ');
            put_hex(r == 0 ? 0 : frame[r]);
        }
        put_byte('\n');
    }
}

/** @brief Print a user-slot backtrace.
 * Prefer the symbol table for the inode assigned to the slot; fall back to
 * the whole user text range and the generic text bounds when it is unknown.
 *
 * @param slot Process slot index.
 * @param pc Faulting program counter.
 * @param fp Frame pointer.
 * @param sp Stack pointer.
 */
static void crash_user_stack(unsigned slot, unsigned pc, unsigned fp,
                             unsigned sp)
{
    const unsigned *addrs = 0;
    const char **names = 0;
    unsigned count = 0;
    unsigned text_lo = USER_BASE;
    unsigned text_hi = USER_BASE + slot_text_bytes(slot);
    unsigned ram = slot_ram_base(slot);
    unsigned stack_lo = slot_stack_base(slot);
    unsigned stack_hi = slot_top(slot);
    unsigned ino = proc_ino[slot];
    unsigned i;

    for (i = 0; i < crash_program_count && i < CRASH_MAX_PROGRAMS; ++i) {
        if (ino != 0 && crash_prog_ino[i] == ino) {
            text_lo = crash_program_text_start[i];
            text_hi = crash_program_text_end[i];
            count = crash_program_sym_count[i];
            addrs = crash_program_sym_addrs[i];
            names = crash_program_sym_names[i];
            break;
        }
    }
    if (sp < stack_lo)
        sp = stack_lo;
    put_str("    user stack ");
    put_hex(sp);
    put_str("..");
    put_hex(stack_hi);
    put_byte('\n');
    crash_trace_target(addrs, names, count, text_lo, text_hi);
    crash_trace_stack(USER_BASE, ram, stack_lo, stack_hi);
    if (crash_unwind(pc, fp, sp) <= 1 && crash_scan(sp) == 0)
        put_str("      (no return addresses)\n");
}

/** @brief Print a supervisor backtrace using the kernel symbol table.
 *
 * @param hart Hart id (0 or 1).
 * @param pc Faulting program counter.
 * @param fp Frame pointer.
 * @param sp Stack pointer.
 */
static void crash_kernel_stack(unsigned hart, unsigned pc, unsigned fp,
                               unsigned sp)
{
    unsigned top = crash_stack_tops[hart & 1u];
    unsigned lo = top - CRASH_STACK_BYTES;

    put_str("    kernel stack ");
    put_hex(sp);
    put_str("..");
    put_hex(top);
    put_byte('\n');
    crash_trace_target(crash_kernel_sym_addrs, crash_kernel_sym_names,
                       crash_kernel_sym_count, crash_kernel_text[0],
                       crash_kernel_text[1]);
    crash_trace_stack(0, 0, lo, top);
    if (crash_unwind(pc, fp, sp) <= 1 && crash_scan(sp) == 0)
        put_str("      (no return addresses)\n");
}

/** @brief Report a fatal supervisor or user trap.
 * A user fault from a job slot is recoverable: the caller retires the job
 * after the report. Everything else prints `panic` and halts.
 *
 * @param hart Hart id (0 or 1).
 * @param frame Trap frame to report.
 * @param cause Trap cause.
 * @param tval Faulting address or instruction.
 * @param user Nonzero for a trap from user mode.
 */
void crash_fatal(unsigned hart, unsigned *frame, unsigned cause, unsigned tval,
                 int user)
{
    unsigned slot = console_image() ? current[hart] : hart;
    const char *program = crash_program_path(slot);
    const char *name = crash_cause_name(cause);
    unsigned epc = frame[TF_PC];
    int recoverable = user && console_image() && slot != 0;

    /* A user trap cannot hold the UART lock. Drain any message already
       being written by the peer before printing the report. */
    if (user)
        spin_lock(&uart_lock);
    panic_mode = 1;
    put_byte('\n');
    put_str(recoverable ? "*** roco_os fault: " : "*** roco_os panic: ");
    put_str(user ? "user" : "supervisor");
    put_str("-mode fault on hart ");
    put_dec(hart);
    if (program != 0) {
        put_str(", pid ");
        put_dec(slot + 1u);
        put_str(" (");
        put_str(program);
        put_byte(')');
    }
    put_byte('\n');
    put_str("    cause ");
    put_dec(cause);
    if (name != 0) {
        put_str(" (");
        put_str(name);
        put_byte(')');
    }
    put_str("  epc ");
    put_hex(epc);
    put_str("  tval ");
    put_hex(tval);
    put_byte('\n');
    crash_registers(frame);
    if (user)
        crash_user_stack(slot, epc, frame[8], frame[2]);
    else
        crash_kernel_stack(hart, epc, frame[8], frame[2]);
    if (recoverable)
        panic_mode = 0;
    if (user)
        spin_unlock(&uart_lock);
}

/** @brief Report a fatal machine-mode trap and halt.
 * M-mode traps are firmware-protocol bugs: there is no supervisor trap
 * frame, so only `mepc`, `mtval`, and the current stack are available.
 *
 * @param hart Hart id (0 or 1).
 * @param epc Faulting machine PC.
 * @param cause Machine trap cause.
 * @param tval Faulting address or instruction.
 * @param sp Machine stack pointer.
 */
void machine_fatal(unsigned hart, unsigned epc, unsigned cause, unsigned tval,
                   unsigned sp)
{
    unsigned top = crash_stack_tops[hart & 1u];
    unsigned lo = top - CRASH_STACK_BYTES;

    panic_mode = 1;
    put_byte('\n');
    put_str("*** roco_os panic: machine-mode fault on hart ");
    put_dec(hart);
    put_byte('\n');
    put_str("    cause ");
    put_dec(cause);
    put_str("  mepc ");
    put_hex(epc);
    put_str("  mtval ");
    put_hex(tval);
    put_str("  sp ");
    put_hex(sp);
    put_byte('\n');
    put_str("    kernel stack ");
    put_hex(sp);
    put_str("..");
    put_hex(top);
    put_byte('\n');
    crash_trace_target(crash_kernel_sym_addrs, crash_kernel_sym_names,
                       crash_kernel_sym_count, crash_kernel_text[0],
                       crash_kernel_text[1]);
    crash_trace_stack(0, 0, lo, top);
    if (crash_scan(sp) == 0)
        put_str("      (no return addresses)\n");
    TOHOST = 0xbad00000u | (hart << 8) | (cause & 0xffu);
    for (;;) {}
}

/** @brief Write one byte to the UART; the APB bridge stalls until TX has room.
 *
 * @param c Byte to transmit.
 */
static void put_byte(char c)
{
    UART_DATA = (unsigned char)c;
}

/** Write a console message on behalf of `pid`.
 * In the console image only the current owner may write; background jobs
 * and the non-owning hart drop their output. A panic suppresses all writes
 * so the crash report cannot be interleaved with user output.
 *
 * @param pid Console pid (slot + 1).
 * @param src Kernel buffer to write.
 * @param len Byte count.
 */
static void console_write(unsigned pid, const char *src, unsigned len)
{
    unsigned i;

    if (console_image() && pid != console_owner)
        return;
    spin_lock(&uart_lock);
    if (!panic_mode) {
        for (i = 0; i < len; ++i)
            put_byte(src[i]);
    }
    spin_unlock(&uart_lock);
}

/** @brief Return the next UART byte, or -1 when the receive queue is empty.
 *
 * @return Next byte (0-255), or -1 when none is ready.
 */
static int console_readchar(void)
{
    int value = -1;

    spin_lock(&uart_lock);
    if ((UART_STATUS & 2u) != 0)
        value = (int)(UART_DATA & 0xffu);
    spin_unlock(&uart_lock);
    return value;
}

/** Load the packed executable from inode `ino` into a stopped process slot.
 * Header flags select the legacy, extended, or builder virtual layout. All
 * size checks run before the slab or page table is touched, so a malformed
 * image cannot destroy the program already resident in the slot.
 *
 * @param slot Process slot index.
 * @param ino Executable inode.
 * @return 0 on success, or -1 for a bad or truncated image.
 */
static int load_program(unsigned slot, int ino)
{
    unsigned header[4];
    unsigned flags;
    unsigned layout = SLOT_LAYOUT_LEGACY;
    unsigned text_bytes;
    unsigned data_bytes;
    unsigned data_offset;
    unsigned text_words;
    unsigned data_words;
    unsigned payload_bytes;
    unsigned *ram;
    unsigned i;
    int size;
    int ok = 0;

    if (ino < 0)
        return -1;
    /* Hold the filesystem lock across validation and the payload copy so a
       concurrent writer cannot change the inode between them. No FS operation
       that acquires the lock is called from this region. */
    fs_lock();
    if (fs_type_locked(ino) == FS_TYPE_FILE &&
        fs_read_locked(ino, 0, header, EXEC_HEADER_BYTES) ==
            (int)EXEC_HEADER_BYTES &&
        header[0] == EXEC_MAGIC) {
        flags = header[3];
        if ((flags & USER_EXEC_FLAG_VALID) != 0 &&
            (flags & ~EXEC_FLAGS_KNOWN) == 0 &&
            (flags & (USER_EXEC_FLAG_LARGE | USER_EXEC_FLAG_BUILDER)) !=
                (USER_EXEC_FLAG_LARGE | USER_EXEC_FLAG_BUILDER)) {
            if ((flags & USER_EXEC_FLAG_BUILDER) != 0)
                layout = SLOT_LAYOUT_BUILDER;
            else if ((flags & USER_EXEC_FLAG_LARGE) != 0)
                layout = SLOT_LAYOUT_LARGE;
            text_bytes = layout_text_bytes(layout);
            data_bytes = layout_data_bytes(layout);
            data_offset = layout_data_base(layout) - USER_BASE;
            text_words = header[1];
            data_words = header[2];
            if (text_words != 0 &&
                text_words <= text_bytes / 4u &&
                data_words <= data_bytes / 4u) {
                payload_bytes = EXEC_HEADER_BYTES + text_words * 4u +
                                data_words * 4u;
                size = fs_size_locked(ino);
                if (size >= 0 && (unsigned)size >= payload_bytes)
                    ok = 1;
            }
        }
    }
    if (ok) {
        /* The image is fully validated; only now wipe and copy the slab. */
        ram = (unsigned *)layout_ram_base(slot, layout);
        for (i = 0; i < layout_slot_bytes(layout) / 4u; ++i)
            ram[i] = 0;
        if (fs_read_locked(ino, EXEC_HEADER_BYTES, ram, text_words * 4u) !=
            (int)(text_words * 4u))
            ok = 0;
        if (ok && data_words != 0 &&
            fs_read_locked(ino, EXEC_HEADER_BYTES + text_words * 4u,
                           (char *)ram + data_offset, data_words * 4u) !=
                (int)(data_words * 4u))
            ok = 0;
    }
    fs_unlock();
    if (!ok)
        return -1;
    /* Install the selected layout only after a complete payload copy. */
    setup_space(slot, layout);
    slot_layout[slot] = layout;
    proc_brk[slot] = layout_heap_base(layout);
    load_fence();
    return 0;
}

/** @brief Build the slot's Sv32 mappings without activating them on the current hart.
 * Text, data, and heap pages follow the selected layout; the guard page stays
 * unmapped and the stack remains writable.
 *
 * @param slot Process slot index.
 * @param layout SLOT_LAYOUT_* value.
 */
static void setup_space(unsigned slot, unsigned layout)
{
    unsigned *root = page_tables + 2048u * slot;
    unsigned *leaf = root + 1024u;
    unsigned pa = layout_ram_base(slot, layout);
    unsigned text_pages = layout_pages(layout, 0);
    unsigned data_pages = layout_pages(layout, 1);
    unsigned heap_pages = layout_pages(layout, 2);
    unsigned stack_pages = layout_pages(layout, 3);
    unsigned data_page = (layout_data_base(layout) - USER_BASE) / PAGE_SIZE;
    unsigned heap_page = (layout_heap_base(layout) - USER_BASE) / PAGE_SIZE;
    unsigned stack_page = (layout_stack_base(layout) - USER_BASE) / PAGE_SIZE;
    unsigned i;

    for (i = 0; i < 1024u; ++i)
        leaf[i] = 0;
    for (i = 0; i < text_pages; ++i)
        leaf[i] = pte(pa + i * PAGE_SIZE, PTE_R | PTE_X | PTE_U | PTE_A);
    for (i = 0; i < data_pages; ++i)
        leaf[data_page + i] = pte(pa + (data_page + i) * PAGE_SIZE,
                                  PTE_RW | PTE_U | PTE_A | PTE_D);
    for (i = 0; i < heap_pages; ++i)
        leaf[heap_page + i] = pte(pa + (heap_page + i) * PAGE_SIZE,
                                  PTE_RW | PTE_U | PTE_A | PTE_D);
    for (i = 0; i < stack_pages; ++i)
        leaf[stack_page + i] = pte(pa + (stack_page + i) * PAGE_SIZE,
                                   PTE_RW | PTE_U | PTE_A | PTE_D);

    root[USER_BASE >> 22] = pte((unsigned)leaf, 0);
    /* Supervisor-only identity mappings: RAM (kernel, aliases, stacks), MMIO. */
    root[0x10000000u >> 22] = pte(0x10000000u, PTE_RW | PTE_X | PTE_A | PTE_D);
    root[FS_RAM_BASE >> 22] = pte(FS_RAM_BASE, PTE_RW | PTE_A | PTE_D);
    root[0x80000000u >> 22] = pte(0x80000000u, PTE_RW | PTE_A | PTE_D);
}

/** Assign `first` (or `fallback`) to a slot at boot.
 * Builds the page table, loads the executable, and records the inode.
 * Returns 0 on success, or -1 when neither path exists.
 *
 * @param slot Process slot index.
 * @param first Preferred path.
 * @param fallback Path to try when `first` is absent.
 * @return 0 on success, or -1 when neither path exists or loading fails.
 */
static int setup_user(unsigned slot, const char *first, const char *fallback)
{
    const char *chosen = first;
    int ino = fs_lookup_path(0, first);
    if (ino < 0) {
        chosen = fallback;
        ino = fs_lookup_path(0, fallback);
    }
    if (ino < 0)
        return -1;
    if (load_program(slot, ino) != 0)
        return -1;
    if (stage_launch(slot, slot, 0, chosen, 0) != 0)
        return -1;
    proc_ino[slot] = (unsigned)ino;
    return 0;
}

/** Reset a slot's descriptor table and working directory.
 * Descriptors 0-2 become console input, output, and output; the program
 * break returns to the bottom of the heap.
 *
 * @param slot Process slot index.
 */
static void fd_reset(unsigned slot)
{
    unsigned fd;

    for (fd = 0; fd < MAX_FDS; ++fd) {
        fd_kind[slot][fd] = FD_FREE;
        fd_obj[slot][fd] = 0;
        fd_off[slot][fd] = 0;
        fd_flags[slot][fd] = 0;
    }
    fd_kind[slot][0] = FD_CONSOLE;
    fd_flags[slot][0] = FS_O_RDONLY;
    fd_kind[slot][1] = FD_CONSOLE;
    fd_flags[slot][1] = FS_O_WRONLY;
    fd_kind[slot][2] = FD_CONSOLE;
    fd_flags[slot][2] = FS_O_WRONLY;
    proc_cwd[slot] = 0;
    proc_brk[slot] = slot_heap_base(slot);
}

/** One-time boot initialization on hart 0, before hart 1 uses shared state.
 * Mounts the packed rootfs, records which image this is, resolves crash
 * symbol inodes, resets descriptor tables, and loads the initial programs.
 * The `A`-`E` markers bracket each phase on the UART; a failed phase writes
 * a distinct `TOHOST` code and halts.
 *
 */
void kernel_init(void)
{
    unsigned slot;

    put_byte('A');
    {
        int mounted = fs_init(&rootfs_count, rootfs_entries, rootfs_names, rootfs_data);
        if (mounted != 0) {
            TOHOST = 0xbad00100u | (unsigned)mounted;
            for (;;) {}
        }
    }
    is_console = fs_lookup_path(0, "/bin/shell") >= 0;
    /* Resolve the crash symbol tables' programs while the filesystem is
       quiet and every image file is still in place. */
    for (slot = 0; slot < crash_program_count && slot < CRASH_MAX_PROGRAMS;
         ++slot) {
        int ino = fs_lookup_path(0, crash_program_paths[slot]);
        crash_prog_ino[slot] = ino > 0 ? (unsigned)ino : 0u;
    }
    put_byte('B');
    for (slot = 0; slot < MAX_PROCS; ++slot)
        fd_reset(slot);
    put_byte('C');
    /* The manifest decides the image: a shell means console, a probe
       means the fault test, otherwise the fixed hello/worker pair. */
    if (setup_user(0, "/bin/shell", "/bin/hello") != 0 ||
        setup_user(1, "/bin/probe", "/bin/worker") != 0) {
        TOHOST = 0xbad00200u;
        for (;;) {}
    }
    put_byte('D');
    if (fs_lookup_path(0, "/bin/countdown") >= 0 &&
        setup_user(2, "/bin/countdown", "/bin/countdown") != 0) {
        TOHOST = 0xbad00201u;
        for (;;) {}
    }
    put_byte('E');
}

/** @brief Install the slot's Sv32 root page table on the current hart.
 *
 * @param slot Process slot index.
 */
static void switch_space(unsigned slot)
{
    unsigned root = (unsigned)(page_tables + 2048u * slot);
    enable_paging(0x80000000u | (root >> 12));
}

/** Return true while a sleep deadline remains in the future.
 * The comparison is wrap-safe: the low 32 bits of `mtime` lap every
 * 45 seconds at the simulation clock, so compare elapsed time against
 * the requested duration rather than the absolute deadline.
 *
 * @param slot Process slot index.
 * @return True while the sleep deadline has not expired.
 */
static int sleeping(unsigned slot)
{
    return sleep_ticks[slot] != 0 &&
        (MTIME_LOW - sleep_start[slot]) < sleep_ticks[slot];
}

/** Return true when a slot can run on `hart` right now.
 * The shell (slot 0) is pinned to hart 0; job slots run only on the hart
 * recorded in their JOB_ACTIVE+hart state. Sleeping slots are not runnable.
 *
 * @param slot Process slot index.
 * @param hart Hart id (0 or 1).
 * @return True when the slot may run on `hart`.
 */
static int runnable(unsigned slot, unsigned hart)
{
    if (slot == 0)
        return hart == 0 && !sleeping(0);
    return job_state[slot] == JOB_ACTIVE + hart && !sleeping(slot);
}

/** Pick the next runnable slot after `current[hart]`.
 * Round-robin over all slots gives job slots and the shell equal chances
 * within a hart. Returns MAX_PROCS when nothing is runnable.
 *
 * @param hart Hart id (0 or 1).
 * @return Next runnable slot, or MAX_PROCS when none is runnable.
 */
static unsigned next_slot(unsigned hart)
{
    unsigned slot = current[hart];
    unsigned i;
    for (i = 1; i <= MAX_PROCS; ++i) {
        slot = (slot + 1u) % MAX_PROCS;
        if (runnable(slot, hart))
            return slot;
    }
    return MAX_PROCS;
}

/** Release the process slot after its hart has stopped using its context. */
static void retire_job(unsigned slot, unsigned state)
{
    saved[slot] = 0;
    sleep_start[slot] = 0;
    sleep_ticks[slot] = 0;
    if (console_owner == slot + 1u)
        console_owner = 1;
    job_state[slot] = state;
}

/** Acknowledge kills on hart 1 and report whether its outgoing frame died.
 *
 * @param outgoing Slot with a live trap frame, or MAX_PROCS in the idle loop.
 * @return Nonzero if the outgoing frame must be discarded.
 */
static int reap_worker_kills(unsigned outgoing)
{
    unsigned slot;
    int discard = 0;

    for (slot = 1; slot < MAX_PROCS; ++slot) {
        if (kill_pending[slot]) {
            retire_job(slot, JOB_IDLE);
            discard = discard || slot == outgoing;
            kill_pending[slot] = 0;
        }
    }
    return discard;
}

/** Run the next eligible console-image task on `hart`.
 * A saved slot resumes its register context; a fresh launch resets its
 * writable memory, descriptors, and context. Returns to user mode through
 * the assembly restore path rather than through its C caller.
 *
 * @param stack_top Supervisor stack top.
 * @param hart Hart id (0 or 1).
 */
void worker_loop(unsigned stack_top, unsigned hart)
{
    unsigned id;
    unsigned cwd;
    unsigned *context;

    set_scratch(stack_top);
    do {
        if (hart == 1)
            reap_worker_kills(MAX_PROCS);
        id = next_slot(hart);
    } while (id == MAX_PROCS);
    current[hart] = id;
    context = contexts + id * TF_SAVED;
    sleep_start[id] = 0;
    sleep_ticks[id] = 0;
    if (!saved[id]) {
        int ino = (int)proc_ino[id];
        /* Always reload text and data. An inode may have been overwritten by
           the native compiler or a file write since its last launch, so a
           cached-text shortcut would execute stale code. */
        if (load_program(id, ino) != 0) {
            retire_job(id, JOB_FAULT);
            restart_worker(stack_top, hart);
        }
        fd_reset(id);
        init_context(id, context, hart, &cwd);
        proc_cwd[id] = cwd;
    }
    switch_space(id);
    arm_tick(hart);
    resume_worker(stack_top, context);
}

/** @brief Supervisor entry from assembly; install a page table and enter user mode.
 *
 * @param hart Hart id (0 or 1).
 * @param stack_top Supervisor stack top.
 */
void supervisor_main(unsigned hart, unsigned stack_top)
{
    unsigned cwd;
    unsigned *context;

    switch_space(hart);
    if (console_image()) {
        if (hart == 1)
            worker_loop(stack_top, hart);
        current[0] = 0;
        init_context(0, contexts, 0, &cwd);
        proc_cwd[0] = cwd;
        arm_tick(hart);
        resume_worker(stack_top, contexts);
    }
    /* Non-console images run one fixed program per hart. */
    context = contexts + hart * TF_SAVED;
    init_context(hart, context, hart, &cwd);
    proc_cwd[hart] = cwd;
    resume_worker(stack_top, context);
}

/** @brief Return the slot number serving `hart` in this image.
 *
 * @param hart Hart id (0 or 1).
 * @return Slot number serving `hart`.
 */
static unsigned current_slot(unsigned hart)
{
    return console_image() ? current[hart] : hart;
}

/** Validate an entire user buffer before accessing a supervisor alias.
 * A nonempty range must fit one permitted region. Text is read-only and
 * crossing the guard page or wrapping the address space is invalid.
 *
 * @param slot Process slot index.
 * @param addr User virtual address.
 * @param len Byte count.
 * @param write Nonzero to require write access.
 * @return 1 when the range is valid, 0 otherwise.
 */
static int user_buffer(unsigned slot, unsigned addr, unsigned len, unsigned write)
{
    unsigned end = addr + len;
    unsigned text_end = USER_BASE + slot_text_bytes(slot);
    unsigned data_base = slot_data_base(slot);
    unsigned data_end = data_base + slot_data_bytes(slot);
    unsigned heap_base = slot_heap_base(slot);
    unsigned heap_end = heap_base + slot_heap_bytes(slot);
    unsigned stack_base = slot_stack_base(slot);
    unsigned top = slot_top(slot);

    if (len == 0)
        return 1;
    if (end < addr)
        return 0;
    if (addr >= USER_BASE && end <= text_end)
        return !write;
    if (addr >= data_base && end <= data_end)
        return 1;
    if (addr >= heap_base && end <= heap_end)
        return 1;
    if (addr >= stack_base && end <= top)
        return 1;
    return 0;
}

/** Translate a validated user virtual address to the slot's backing RAM.
 * The caller must first accept the range with user_buffer().
 */
static char *user_alias(unsigned slot, unsigned addr)
{
    return (char *)(slot_ram_base(slot) + (addr - USER_BASE));
}

/** Read one 32-bit word from a validated user address without assuming
 * alignment. Returns 0 for an invalid or unmapped range.
 *
 * @param slot Process slot index.
 * @param addr User virtual address.
 * @param value Receives the little-endian word.
 * @return 1 on success, 0 for a bad range.
 */
static int user_get_word(unsigned slot, unsigned addr, unsigned *value)
{
    unsigned i;
    unsigned word = 0;

    if (!user_buffer(slot, addr, 4, 0))
        return 0;
    for (i = 0; i < 4; ++i)
        word |= (unsigned)(unsigned char)*user_alias(slot, addr + i) << (i * 8u);
    *value = word;
    return 1;
}

/** Copy a NUL-terminated user string into kernel memory.
 * Stops at the terminating NUL, which must fit before `cap`; returns the
 * string length, or -1 for an invalid range or oversized string.
 *
 * @param slot Process slot index.
 * @param addr User virtual address of the string.
 * @param buffer Kernel destination buffer.
 * @param cap Destination capacity in bytes.
 * @return String length, or -1 for a bad range or oversized string.
 */
static int user_str(unsigned slot, unsigned addr, char *buffer, unsigned cap)
{
    unsigned i;

    if (cap == 0)
        return -1;
    for (i = 0; i + 1 < cap; ++i) {
        if (!user_buffer(slot, addr + i, 1, 0))
            return -1;
        buffer[i] = *user_alias(slot, addr + i);
        if (buffer[i] == 0)
            return (int)i;
    }
    buffer[cap - 1] = 0;
    return -1;
}

/** @brief Copy `n` words into a writable user range; return 0 or -1.
 *
 * @param slot Process slot index.
 * @param addr User virtual destination.
 * @param words Kernel source words.
 * @param n Number of words.
 * @return 0 on success, or -1 for a bad destination.
 */
static int user_put_words(unsigned slot, unsigned addr, const unsigned *words, unsigned n)
{
    unsigned i;
    unsigned *dst;

    if (!user_buffer(slot, addr, n * 4u, 1))
        return -1;
    dst = (unsigned *)user_alias(slot, addr);
    for (i = 0; i < n; ++i)
        dst[i] = words[i];
    return 0;
}

/** @brief Copy a NUL-terminated string into a writable user range of `cap` bytes.
 *
 * @param slot Process slot index.
 * @param addr User virtual destination.
 * @param cap Destination capacity in bytes.
 * @param s Kernel source string.
 * @return 0 on success, or -1 for a bad destination or short buffer.
 */
static int user_put_string(unsigned slot, unsigned addr, unsigned cap, const char *s)
{
    unsigned n = 0;
    unsigned i;

    while (s[n] != 0)
        ++n;
    if (n + 1u > cap || !user_buffer(slot, addr, n + 1u, 1))
        return -1;
    for (i = 0; i <= n; ++i)
        *user_alias(slot, addr + i) = s[i];
    return 0;
}

/** Clear one slot's staged launch state. The caller holds launch_lock.
 *
 * @param slot Process slot index.
 */
static void launch_clear(unsigned slot)
{
    launch_argc[slot] = 0;
    launch_arg_len[slot] = 0;
    launch_path_len[slot] = 0;
    launch_argv_set[slot] = 0;
}

/** Copy a path and optional argv from user memory into kernel staging.
 * The caller's stack may be wiped by the launch, so all argument text is
 * copied first. argv is bounded to MAX_ARGV entries and MAX_ARG_BYTES of
 * text; every pointer is validated before it is dereferenced.
 *
 * @param dest_slot Slot receiving the launch.
 * @param src_slot Slot whose user memory holds argv, or dest_slot when none.
 * @param cwd Working directory to inherit on a fresh launch.
 * @param path Resolved executable path in kernel memory.
 * @param argv_va User argv vector, or 0 to synthesize `argv[0] = path`.
 * @return 0 on success, or -1 for an invalid pointer or oversized vector.
 */
static int stage_launch(unsigned dest_slot, unsigned src_slot, unsigned cwd,
                        const char *path, unsigned argv_va)
{
    unsigned path_len = 0;
    unsigned argc = 0;
    unsigned off = 0;
    unsigned i;
    int ok = 1;

    while (path[path_len] != 0) {
        ++path_len;
        if (path_len + 1u > FS_MAX_PATH)
            return -1;
    }
    spin_lock(&launch_lock);
    launch_clear(dest_slot);
    launch_cwd[dest_slot] = cwd;
    for (i = 0; i <= path_len; ++i)
        launch_paths[dest_slot][i] = path[i];
    launch_path_len[dest_slot] = path_len;
    if (argv_va != 0) {
        unsigned word;
        launch_argv_set[dest_slot] = 1;
        while (argc < MAX_ARGV) {
            int n;
            if (!user_get_word(src_slot, argv_va + argc * 4u, &word)) {
                ok = 0;
                break;
            }
            if (word == 0)
                break;
            n = user_str(src_slot, word, launch_args[dest_slot] + off,
                         MAX_ARG_BYTES - off);
            if (n < 0) {
                ok = 0;
                break;
            }
            off += (unsigned)n + 1u;
            ++argc;
        }
        if (ok && argc == MAX_ARGV) {
            if (!user_get_word(src_slot, argv_va + argc * 4u, &word) ||
                word != 0)
                ok = 0;
        }
        if (ok) {
            launch_argc[dest_slot] = argc;
            launch_arg_len[dest_slot] = off;
        }
    }
    if (!ok)
        launch_clear(dest_slot);
    spin_unlock(&launch_lock);
    return ok ? 0 : -1;
}

/** Copy the staged argv onto a fresh user stack and build the pointer array.
 * Strings are copied first, then argv[] and its NULL terminator are placed
 * below them. The staging is consumed on success.
 *
 * @param slot Process slot index.
 * @param sp_out Receives the new 16-byte-aligned stack pointer.
 * @param argc_out Receives the argument count.
 * @param argv_out Receives the argv user address.
 * @param cwd_out Receives the inherited working directory, or 0.
 * @return 0 on success, or -1 when the vector cannot fit the stack.
 */
static int build_arg_stack(unsigned slot, unsigned *sp_out,
                           unsigned *argc_out, unsigned *argv_out,
                           unsigned *cwd_out)
{
    unsigned argc;
    unsigned bytes;
    unsigned str_base;
    unsigned argv_base;
    unsigned sp;
    unsigned top = slot_top(slot);
    unsigned stack_base = slot_stack_base(slot);
    unsigned cursor;
    unsigned i;

    spin_lock(&launch_lock);
    if (launch_argv_set[slot]) {
        argc = launch_argc[slot];
        bytes = launch_arg_len[slot];
    } else if (launch_path_len[slot] != 0) {
        argc = 1;
        bytes = launch_path_len[slot] + 1u;
    } else {
        argc = 0;
        bytes = 0;
    }
    bytes = (bytes + 3u) & ~3u;
    if (top - bytes - (argc + 1u) * 4u < stack_base) {
        launch_clear(slot);
        spin_unlock(&launch_lock);
        if (cwd_out != 0)
            *cwd_out = 0;
        return -1;
    }
    str_base = top - bytes;
    argv_base = str_base - (argc + 1u) * 4u;
    /* The psABI requires sp to be 16-byte aligned at function entry. */
    sp = argv_base & ~15u;
    if (sp < stack_base) {
        launch_clear(slot);
        spin_unlock(&launch_lock);
        if (cwd_out != 0)
            *cwd_out = 0;
        return -1;
    }
    if (bytes != 0) {
        unsigned n;
        if (launch_argv_set[slot])
            n = launch_arg_len[slot];
        else
            n = launch_path_len[slot] + 1u;
        for (i = 0; i < n; ++i) {
            char c = launch_argv_set[slot] ? launch_args[slot][i]
                                           : launch_paths[slot][i];
            *user_alias(slot, str_base + i) = c;
        }
    }
    cursor = 0;
    for (i = 0; i < argc; ++i) {
        unsigned addr = str_base + cursor;
        unsigned j;
        if (launch_argv_set[slot]) {
            while (launch_args[slot][cursor] != 0)
                ++cursor;
        } else {
            while (launch_paths[slot][cursor] != 0)
                ++cursor;
        }
        ++cursor;
        for (j = 0; j < 4; ++j)
            *user_alias(slot, argv_base + i * 4u + j) =
                (char)((addr >> (j * 8u)) & 0xffu);
    }
    for (i = 0; i < 4; ++i)
        *user_alias(slot, argv_base + argc * 4u + i) = 0;
    if (cwd_out != 0)
        *cwd_out = launch_cwd[slot];
    launch_clear(slot);
    spin_unlock(&launch_lock);
    *sp_out = sp;
    *argc_out = argc;
    *argv_out = argv_base;
    return 0;
}

/** Seed a fresh user context at USER_BASE with `main(argc, argv)`.
 * The stack is rebuilt from staged arguments; a launch that cannot fit
 * falls back to an empty vector at the normal stack top.
 *
 * @param slot Process slot index.
 * @param context TF_SAVED-word context to fill.
 * @param hart Hart the slot will run on.
 * @param cwd_out Receives the inherited working directory, or 0 to ignore.
 */
static void init_context(unsigned slot, unsigned *context, unsigned hart,
                         unsigned *cwd_out)
{
    unsigned sp;
    unsigned argc;
    unsigned argv;
    unsigned i;

    for (i = 0; i < TF_SAVED; ++i)
        context[i] = 0;
    context[TF_HART] = hart;
    context[2] = slot_top(slot);
    context[TF_PC] = USER_BASE;
    if (build_arg_stack(slot, &sp, &argc, &argv, cwd_out) == 0) {
        context[2] = sp;
        context[TF_A0] = argc;
        context[TF_A1] = argv;
    }
}

/** @brief Allocate the first free descriptor at or above 3, or -1.
 *
 * @param slot Process slot index.
 * @return Free descriptor, or -1 when the table is full.
 */
static int fd_alloc(unsigned slot)
{
    unsigned fd;
    for (fd = 3; fd < MAX_FDS; ++fd) {
        if (fd_kind[slot][fd] == FD_FREE)
            return (int)fd;
    }
    return -1;
}

/** @brief Return true when an open mode allows reads.
 *
 * @param flags Open flags.
 * @return True when reads are allowed.
 */
static int fd_readable(unsigned flags)
{
    return (flags & 3u) != FS_O_WRONLY;
}

/** @brief Return true when an open mode allows writes.
 *
 * @param flags Open flags.
 * @return True when writes are allowed.
 */
static int fd_writable(unsigned flags)
{
    return (flags & 3u) != FS_O_RDONLY;
}

/** Implement SYS_WRITE for the calling slot.
 * Console writes are capped at MAX_CONSOLE_WRITE and may be dropped by
 * console_write() when the slot is not the owner. File writes are capped
 * at MAX_FILE_WRITE and honor O_APPEND.
 *
 * @param hart Hart id (0 or 1).
 * @param fd File descriptor.
 * @param addr User buffer address.
 * @param len Byte count.
 * @return Bytes accepted, or -1 on failure.
 */
static int sys_write(unsigned hart, unsigned fd, unsigned addr, unsigned len)
{
    unsigned slot = current_slot(hart);
    const char *src;
    int n;

    if (fd >= MAX_FDS || fd_kind[slot][fd] == FD_FREE || !fd_writable(fd_flags[slot][fd]))
        return -1;
    if (len == 0)
        return 0;
    if (fd_kind[slot][fd] == FD_CONSOLE) {
        if (len > MAX_CONSOLE_WRITE || !user_buffer(slot, addr, len, 0))
            return -1;
        src = user_alias(slot, addr);
        console_write(slot + 1, src, len);
        return (int)len;
    }
    if (len > MAX_FILE_WRITE || !user_buffer(slot, addr, len, 0))
        return -1;
    src = user_alias(slot, addr);
    if ((fd_flags[slot][fd] & FS_O_APPEND) != 0)
        fd_off[slot][fd] = (unsigned)fs_size((int)fd_obj[slot][fd]);
    n = fs_write((int)fd_obj[slot][fd], fd_off[slot][fd], src, len);
    if (n > 0)
        fd_off[slot][fd] += (unsigned)n;
    return n;
}

/** Implement SYS_READ for the calling slot.
 * Descriptor 0 drains whatever UART bytes are queued and returns
 * SYS_AGAIN when none are available. File reads return 0 at EOF.
 *
 * @param hart Hart id (0 or 1).
 * @param fd File descriptor.
 * @param addr User buffer address.
 * @param len Byte count.
 * @return Bytes read, 0 at EOF, SYS_AGAIN for empty console input, or -1 on failure.
 */
static int sys_read(unsigned hart, unsigned fd, unsigned addr, unsigned len)
{
    unsigned slot = current_slot(hart);
    int n;

    if (fd >= MAX_FDS || fd_kind[slot][fd] == FD_FREE || !fd_readable(fd_flags[slot][fd]))
        return -1;
    if (len == 0)
        return 0;
    if (!user_buffer(slot, addr, len, 1))
        return -1;
    if (fd_kind[slot][fd] == FD_CONSOLE) {
        unsigned i;
        char *dst = user_alias(slot, addr);
        if (fd != 0 || (console_image() && slot + 1u != console_owner))
            return -1;
        for (i = 0; i < len; ++i) {
            n = console_readchar();
            if (n < 0)
                break;
            dst[i] = (char)n;
        }
        return i == 0 ? SYS_AGAIN : (int)i;
    }
    n = fs_read((int)fd_obj[slot][fd], fd_off[slot][fd], user_alias(slot, addr), len);
    if (n > 0)
        fd_off[slot][fd] += (unsigned)n;
    return n;
}

/** Implement SYS_OPEN; returns an fd, not an inode.
 * Path resolution starts at the process working directory. O_CREAT and
 * O_TRUNC are applied by fs_open_path(); O_APPEND starts at EOF.
 *
 * @param hart Hart id (0 or 1).
 * @param path_va User path address.
 * @param flags O_* open flags.
 * @return Descriptor, or -1 on failure.
 */
static int sys_open(unsigned hart, unsigned path_va, unsigned flags)
{
    unsigned slot = current_slot(hart);
    char path[FS_MAX_PATH];
    int ino;
    int fd;

    if ((flags & ~0x1ffu) != 0)
        return -1;
    if (user_str(slot, path_va, path, FS_MAX_PATH) < 0)
        return -1;
    ino = fs_open_path((int)proc_cwd[slot], path, flags);
    if (ino < 0)
        return -1;
    fd = fd_alloc(slot);
    if (fd < 0)
        return -1;
    fd_kind[slot][fd] = FD_FILE;
    fd_obj[slot][fd] = (unsigned)ino;
    fd_flags[slot][fd] = flags;
    fd_off[slot][fd] = (flags & FS_O_APPEND) != 0 ? (unsigned)fs_size(ino) : 0;
    return fd;
}

/** @brief Implement SYS_CLOSE; only allocated descriptors can be closed.
 *
 * @param hart Hart id (0 or 1).
 * @param fd File descriptor.
 * @return 0 on success, or -1 on failure.
 */
static int sys_close(unsigned hart, unsigned fd)
{
    unsigned slot = current_slot(hart);

    if (fd >= MAX_FDS || fd_kind[slot][fd] == FD_FREE)
        return -1;
    fd_kind[slot][fd] = FD_FREE;
    return 0;
}

/** Implement SYS_SEEK for file descriptors.
 * Any nonnegative offset is accepted; a later read or write bounds it
 * against the file size.
 *
 * @param hart Hart id (0 or 1).
 * @param fd File descriptor.
 * @param offset Signed offset.
 * @param whence SEEK_SET, SEEK_CUR, or SEEK_END.
 * @return New offset, or -1 on failure.
 */
static int sys_seek(unsigned hart, unsigned fd, int offset, unsigned whence)
{
    unsigned slot = current_slot(hart);
    int base;
    int next;

    if (fd >= MAX_FDS || fd_kind[slot][fd] != FD_FILE)
        return -1;
    if (whence == SEEK_SET)
        base = 0;
    else if (whence == SEEK_CUR)
        base = (int)fd_off[slot][fd];
    else if (whence == SEEK_END)
        base = fs_size((int)fd_obj[slot][fd]);
    else
        return -1;
    next = base + offset;
    if (next < 0)
        return -1;
    fd_off[slot][fd] = (unsigned)next;
    return next;
}

/** Implement SYS_SBRK inside the slot's heap.
 * Returns the old break, or -1 without changing it when the new break
 * would leave the heap.
 *
 * @param hart Hart id (0 or 1).
 * @param increment Signed break adjustment.
 * @return Previous break, or -1 on failure.
 */
static int sys_sbrk(unsigned hart, int increment)
{
    unsigned slot = current_slot(hart);
    unsigned heap_base = slot_heap_base(slot);
    unsigned heap_end = heap_base + slot_heap_bytes(slot);
    unsigned old = proc_brk[slot];
    unsigned next = old + (unsigned)increment;

    if (increment > 0) {
        if (increment > (int)(heap_end - old))
            return -1;
    } else if (increment < 0) {
        if ((unsigned)(-increment) > old - heap_base)
            return -1;
    }
    if (next < heap_base || next > heap_end)
        return -1;
    proc_brk[slot] = next;
    return (int)old;
}

/** @brief Implement SYS_STAT: resolve a path and copy four words into user memory.
 *
 * @param hart Hart id (0 or 1).
 * @param path_va User path address.
 * @param info_va User destination for four words.
 * @return 0 on success, or -1 on failure.
 */
static int sys_stat_path(unsigned hart, unsigned path_va, unsigned info_va)
{
    unsigned slot = current_slot(hart);
    char path[FS_MAX_PATH];
    unsigned info[4];
    int ino;

    if (user_str(slot, path_va, path, FS_MAX_PATH) < 0)
        return -1;
    ino = fs_lookup_path((int)proc_cwd[slot], path);
    if (ino < 0)
        return -1;
    if (fs_stat(ino, info) != 0)
        return -1;
    return user_put_words(slot, info_va, info, 4);
}

/** @brief Implement SYS_FSTAT; console descriptors report FS_DEV with zero size.
 *
 * @param hart Hart id (0 or 1).
 * @param fd File descriptor.
 * @param info_va User destination for four words.
 * @return 0 on success, or -1 on failure.
 */
static int sys_fstat(unsigned hart, unsigned fd, unsigned info_va)
{
    unsigned slot = current_slot(hart);
    unsigned info[4];

    if (fd >= MAX_FDS || fd_kind[slot][fd] == FD_FREE)
        return -1;
    if (fd_kind[slot][fd] == FD_CONSOLE) {
        info[0] = FS_DEV;
        info[1] = 0;
        info[2] = 0;
        info[3] = 0;
    } else if (fs_stat((int)fd_obj[slot][fd], info) != 0)
        return -1;
    return user_put_words(slot, info_va, info, 4);
}

/** @brief Implement SYS_READDIR on a directory descriptor.
 * Returns the entry type, 0 after the last entry, or -1 for a bad fd or
 * user buffer. The name is copied without the directory prefix.
 *
 * @param hart Hart id (0 or 1).
 * @param fd Directory descriptor.
 * @param index Zero-based entry index.
 * @param name_va User name buffer.
 * @param cap Name buffer capacity.
 * @return Entry type, 0 at the end, or -1 on failure.
 */
static int sys_readdir(unsigned hart, unsigned fd, unsigned index,
                       unsigned name_va, unsigned cap)
{
    unsigned slot = current_slot(hart);
    char name[FS_MAX_NAME];
    int type;

    if (fd >= MAX_FDS || fd_kind[slot][fd] != FD_FILE || cap == 0)
        return -1;
    if (fs_type((int)fd_obj[slot][fd]) != FS_TYPE_DIR)
        return -1;
    type = fs_readdir((int)fd_obj[slot][fd], index, name, FS_MAX_NAME);
    if (type <= 0)
        return type < 0 ? -1 : 0;
    if (user_put_string(slot, name_va, cap, name) < 0)
        return -1;
    return type;
}

/** Implement SYS_UNLINK, SYS_MKDIR, SYS_RMDIR, and SYS_CHDIR.
 * Each operation resolves `path` against the caller's working directory;
 * chdir only commits after confirming that the target is a directory.
 *
 * @param hart Hart id (0 or 1).
 * @param path_va User path address.
 * @param op SYS_UNLINK, SYS_MKDIR, SYS_RMDIR, or SYS_CHDIR.
 * @return 0 on success, or -1 on failure.
 */
static int sys_path(unsigned hart, unsigned path_va, unsigned op)
{
    unsigned slot = current_slot(hart);
    char path[FS_MAX_PATH];
    int result;

    if (user_str(slot, path_va, path, FS_MAX_PATH) < 0)
        return -1;
    if (op == SYS_UNLINK)
        result = fs_unlink_path((int)proc_cwd[slot], path);
    else if (op == SYS_MKDIR)
        result = fs_create_path((int)proc_cwd[slot], path, FS_TYPE_DIR, 0, 0);
    else if (op == SYS_RMDIR)
        result = fs_rmdir_path((int)proc_cwd[slot], path);
    else if (op == SYS_CHDIR) {
        result = fs_lookup_path((int)proc_cwd[slot], path);
        if (result >= 0 && fs_type(result) != FS_TYPE_DIR)
            result = FS_ENOTDIR;
        if (result >= 0)
            proc_cwd[slot] = (unsigned)result;
    } else
        result = FS_EINVAL;
    return result < 0 ? -1 : 0;
}

/** @brief Implement a file move with both paths relative to the working directory.
 *
 * @param hart Hart id (0 or 1).
 * @param from_va User source path.
 * @param to_va User destination path.
 * @param replace Nonzero to replace an existing regular file.
 * @return 0 on success, or -1 on failure.
 */
static int sys_rename(unsigned hart, unsigned from_va, unsigned to_va, int replace)
{
    unsigned slot = current_slot(hart);
    char from[FS_MAX_PATH];
    char to[FS_MAX_PATH];
    int result;

    if (user_str(slot, from_va, from, FS_MAX_PATH) < 0)
        return -1;
    if (user_str(slot, to_va, to, FS_MAX_PATH) < 0)
        return -1;
    if (replace)
        result = fs_replace_path((int)proc_cwd[slot], from, to);
    else
        result = fs_rename_path((int)proc_cwd[slot], from, to);
    return result < 0 ? -1 : 0;
}

/** @brief Implement SYS_GETCWD; `cap` includes the terminating NUL.
 *
 * @param hart Hart id (0 or 1).
 * @param buf_va User destination buffer.
 * @param cap Buffer capacity including the NUL.
 * @return 0 on success, or -1 on failure.
 */
static int sys_getcwd(unsigned hart, unsigned buf_va, unsigned cap)
{
    unsigned slot = current_slot(hart);
    char path[FS_MAX_PATH];

    if (fs_cwd_path((int)proc_cwd[slot], path, FS_MAX_PATH) != 0)
        return -1;
    return user_put_string(slot, buf_va, cap, path);
}

/** @brief Implement SYS_FSINFO: total/free blocks, then total/free inodes.
 *
 * @param hart Hart id (0 or 1).
 * @param info_va User destination for four words.
 * @return 0 on success, or -1 on failure.
 */
static int sys_fsinfo(unsigned hart, unsigned info_va)
{
    unsigned slot = current_slot(hart);
    unsigned info[4];

    info[0] = fs_total_blocks();
    info[1] = fs_free_blocks();
    info[2] = fs_total_inodes();
    info[3] = fs_free_inodes();
    return user_put_words(slot, info_va, info, 4);
}

/** Retire a fixed-image program or the shell.
 * A nonzero status reports `0x2ss` and halts. Hart 0 waits for hart 1 (or
 * the console jobs), lets queued UART bytes drain, then writes `TOHOST=1`
 * so the testbench can end the run.
 *
 * @param hart Hart id (0 or 1).
 * @param status Program exit status.
 */
static void finish(unsigned hart, unsigned status)
{
    unsigned start;

    if (status != 0) {
        TOHOST = 0x200u | (hart << 8) | (status & 0xffu);
        for (;;) {}
    }
    completed[hart] = 1u;
    if (hart == 0) {
        if (console_image()) {
            while (runnable(JOB_WORKER, 1) || runnable(JOB_COUNTDOWN, 1)) {}
        } else {
            while (completed[1] == 0) {}
        }
        /* TX-ready means space, not empty. Let up to 17 queued bytes drain
           at the board's 115200 baud, even in the 96 MHz testbench. */
        start = MTIME_LOW;
        while (MTIME_LOW - start < 150000u) {}
        TOHOST = 1;
    }
    for (;;) {}
}

/** Submit one of the two fixed console jobs.
 * The job's state is published before returning so either hart can pick
 * it up. Returns 0, JOB_BUSY, or -1.
 *
 * @param id Job id (JOB_WORKER or JOB_COUNTDOWN).
 * @param hart Target hart (0 or 1).
 * @param cwd Working directory inherited from the submitting shell.
 * @return 0 when submitted, JOB_BUSY, or -1.
 */
static int submit_job(unsigned id, unsigned hart, unsigned cwd)
{
    const char *path = id == JOB_WORKER ? "/bin/worker" : "/bin/countdown";
    int ino;

    if (!valid_job(id) || hart > 1)
        return -1;
    if (job_active(id))
        return JOB_BUSY;
    ino = fs_lookup_path(0, path);
    if (ino < 0)
        return -1;
    if (stage_launch(id, id, cwd, path, 0) != 0)
        return -1;
    proc_ino[id] = (unsigned)ino;
    saved[id] = 0;
    job_state[id] = JOB_ACTIVE + hart;
    return 0;
}

/** Implement SYS_KILL for job slots (PIDs 2 and 3).
 * Wait for hart 1 to discard any live context before the shell can reuse
 * its slot. A local job is already paused because the shell is running.
 *
 * @param pid Process id (2 or 3).
 * @return 0 on success, or -1 for an invalid pid.
 */
static int sys_kill(unsigned pid)
{
    unsigned slot;

    if (pid < 2u || pid > MAX_PROCS)
        return -1;
    slot = pid - 1u;
    if (job_state[slot] == JOB_ACTIVE + 1u) {
        kill_pending[slot] = 1;
        while (kill_pending[slot]) {}
    } else {
        retire_job(slot, JOB_IDLE);
    }
    return 0;
}

/** @brief Implement SYS_FG: hand the console to an active job slot.
 *
 * @param hart Hart id (0 or 1).
 * @param slot Job slot index.
 * @return 0 on success, or -1 when the slot is not active.
 */
static int sys_fg(unsigned hart, unsigned slot)
{
    (void)hart;
    if (slot < 1u || slot >= MAX_PROCS)
        return -1;
    if (!job_active(slot))
        return -1;
    console_owner = slot + 1u;
    return 0;
}

/** Copy the shell's packet path before replacing the running kernel. */
static int sys_install(unsigned path_va, unsigned persistent)
{
    char path[FS_MAX_PATH];

    if (persistent > 1u || job_active(JOB_WORKER) || job_active(JOB_COUNTDOWN) ||
        user_str(0, path_va, path, FS_MAX_PATH) < 0)
        return INSTALL_EARGUMENT;
    return install_kernel(proc_cwd[0], path, (int)persistent);
}

/** Implement SYS_SPAWN/SYS_SPAWNV/SYS_SPAWNFG by assigning `path` to an
 * inactive job slot. Argument text is staged before the job becomes runnable.
 * For a foreground launch, console ownership is granted before the state is
 * published so no window exists where the child runs without the console.
 * The shell supplies the resolved path. Returns the slot, JOB_BUSY, or -1.
 *
 * @param hart Target hart (0 or 1).
 * @param src_slot Calling process slot that owns path and argv.
 * @param path Executable path resolved from the caller's working directory.
 * @param argv_va User argv vector, or 0 for `argv[0] = path`.
 * @param foreground Nonzero to hand the console to the slot atomically.
 * @return Slot number, JOB_BUSY, or -1.
 */
static int spawn_job(unsigned hart, unsigned src_slot, const char *path,
                     unsigned argv_va, int foreground)
{
    unsigned cwd = proc_cwd[src_slot];
    int ino = fs_lookup_path((int)cwd, path);
    unsigned slot;

    if (ino < 0 || fs_type(ino) != FS_TYPE_FILE)
        return -1;
    for (slot = 1; slot < MAX_PROCS; ++slot) {
        if (job_active(slot))
            continue;
        if (stage_launch(slot, src_slot, cwd, path, argv_va) != 0)
            return -1;
        proc_ino[slot] = (unsigned)ino;
        saved[slot] = 0;
        if (foreground)
            console_owner = slot + 1u;
        job_state[slot] = JOB_ACTIVE + hart;
        return (int)slot;
    }
    return JOB_BUSY;
}

/** @brief Replace the calling program with the executable at `path`.
 * Files, descriptors, and the working directory survive; registers, heap,
 * and the stack are reset. On failure the original program resumes with
 * `a0 = -1`.
 *
 * @param hart Hart id (0 or 1).
 * @param slot Calling process slot.
 * @param path Executable path.
 * @param argv_va User argv vector, or 0 for `argv[0] = path`.
 * @param frame Trap frame to replace.
 */
static void exec_self(unsigned hart, unsigned slot, const char *path,
                      unsigned argv_va, unsigned *frame)
{
    int ino = fs_lookup_path((int)proc_cwd[slot], path);
    unsigned *context;

    if (ino < 0 || fs_type(ino) != FS_TYPE_FILE ||
        stage_launch(slot, slot, proc_cwd[slot], path, argv_va) != 0) {
        frame[TF_A0] = (unsigned)-1;
        return;
    }
    if (load_program(slot, ino) != 0) {
        frame[TF_A0] = (unsigned)-1;
        return;
    }
    proc_ino[slot] = (unsigned)ino;
    context = contexts + slot * TF_SAVED;
    init_context(slot, context, hart, 0);
    switch_space(slot);
    arm_tick(hart);
    resume_worker((unsigned)(frame + TF_WORDS), context);
}

/** Rotate to another runnable slot when one exists.
 * The outgoing slot's register frame is copied into `contexts` so a later
 * worker_loop() pass can resume it. When the same slot remains selected,
 * its frame returns unchanged and no context is saved.
 *
 * @param frame Trap frame of the current slot.
 */
static void reschedule(unsigned *frame)
{
    unsigned i;
    unsigned hart = frame[TF_HART];
    unsigned slot = current[hart];
    unsigned *context;

    if (hart == 1 && reap_worker_kills(slot))
        restart_worker((unsigned)(frame + TF_WORDS), hart);
    if (next_slot(hart) != slot) {
        context = contexts + slot * TF_SAVED;
        for (i = 0; i < TF_SAVED; ++i)
            context[i] = frame[i];
        saved[slot] = 1;
        restart_worker((unsigned)(frame + TF_WORDS), hart);
    }
    arm_tick(hart);
}

/** Dispatch a supervisor trap from the assembly vector.
 * A user `ecall` advances the saved PC and normally writes its result to
 * saved `a0`. Scheduling can replace the frame before return. Faults in
 * job slots retire the job; an unhandled supervisor fault halts.
 *
 * @param frame Saved trap frame.
 * @param cause `scause` value.
 * @param from_supervisor Nonzero when the trap came from S mode.
 */
void supervisor_trap(unsigned *frame, unsigned cause, unsigned from_supervisor)
{
    unsigned hart = frame[TF_HART];
    unsigned syscall = frame[TF_A7];
    unsigned slot = current_slot(hart);

    if (cause == 8u)
        frame[TF_PC] += 4;
    if (from_supervisor == 0 && console_image()) {
        if (cause == TICK_CAUSE) {
            clear_tick();
            reschedule(frame);
            return;
        }
        if (slot != 0 && (cause != 8u || syscall == SYS_EXIT)) {
            if (cause != 8u) {
                /* A faulting job is recoverable: report it, then retire it. */
                crash_fatal(hart, frame, cause, read_stval(), 1);
            }
            retire_job(slot, cause != 8u ? JOB_FAULT | (cause & 0xffu)
                                         : JOB_DONE | (frame[TF_A0] & 0xffu));
            restart_worker((unsigned)(frame + TF_WORDS), hart);
        }
    }
    if (from_supervisor != 0 || cause != 8u) {
        crash_fatal(hart, frame, cause, read_stval(), from_supervisor == 0);
        TOHOST = 0x400u | (hart << 8) | (cause & 0xffu);
        for (;;) {}
    }
    if (syscall == SYS_WRITE)
        frame[TF_A0] = (unsigned)sys_write(hart, frame[TF_A0], frame[TF_A1], frame[TF_A2]);
    else if (syscall == SYS_READ)
        frame[TF_A0] = (unsigned)sys_read(hart, frame[TF_A0], frame[TF_A1], frame[TF_A2]);
    else if (syscall == SYS_OPEN)
        frame[TF_A0] = (unsigned)sys_open(hart, frame[TF_A0], frame[TF_A1]);
    else if (syscall == SYS_CLOSE)
        frame[TF_A0] = (unsigned)sys_close(hart, frame[TF_A0]);
    else if (syscall == SYS_SEEK)
        frame[TF_A0] = (unsigned)sys_seek(hart, frame[TF_A0], (int)frame[TF_A1], frame[TF_A2]);
    else if (syscall == SYS_STAT)
        frame[TF_A0] = (unsigned)sys_stat_path(hart, frame[TF_A0], frame[TF_A1]);
    else if (syscall == SYS_FSTAT)
        frame[TF_A0] = (unsigned)sys_fstat(hart, frame[TF_A0], frame[TF_A1]);
    else if (syscall == SYS_UNLINK || syscall == SYS_MKDIR ||
             syscall == SYS_RMDIR || syscall == SYS_CHDIR)
        frame[TF_A0] = (unsigned)sys_path(hart, frame[TF_A0], syscall);
    else if (syscall == SYS_RENAME || syscall == SYS_REPLACE_FILE)
        frame[TF_A0] = (unsigned)sys_rename(hart, frame[TF_A0], frame[TF_A1],
                                           syscall == SYS_REPLACE_FILE);
    else if (syscall == SYS_READDIR)
        frame[TF_A0] = (unsigned)sys_readdir(hart, frame[TF_A0], frame[TF_A1],
                                             frame[TF_A2], frame[TF_A3]);
    else if (syscall == SYS_FSINFO)
        frame[TF_A0] = (unsigned)sys_fsinfo(hart, frame[TF_A0]);
    else if (syscall == SYS_GETCWD)
        frame[TF_A0] = (unsigned)sys_getcwd(hart, frame[TF_A0], frame[TF_A1]);
    else if (syscall == SYS_GETPID)
        frame[TF_A0] = slot + 1u;
    else if (syscall == SYS_GETPPID)
        frame[TF_A0] = 0;
    else if (syscall == SYS_EXIT) {
        /* Keep the shell schedulable while a local job drains. Retry the
           ecall after the next slice without losing its exit status. */
        if (console_image() && next_slot(0) != 0) {
            frame[TF_PC] -= 4;
            reschedule(frame);
            return;
        }
        finish(hart, frame[TF_A0]);
    } else if (syscall == SYS_GETHART)
        frame[TF_A0] = hart;
    else if (syscall == SYS_YIELD) {
        frame[TF_A0] = 0;
        if (console_image())
            reschedule(frame);
    } else if (syscall == SYS_READCHAR && hart == 0 &&
               (!console_image() || slot + 1u == console_owner))
        frame[TF_A0] = (unsigned)console_readchar();
    else if (hart == 0 && current[0] == 0 && syscall == SYS_RUN_JOB && console_image())
        frame[TF_A0] = (unsigned)submit_job(frame[TF_A0], frame[TF_A1],
                                            proc_cwd[slot]);
    else if (hart == 0 && current[0] == 0 && syscall == SYS_SPAWN && console_image()) {
        char path[FS_MAX_PATH];
        if (user_str(slot, frame[TF_A0], path, FS_MAX_PATH) < 0)
            frame[TF_A0] = (unsigned)-1;
        else if (frame[TF_A1] > 1)
            frame[TF_A0] = (unsigned)-1;
        else
            frame[TF_A0] = (unsigned)spawn_job(frame[TF_A1], slot, path, 0, 0);
    } else if (hart == 0 && current[0] == 0 && syscall == SYS_SPAWNV && console_image()) {
        char path[FS_MAX_PATH];
        if (user_str(slot, frame[TF_A0], path, FS_MAX_PATH) < 0)
            frame[TF_A0] = (unsigned)-1;
        else if (frame[TF_A1] > 1)
            frame[TF_A0] = (unsigned)-1;
        else
            frame[TF_A0] = (unsigned)spawn_job(frame[TF_A1], slot, path,
                                               frame[TF_A2], 0);
    } else if (hart == 0 && current[0] == 0 && syscall == SYS_SPAWNFG && console_image()) {
        char path[FS_MAX_PATH];
        if (user_str(slot, frame[TF_A0], path, FS_MAX_PATH) < 0)
            frame[TF_A0] = (unsigned)-1;
        else if (frame[TF_A1] > 1)
            frame[TF_A0] = (unsigned)-1;
        else
            frame[TF_A0] = (unsigned)spawn_job(frame[TF_A1], slot, path,
                                               frame[TF_A2], 1);
    } else if (syscall == SYS_EXEC && console_image()) {
        char path[FS_MAX_PATH];
        if (user_str(slot, frame[TF_A0], path, FS_MAX_PATH) < 0)
            frame[TF_A0] = (unsigned)-1;
        else
            exec_self(hart, slot, path, 0, frame);
    } else if (syscall == SYS_EXECV && console_image()) {
        char path[FS_MAX_PATH];
        if (user_str(slot, frame[TF_A0], path, FS_MAX_PATH) < 0)
            frame[TF_A0] = (unsigned)-1;
        else
            exec_self(hart, slot, path, frame[TF_A1], frame);
    } else if (syscall == SYS_SLEEP) {
        frame[TF_A0] = 0;
        if (frame[TF_A1] != 0 && console_image()) {
            sleep_start[slot] = MTIME_LOW;
            sleep_ticks[slot] = frame[TF_A1];
            reschedule(frame);
        }
    } else if (syscall == SYS_UPTIME)
        frame[TF_A0] = MTIME_LOW;
    else if (syscall == SYS_SBRK)
        frame[TF_A0] = (unsigned)sys_sbrk(hart, (int)frame[TF_A0]);
    else if (syscall == SYS_FG && console_image() && hart == 0 && current[0] == 0)
        frame[TF_A0] = (unsigned)sys_fg(hart, frame[TF_A0]);
    else if (syscall == SYS_KILL && console_image() && hart == 0 && current[0] == 0)
        frame[TF_A0] = (unsigned)sys_kill(frame[TF_A0]);
    else if (syscall == SYS_INSTALL && console_image() && hart == 0 && current[0] == 0)
        frame[TF_A0] = (unsigned)sys_install(frame[TF_A0], frame[TF_A1]);
    else if (hart == 0 && current[0] == 0 && syscall == SYS_JOB_STATUS && console_image() && valid_job(frame[TF_A0]))
        frame[TF_A0] = job_state[frame[TF_A0]];
    else
        frame[TF_A0] = (unsigned)-1;
}

/** @} */
