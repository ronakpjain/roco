#ifndef NATIVE_CC_H
#define NATIVE_CC_H

/** @file
 * @brief Freestanding C front end for the guest-native compiler.
 * @ingroup native_compiler
 *
 * `native_cc.c` parses a deliberately small C subset and drives the RV32
 * stack-machine emitter in `native_emit.h`.  It owns no file I/O and no
 * output policy: the driver calls nc_compile(), then nc_finish() and
 * nc_publish() on success.
 *
 * Supported source:
 *   - RV32 char, short, int, long, and pointer types;
 *   - scalar objects and one- or two-dimensional fixed arrays at file and
 *     block scope, with integer, string, or string-pointer initializers for
 *     file-scope objects;
 *   - `extern` file-scope object declarations resolved against a symbol
 *     table in kernel mode;
 *   - function definitions and prototypes with up to eight parameters;
 *   - local declarations with comma-separated declarators and initializers;
 *   - return, if/else, while, do/while, for, break, continue, blocks, expression
 *     statements;
 *   - assignment, compound assignment, pointer arithmetic, and subscripts;
 *   - + - * / % << >> & | ^ ~ !, comparisons, && ||, ?:, calls,
 *     pre/post ++ and --, parentheses, character literals, integer
 *     literals, and string literals;
 *   - `#...` preprocessor lines are skipped, so a source file may carry
 *     includes that the driver has already resolved or that only declare
 *     external builtins.
 *
 * The bootstrap subset excludes structs, unions, enums, function pointers,
 * arrays with more than two dimensions, switch, goto, floating point,
 * 64-bit integers, variadic functions, and macro expansion.
 *
 * Integration assumptions (see native_emit.h):
 *   - NC_OP_FUNC_BEGIN reserves NC_CC_FRAME_BYTES for locals;
 *     the evaluation stack grows below the frame and preserves live operands
 *     across calls;
 *   - local slot i uses byte offset 4*i with native_emit.c's local_addr
 *     convention (s0 - NC_LOCAL_SAVE_BYTES - offset);
 *   - call arguments are pushed left to right and the emitter's
 *     NC_OP_CALL assigns the first argument to a0;
 *   - NC_OP_JMP/JZ/JNZ emit their branch as the last word, so the patch
 *     site is nc_position() - 1 after the emit;
 *   - builtins provide console output and the filesystem and heap syscalls
 *     required by the compiler runtime.
 */

/** @brief Upper bound on distinct function symbols in one source file. */
#define NC_CC_MAX_FUNCS 384
/** @brief Upper bound on local/parameter slots in one function. */
#define NC_CC_MAX_LOCALS 64
/** @brief Upper bound on parameters in one function (roco ABI). */
#define NC_CC_MAX_PARAMS 8
/** @brief Fixed stack-frame local area reserved by every function. */
#define NC_CC_FRAME_BYTES 256
/** @brief Longest decoded string literal, including its NUL. */
#define NC_CC_STRING_MAX 256
/** @brief Kernel entry slots passed to nc_set_kernel_entry(). */
#define NC_CC_KERNEL_INIT 0      ///< kernel_init
#define NC_CC_KERNEL_SUPERVISOR 1 ///< supervisor_main
#define NC_CC_KERNEL_TRAP 2      ///< supervisor_trap
#define NC_CC_KERNEL_FATAL 3     ///< machine_fatal
#define NC_CC_KERNEL_WORKER 4    ///< worker_loop
/** @brief Number of kernel entry slots. */
#define NC_CC_KERNEL_ENTRIES 5

/** @brief Compile one C translation unit and drive the native emitter.
 * @ingroup native_compiler
 *
 * `source` is caller-owned and bounded by `length`; it does not need to be
 * NUL-terminated.  The function calls nc_begin() when the emitter is still
 * empty, parses the source, and emits a complete program.  It does not
 * call nc_finish() or nc_publish().
 *
 * @param source Source bytes.
 * @param length Source length in bytes.
 * @return 0 on success, -1 on a parse or emission error.
 */
int nc_compile(const char *source, int length);

/** @brief Compile the supervisor kernel against a template symbol table.
 * @ingroup native_compiler
 *
 * The driver must have initialized the emitter with NC_LAYOUT_KERNEL before
 * calling.  The frontend emits only kernel text and data; it never starts a
 * program layout, requires no `main`, and does not resolve undefined names to
 * user syscall builtins.  `symbols` is NUL-terminated text holding one
 * `name 8hexadecimaldigits\n` record per assembly or data symbol in the
 * platform template.  Defined functions named kernel_init, supervisor_main,
 * supervisor_trap, machine_fatal, and worker_loop are published with
 * nc_set_kernel_entry(); unresolved declared functions are patched to their
 * absolute template address with nc_patch_kernel_call().  File-scope
 * `extern` objects are addressed through the same table and allocate no data.
 *
 * @param source Source bytes.
 * @param length Source length in bytes.
 * @param symbols Template symbol records, or 0 when none are required.
 * @return 0 on success, -1 on a parse or emission error.
 */
int nc_compile_kernel(const char *source, int length, const char *symbols);

/** @brief Whether the most recent nc_compile() failed.
 * @ingroup native_compiler
 * @return 1 after a failed compile, else 0.
 */
int nc_compile_error(void);

/** @brief Byte offset of the most recent front-end error.
 * @ingroup native_compiler
 * @return Offset into the source passed to nc_compile(), or 0.
 */
int nc_compile_error_offset(void);

/** @brief Human-readable text for the most recent front-end error.
 * @ingroup native_compiler
 * @return Static message, never a null pointer.
 */
const char *nc_compile_error_message(void);

#endif
