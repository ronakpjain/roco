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
 *       nc_begin_layout(NC_LAYOUT_BUILDER);
 *       if (nc_compile(src, len) != 0) { nc_abort(); return 1; }
 *       if (nc_finish() != 0)         { nc_abort(); return 1; }
 *       if (nc_publish(output) != 0)  { nc_abort(); return 1; }
 *
 *   nc_emit(op, operand) returns 0 on success and -1 on error.  The error
 *   text is available from nc_error().
 *
 * Program shape: nc_begin_layout() emits a four-word startup stub at word 0:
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
 * Kernel layout: nc_begin_layout(NC_LAYOUT_KERNEL) emits five JAL x0 entry
 * slots at NC_KERNEL_TEXT_BASE and no startup stub or builtin wrappers.
 * The frontend fills each slot with nc_set_kernel_entry().  Calls into the
 * assembly image in the preceding 64 KiB platform template are resolved
 * with nc_patch_kernel_call(), which patches an emitted JAL x0 to an
 * absolute template address.  nc_finish_kernel() prepends the platform
 * template and writes a flat image, taking the place of nc_finish().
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
 *   NC_OP_JZ/JNZ pop one condition and emit an inverse branch over a JAL,
 *   so the patch site is the last word (the JAL) and targets beyond the
 *   4 KiB branch range are safe.  Every stack slot is 16 bytes.
 *
 * Frames: NC_OP_FUNC_BEGIN operand is the number of local bytes.  The
 * emitter adds the 16-byte save area (ra, s0, s1 plus padding) and aligns
 * the whole frame to 16 bytes.  Local byte offset N is a positive operand
 * addressing (s0 - 16 - N); a word variable at local slot i therefore uses
 * NC_LOCAL_OFFSET(i) = 4 * i.  Parameters are still in a0..a7 after the
 * prologue: emit NC_OP_LOAD_ARG i followed by NC_OP_STORE_LOCAL.
 */

/* Legacy output layout, used by ordinary `cc SOURCE OUTPUT`.  It matches
 * the kernel's original 64 KiB process window. */
#define NC_BASE 0x00400000      ///< Linked text base and entry address.
#define NC_DATA_BASE 0x00408000 ///< Start of the writable data window.
#define NC_TEXT_MAX_WORDS 8192  ///< 32 KiB read/execute window.
#define NC_DATA_MAX_BYTES 8192  ///< 8 KiB writable data window.

/* Builder output layout, used by `cc -B SOURCE OUTPUT` and by the
 * builder-loaded seed compiler.  The kernel selects it from image header
 * flag 5 (VALID | BUILDER); heap and stack sizes are listed for callers
 * that need the complete address-space plan.  Keep every numeric value in
 * sync with the matching USER_BUILDER_* constants in user/syscall.h. */
#define NC_LAYOUT_LEGACY 0                 ///< 32 KiB text / 8 KiB data.
#define NC_LAYOUT_BUILDER 1                ///< 512 KiB text / 64 KiB data.
#define NC_BUILDER_BASE 0x00400000         ///< Builder text base.
#define NC_BUILDER_TEXT_BYTES 0x00080000   ///< 512 KiB text window.
#define NC_BUILDER_TEXT_MAX_WORDS 131072   ///< Text words in the builder window.
#define NC_BUILDER_DATA_BASE 0x00480000    ///< Builder writable data base.
#define NC_BUILDER_DATA_BYTES 0x00010000   ///< 64 KiB data window.
#define NC_BUILDER_HEAP_BASE 0x00490000    ///< Heap follows the data window.
#define NC_BUILDER_HEAP_BYTES 0x00020000   ///< 128 KiB heap.
#define NC_BUILDER_GUARD_BASE 0x004b0000   ///< Unmapped guard page.
#define NC_BUILDER_STACK_BASE 0x004b1000   ///< Stack after the guard page.
#define NC_BUILDER_STACK_BYTES 0x0000f000  ///< 60 KiB user stack.
#define NC_BUILDER_TOP 0x004c0000          ///< End of builder user space.

/* Kernel output layout, selected by the kernel build driver.  The flat
 * image begins with a 64 KiB platform template linked at 0x10000000; the
 * generated kernel text starts at NC_KERNEL_TEXT_BASE and writable data
 * starts at NC_KERNEL_DATA_BASE.  The image is capped at NC_KERNEL_END. */
#define NC_LAYOUT_KERNEL 2                 ///< Flat platform template + kernel.
#define NC_KERNEL_IMAGE_BASE 0x10000000    ///< First byte of the flat image.
#define NC_KERNEL_BASE NC_KERNEL_IMAGE_BASE
#define NC_KERNEL_TEXT_BASE 0x10010000     ///< Generated kernel text origin.
#define NC_KERNEL_DATA_BASE 0x10068000     ///< Start of the writable data window.
#define NC_KERNEL_END 0x10080000           ///< End of the kernel image.
#define NC_KERNEL_PLATFORM_BYTES (NC_KERNEL_TEXT_BASE - NC_KERNEL_IMAGE_BASE)
#define NC_KERNEL_PLATFORM_SIZE NC_KERNEL_PLATFORM_BYTES
#define NC_KERNEL_DATA_OFFSET (NC_KERNEL_DATA_BASE - NC_KERNEL_IMAGE_BASE)
#define NC_KERNEL_TEXT_BYTES (NC_KERNEL_DATA_BASE - NC_KERNEL_TEXT_BASE)
#define NC_KERNEL_TEXT_MAX_WORDS (NC_KERNEL_TEXT_BYTES / 4)
#define NC_KERNEL_TEXT_LIMIT_WORDS NC_KERNEL_TEXT_MAX_WORDS
#define NC_KERNEL_DATA_MAX_BYTES (NC_KERNEL_END - NC_KERNEL_DATA_BASE)
#define NC_KERNEL_DATA_LIMIT_BYTES NC_KERNEL_DATA_MAX_BYTES
#define NC_KERNEL_DATA_BYTES NC_KERNEL_DATA_MAX_BYTES
#define NC_KERNEL_ENTRY_SLOTS 5            ///< JAL x0 trampolines at text origin.
#define NC_KERNEL_ENTRY_COUNT NC_KERNEL_ENTRY_SLOTS
#define NC_KERNEL_SLOT_KERNEL_INIT 0       ///< void kernel_init(void)
#define NC_KERNEL_SLOT_SUPERVISOR_MAIN 1   ///< void supervisor_main(unsigned, unsigned)
#define NC_KERNEL_SLOT_SUPERVISOR_TRAP 2   ///< void supervisor_trap(unsigned *, unsigned, unsigned)
#define NC_KERNEL_SLOT_MACHINE_FATAL 3     ///< void machine_fatal(unsigned, unsigned, ...)
#define NC_KERNEL_SLOT_WORKER_LOOP 4       ///< void worker_loop(unsigned, unsigned)

/* Packed-image header flag bits.  Ordinary images keep the historical
 * value 1; builder images store 5. */
#define NC_EXEC_FLAG_VALID 0x0001u
#define NC_EXEC_FLAG_BUILDER 0x0004u
#define NC_EXEC_FLAGS_BUILDER (NC_EXEC_FLAG_VALID | NC_EXEC_FLAG_BUILDER)

#define NC_MAX_ARGS 8           ///< ABI argument registers a0 through a7.
#define NC_LOCAL_SAVE_BYTES 16  ///< ra, s0, s1, and pad above the locals.
#define NC_LOCAL_OFFSET(i) (4 * (i)) ///< Positive local-word operand for slot i.

/* Return codes. */
#define NC_OK 0       ///< Operation succeeded.
#define NC_ERR (-1)   ///< Operation failed; see nc_error().

/* Builtin function ids.  nc_builtin(id) returns the text word index of
 * the generated function, suitable as an nc_call() target.  Every wrapper
 * is a direct ecall with the standard syscall number in a7, so arguments
 * and the result use the normal a0-a7 ABI unchanged. */
#define NC_BUILTIN_WRITE 1        ///< int write(int fd, const void *buf, int n) [3]
#define NC_BUILTIN_EXIT 2         ///< void exit(int status) [1]
#define NC_BUILTIN_PUTCHAR 3      ///< int putchar(int c) [1]
#define NC_BUILTIN_PUTS 4         ///< int puts(const char *s) [1]
#define NC_BUILTIN_READ 5         ///< int read(int fd, void *buf, int n) [3]
#define NC_BUILTIN_OPEN 6         ///< int open(const char *path, int flags) [2]
#define NC_BUILTIN_CLOSE 7        ///< int close(int fd) [1]
#define NC_BUILTIN_SEEK 8         ///< int seek(int fd, int off, int whence) [3]
#define NC_BUILTIN_STAT 9         ///< int stat(const char *path, int *info) [2]
#define NC_BUILTIN_FSTAT 10       ///< int fstat(int fd, int *info) [2]
#define NC_BUILTIN_MKDIR 11       ///< int mkdir(const char *path) [1]
#define NC_BUILTIN_RMDIR 12       ///< int rmdir(const char *path) [1]
#define NC_BUILTIN_UNLINK 13      ///< int unlink(const char *path) [1]
#define NC_BUILTIN_UPTIME 14      ///< int uptime(void) [0]
#define NC_BUILTIN_GETPID 15      ///< int getpid(void) [0]
#define NC_BUILTIN_REPLACE_FILE 16 ///< int replace_file(const char *from, const char *to) [2]
#define NC_BUILTIN_YIELD 17       ///< int yield(void) [0]
#define NC_BUILTIN_SBRK 18        ///< void *sbrk(int delta) [1]
#define NC_BUILTIN_MAX NC_BUILTIN_SBRK ///< Highest builtin id.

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
#define NC_OP_LEA_DATA 18    ///< Push layout data base + operand.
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
#define NC_OP_STORE8_KEEP 57 ///< Pop value and address, store byte, push value.
#define NC_OP_STORE16_KEEP 58 ///< Pop value and address, store half, push value.
#define NC_OP_STORE32_KEEP 59 ///< Pop value and address, store word, push value.

#define NC_OP_DATA_BYTE 100  ///< Append low byte of operand.
#define NC_OP_DATA_HALF 101  ///< Append low halfword of operand.
#define NC_OP_DATA_WORD 102  ///< Append operand as one word.
#define NC_OP_DATA_ZERO 103  ///< Append operand zero bytes.
#define NC_OP_DATA_ALIGN 104 ///< Pad data to operand-byte alignment.

/** @brief Reset the emitter and emit the startup stub plus builtins.
 *
 * This selects NC_LAYOUT_LEGACY, which keeps ordinary `cc SOURCE OUTPUT`
 * images at the historical 32 KiB text / 8 KiB data ABI.  Calling it again
 * resets everything, including any emitted text.
 *
 * @return NC_OK on success, or NC_ERR when a private temp directory
 * cannot be created.
 */
int nc_begin(void);

/** @brief Reset the emitter for a specific output layout.
 *
 * Must be called before the first emission.  The frontend only calls
 * nc_begin() when nc_position() is zero, so the driver can select
 * NC_LAYOUT_BUILDER here and then call nc_compile() directly.
 *
 * @param layout NC_LAYOUT_LEGACY, NC_LAYOUT_BUILDER, or NC_LAYOUT_KERNEL.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_begin_layout(int layout);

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

/** @brief Patch one kernel entry trampoline to a generated text word.
 *
 * Valid only in NC_LAYOUT_KERNEL.  Slots 0 through 4 are the JAL x0 words at
 * the text origin; `target_word` must address generated text after those
 * slots.  It may equal nc_position() when the frontend patches the slot just
 * before emitting the function prologue.  nc_finish_kernel() requires all
 * five slots to have been populated.
 *
 * @param slot Entry slot index, 0 through NC_KERNEL_ENTRY_SLOTS - 1.
 * @param target_word Destination text word index.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_set_kernel_entry(int slot, int target_word);

/** @brief Patch an emitted JAL x0 to an absolute platform-template address.
 *
 * Valid only in NC_LAYOUT_KERNEL.  The address must be word-aligned and lie
 * in the preceding 64 KiB template [NC_KERNEL_IMAGE_BASE, NC_KERNEL_TEXT_BASE).
 * The JAL encoding keeps its rd field, so a call stub emitted as JAL x0 stays
 * a tail transfer.  The text stream position is restored after the write.
 *
 * @param at Word index of the JAL site in the generated text.
 * @param address Absolute template address of the assembly routine.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_patch_kernel_call(int at, unsigned address);

/** @brief Write the padded header plus text and data scratch streams.
 *
 * This is the ordinary and builder image writer.  A kernel-layout program
 * must use nc_finish_kernel() instead.
 *
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_finish(void);

/** @brief Assemble a flat kernel image after the text and data streams.
 *
 * Valid only in NC_LAYOUT_KERNEL.  `platform_path` must name the exact 64 KiB
 * template linked at NC_KERNEL_IMAGE_BASE.  The resulting image is the
 * template, then the generated text at NC_KERNEL_TEXT_BASE, zero padding up
 * to NC_KERNEL_DATA_OFFSET, and finally the writable data stream.  The image
 * carries no executable header.  All five entry slots must be populated and
 * the text and data lengths must fit the kernel layout limits.
 *
 * @param platform_path Path to the 64 KiB platform template.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_finish_kernel(const char *platform_path);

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
 * @return Word index, or -1 for an unknown id or any kernel-layout program.
 */
int nc_builtin(int id);

/** @brief Return the argument count expected by a builtin.
 *
 * @param id NC_BUILTIN_* identifier.
 * @return Argument count, or -1 for an unknown id or any kernel-layout
 * program.
 */
int nc_builtin_arity(int id);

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

/** @brief Return the absolute base address of the selected data window.
 *
 * This is NC_DATA_BASE for the legacy layout and NC_BUILDER_DATA_BASE for
 * the builder layout.  A frontend can use it to form relocation values.
 *
 * @return Absolute data base address.
 */
int nc_data_base(void);

/** @brief Patch an already-allocated data initializer in place.
 *
 * `offset` is relative to nc_data_base(), and `size` is 1, 2, or 4 bytes.
 * The value is stored little-endian.  The stream end is unchanged, so later
 * nc_data_alloc()/nc_data_blob()/nc_data_string() calls continue exactly
 * where they left off and any intervening zero padding survives.
 *
 * @param offset Byte offset inside the emitted data stream.
 * @param size Initializer width: 1, 2, or 4.
 * @param value Value to store at that offset.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_data_value_at(int offset, int size, unsigned value);

/** @brief Patch a 32-bit data initializer in place.
 *
 * Convenience wrapper for nc_data_value_at(offset, 4, value); used for
 * global scalars and relocated pointers without disturbing the stream end.
 *
 * @param offset Byte offset inside the emitted data stream.
 * @param value Word to store at that offset.
 * @return NC_OK on success, or NC_ERR with nc_error() set.
 */
int nc_data_word_at(int offset, unsigned value);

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
 * The conditional is lowered to an inverse branch plus a JAL.  The returned
 * patch site is the JAL's word index, so targets farther than 4 KiB work.
 *
 * @param op NC_OP_JZ or NC_OP_JNZ.
 * @param target Destination word index, or -1 to patch later.
 * @return JAL word index, or -1 on error.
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
