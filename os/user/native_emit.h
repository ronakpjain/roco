#ifndef NATIVE_EMIT_H
#define NATIVE_EMIT_H

/** @file
 * @brief RV32 code emitter and image writer for the guest C compiler.
 * @ingroup native_compiler
 *
 * native_emit.h is the frontend/backend contract.  native_cc.c parses C and
 * drives this stack-machine emitter; cc.c owns file I/O and publishing.
 *
 * Frontend contract:
 *
 *   int nc_compile(const char *source, int length);
 *       Implemented by native_cc.c.  Parse the NUL-terminated (but length
 *       bounded) source and emit a complete program.  Call nc_begin() once
 *       before the first emission if the driver has not already done so.
 *       Return 0 on success, nonzero on a parse/codegen error.  Do not
 *       publish or rename the output; the driver calls nc_finish() and
 *       nc_publish(path) after a zero return.
 *
 *   Driver order:
 *       nc_begin();
 *       if (nc_compile(src, len) != 0) { nc_abort(); return 1; }
 *       if (nc_finish() != 0)         { nc_abort(); return 1; }
 *       if (nc_publish(output) != 0)  { nc_abort(); return 1; }
 *
 *   nc_emit(op, operand) returns 0 on success and -1 on error.  The error
 *   text is available from nc_error().
 *
 * Program shape: nc_begin() emits a four-word startup stub at word 0:
 *
 *       jal ra, main              (patched by nc_set_main/nc_patch(0, m))
 *       addi a7, zero, 3          (SYS_EXIT)
 *       ecall
 *       jal zero, 0               (halt if exit ever returned)
 *
 * followed by the builtin functions.  User code starts at nc_position().
 * The frontend must call nc_set_main(main_word) when it places main, or
 * patch word 0 with nc_patch(0, main_word).  The kernel seeds a0 = argc and
 * a1 = argv before entering the image; the startup stub leaves both intact
 * while calling main, so `int main(int argc, char **argv)` works.
 *
 * Calling convention (standard RV32 ILP32):
 *   a0-a7 arguments and return value, ra link, sp 16-byte aligned.
 *   The emitter uses s0 as the frame pointer.  Expression pushes move
 *   architectural sp by 16 bytes per value, so sp remains 16-byte aligned
 *   at every call and a callee frame (allocated below sp) can never
 *   overwrite live caller temporaries (which sit at or above sp).
 *   s1 is saved/restored for ABI compatibility but is not used for
 *   evaluation.  t0-t2 are scratch.  Callers may keep values on the
 *   expression stack across a call.
 *
 * Stack machine:
 *   NC_OP_IMM and NC_OP_LEA_* push a value.
 *   Binary ops pop rhs then lhs and push the result.
 *   Unary loads/casts/negation transform the top value.
 *   Stores consume (address, value), with value on top.
 *   NC_OP_CALL operand = argument count; it pops that many values into
 *   a0..a(argc-1), then calls a target patched later with nc_patch().
 *   NC_OP_JZ/JNZ pop one condition.  Every stack slot is 16 bytes.
 *
 * Frames: NC_OP_FUNC_BEGIN operand is the number of local bytes.  The
 * emitter adds the 16-byte save area (ra, s0, s1 plus padding) and aligns
 * the whole frame to 16 bytes.  Local byte offset N is a positive operand
 * addressing (s0 - 16 - N); a word variable at local slot i therefore uses
 * NC_LOCAL_OFFSET(i) = 4 * i.  Parameters are still in a0..a7 after the
 * prologue: emit NC_OP_LOAD_ARG i followed by NC_OP_STORE_LOCAL.
 */

/* Target layout, matching the kernel loader and user memory map. */
#define NC_BASE 0x00400000      ///< Linked text base and entry address.
#define NC_DATA_BASE 0x00408000 ///< Start of the writable data window.
#define NC_TEXT_MAX_WORDS 8192  ///< 32 KiB read/execute window.
#define NC_DATA_MAX_BYTES 8192  ///< 8 KiB writable data window.
#define NC_MAX_ARGS 8           ///< ABI argument registers a0 through a7.
#define NC_LOCAL_SAVE_BYTES 16  ///< ra, s0, s1, and pad above the locals.
#define NC_LOCAL_OFFSET(i) (4 * (i)) ///< Positive local-word operand for slot i.

/* Return codes. */
#define NC_OK 0       ///< Operation succeeded.
#define NC_ERR (-1)   ///< Operation failed; see nc_error().

/* Builtin function ids.  nc_builtin(id) returns the text word index of
 * the generated function, suitable as an nc_call() target. */
#define NC_BUILTIN_WRITE 1   ///< int write(int fd, const void *buf, int n)
#define NC_BUILTIN_EXIT 2    ///< void exit(int status)
#define NC_BUILTIN_PUTCHAR 3 ///< int putchar(int c); returns 1 or -1
#define NC_BUILTIN_PUTS 4    ///< int puts(const char *s); writes s then LF

/* Emitter operations.  Values are stable and part of the frontend ABI. */
#define NC_OP_NOP 0          ///< No operation.
#define NC_OP_IMM 1          ///< Push immediate operand.
#define NC_OP_PUSH 2         ///< Push a0.
#define NC_OP_POP 3          ///< Pop the top into a0.
#define NC_OP_DUP 4          ///< Duplicate the top.
#define NC_OP_SWAP 5         ///< Swap the top two values.
#define NC_OP_DROP 6         ///< Discard the top value.
#define NC_OP_LOAD8 7        ///< Top = *(unsigned char *)top.
#define NC_OP_LOAD8S 8       ///< Top = *(signed char *)top.
#define NC_OP_LOAD16 9       ///< Top = *(unsigned short *)top.
#define NC_OP_LOAD16S 10     ///< Top = *(short *)top.
#define NC_OP_LOAD32 11      ///< Top = *(int *)top.
#define NC_OP_STORE8 12      ///< Pop value, pop address, store byte.
#define NC_OP_STORE16 13     ///< Pop value, pop address, store halfword.
#define NC_OP_STORE32 14     ///< Pop value, pop address, store word.
#define NC_OP_LEA_LOCAL 15   ///< Push &local_byte[operand].
#define NC_OP_LOAD_LOCAL 16  ///< Push local word at byte offset operand.
#define NC_OP_STORE_LOCAL 17 ///< Pop value into local word at offset operand.
#define NC_OP_LEA_DATA 18    ///< Push NC_DATA_BASE + operand.
#define NC_OP_LOAD_ARG 19    ///< Push a(operand), 0..7; function entry only.

#define NC_OP_ADD 20         ///< Pop rhs and lhs, push lhs + rhs.
#define NC_OP_SUB 21         ///< Pop rhs and lhs, push lhs - rhs.
#define NC_OP_MUL 22         ///< Pop rhs and lhs, push lhs * rhs.
#define NC_OP_DIV 23         ///< Signed division.
#define NC_OP_DIVU 24        ///< Unsigned division.
#define NC_OP_REM 25         ///< Signed remainder.
#define NC_OP_REMU 26        ///< Unsigned remainder.
#define NC_OP_AND 27         ///< Bitwise AND.
#define NC_OP_OR 28          ///< Bitwise OR.
#define NC_OP_XOR 29         ///< Bitwise XOR.
#define NC_OP_SLL 30         ///< Shift left logical.
#define NC_OP_SRL 31         ///< Shift right logical.
#define NC_OP_SRA 32         ///< Shift right arithmetic.
#define NC_OP_NEG 33         ///< Negate the top value.
#define NC_OP_NOT 34         ///< Bitwise complement the top value.
#define NC_OP_LNOT 35        ///< Logical not: top becomes 0 or 1.
#define NC_OP_EQ 36          ///< Equal comparison.
#define NC_OP_NE 37          ///< Not-equal comparison.
#define NC_OP_LT 38          ///< Signed less-than.
#define NC_OP_LE 39          ///< Signed less-or-equal.
#define NC_OP_GT 40          ///< Signed greater-than.
#define NC_OP_GE 41          ///< Signed greater-or-equal.
#define NC_OP_LTU 42         ///< Unsigned less-than.
#define NC_OP_LEU 43         ///< Unsigned less-or-equal.
#define NC_OP_GTU 44         ///< Unsigned greater-than.
#define NC_OP_GEU 45         ///< Unsigned greater-or-equal.
#define NC_OP_SEXT8 46       ///< Sign-extend the low byte.
#define NC_OP_SEXT16 47      ///< Sign-extend the low halfword.
#define NC_OP_ZEXT8 48       ///< Zero-extend the low byte.
#define NC_OP_ZEXT16 49      ///< Zero-extend the low halfword.

#define NC_OP_JMP 50         ///< Operand = target word, or -1 to patch.
#define NC_OP_JZ 51          ///< Pop; jump when zero.
#define NC_OP_JNZ 52         ///< Pop; jump when nonzero.
#define NC_OP_CALL 53        ///< Operand = argument count; target patched.
                                     /* Patch nc_call()'s return value, or
                                        nc_patch(nc_position_before) which
                                        scans the argument-pop sequence. */
#define NC_OP_RET 54         ///< Pop return value, epilogue, ret.
#define NC_OP_RET_VOID 55    ///< a0 = 0, epilogue, ret.
#define NC_OP_FUNC_BEGIN 56  ///< Operand = local bytes; prologue.

#define NC_OP_DATA_BYTE 100  ///< Append low byte of operand.
#define NC_OP_DATA_HALF 101  ///< Append low halfword of operand.
#define NC_OP_DATA_WORD 102  ///< Append operand as one word.
#define NC_OP_DATA_ZERO 103  ///< Append operand zero bytes.
#define NC_OP_DATA_ALIGN 104 ///< Pad data to operand-byte alignment.

/** @brief Reset the emitter and emit the startup stub plus builtins.
 *
 * Calling it again resets everything, including any emitted text.
 *
 * @return NC_OK on success, or NC_ERR when a private temp directory
 * cannot be created.
 */
int nc_begin(void);

/** @brief Emit one stack-machine or data operation.
 *
 * @param op NC_OP_* operation code.
 * @param operand Operation-specific immediate, offset, or count.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_emit(int op, int operand);

/** @brief Return the current text insertion position.
 *
 * @return Number of text words emitted so far.
 */
int nc_position(void);

/** @brief Patch a branch or jal to an absolute text word target.
 *
 * @param at Word index of the branch or jal instruction.
 * @param target Destination word index.
 */
void nc_patch(int at, int target);

/** @brief Record main and patch the startup jal at word zero.
 *
 * @param target Word index of main.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_set_main(int target);

/** @brief Write the padded header plus text and data scratch streams.
 *
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_finish(void);

/** @brief Replace the output path with the finished image.
 *
 * The previous file is removed only after compilation succeeded.
 *
 * @param path Destination filesystem path.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_publish(const char *path);

/** @brief Discard temporary files and reset state after a failed compile. */
void nc_abort(void);

/** @brief Return the last emitter error text.
 *
 * @return Never-null diagnostic string.
 */
const char *nc_error(void);

/** @brief Return the text word index of a generated builtin.
 *
 * @param id NC_BUILTIN_* identifier.
 * @return Word index, or -1 for an unknown id.
 */
int nc_builtin(int id);

/** @brief Return the emitted text word count.
 *
 * @return Number of text words emitted so far.
 */
int nc_text_words(void);

/** @brief Return the emitted data byte count.
 *
 * @return Number of data bytes emitted so far.
 */
int nc_data_size(void);

/** @brief Emit a call and optionally patch its target immediately.
 *
 * @param target Destination word index, or -1 to patch later.
 * @param argc Number of arguments already pushed, 0 through 8.
 * @return Call-site word index, or -1 on error.
 */
int nc_call(int target, int argc);

/** @brief Emit an unconditional jump.
 *
 * @param target Destination word index, or -1 to patch later.
 * @return Jump-site word index, or -1 on error.
 */
int nc_jump(int target);

/** @brief Emit a conditional branch on the popped top of stack.
 *
 * @param op NC_OP_JZ or NC_OP_JNZ.
 * @param target Destination word index, or -1 to patch later.
 * @return Branch-site word index, or -1 on error.
 */
int nc_branch(int op, int target);

/** @brief Append a NUL-terminated string to the data stream.
 *
 * @param string Source string.
 * @return Starting data offset, or -1 on overflow.
 */
int nc_data_string(const char *string);

/** @brief Append raw bytes to the data stream.
 *
 * @param pointer Source bytes.
 * @param length Byte count.
 * @return Starting data offset, or -1 on overflow.
 */
int nc_data_blob(const void *pointer, int length);

/** @brief Append zeroed storage with an alignment.
 *
 * @param bytes Number of zero bytes to append.
 * @param alignment Required starting alignment.
 * @return Starting data offset, or -1 on overflow.
 */
int nc_data_alloc(int bytes, int alignment);

/** @brief Pad the data stream to an alignment.
 *
 * @param alignment Required byte alignment; <= 1 does nothing.
 * @return New data size, or -1 on overflow.
 */
int nc_data_align(int alignment);

#endif
