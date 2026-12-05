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
 *   - scalar objects and fixed arrays at file and block scope, with
 *     integer constant initializers for scalar globals;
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
 * multi-dimensional arrays, switch, goto, floating point, 64-bit integers,
 * variadic functions, and macro expansion.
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
