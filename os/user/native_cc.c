/** @file
 * @brief Freestanding C front end for the guest-native compiler.
 * @ingroup native_compiler
 *
 * This file is deliberately written in the restricted C dialect that
 * roco_cc accepts: no structs, unions, enums, function pointers, switch
 * statements, goto, variadic definitions, or function-local static
 * storage.  It uses only the emitter contract in native_emit.h.
 *
 * The parser is a one-token recursive-descent parser.  It emits directly
 * into the RV32 stack-machine emitter, using locals as 32-bit words and a
 * fixed 256-byte local area per function.  Forward calls use a two-word
 * out-of-line stub that is patched when the callee is defined.
 */

#include "native_cc.h"
#include "native_emit.h"

/* Token kinds.  Punctuators use their ASCII value when they are one
 * character; multi-character punctuators use the P_* values below. */
#define T_EOF 0
#define T_IDENT 1
#define T_NUMBER 2
#define T_CHAR 3
#define T_STRING 4

#define P_EQ 300
#define P_NE 301
#define P_LE 302
#define P_GE 303
#define P_AND_AND 304
#define P_OR_OR 305
#define P_SHL 306
#define P_SHR 307
#define P_INC 308
#define P_DEC 309
#define P_PLUS_EQ 310
#define P_MINUS_EQ 311
#define P_STAR_EQ 312
#define P_SLASH_EQ 313
#define P_PERCENT_EQ 314
#define P_AMP_EQ 315
#define P_PIPE_EQ 316
#define P_CARET_EQ 317
#define P_SHL_EQ 318
#define P_SHR_EQ 319

/* Parser limits.  Keep these small enough for the 8 KiB data window. */
#define NC_MAX_FUNCS 64
#define NC_MAX_LOCALS 64
#define NC_MAX_PARAMS 8
#define NC_MAX_LOOPS 8
#define NC_MAX_BREAKS 8

/* Local word address inside the emitter frame.  native_emit.c's
 * local_addr() starts at s0 - NC_LOCAL_SAVE_BYTES and subtracts the
 * operand, so slot i is at s0 - 16 - 4*i with operand 4*i.  The macro in
 * native_emit.h currently spells this -16-4*i; using the emitter's actual
 * convention keeps the frontend correct while the backend header is
 * reconciled. */
#define CC_LOCAL_OFFSET(i) (4 * (i))

/* Decoded string literal buffer, including the terminating NUL. */
static char g_str_buf[NC_CC_STRING_MAX];

/* Lexer state.  The source is caller-owned and not modified. */
static const char *g_src;
static int g_src_len;
static int g_pos;
static int g_tok;
static int g_tok_pos;
static int g_tok_len;
static int g_tok_val;

/* Front-end error state. */
static int g_err;
static int g_err_pos;
static const char *g_err_msg = "";

/* Function symbols.  A negative entry or stub means "not yet placed". */
static int g_fn_count;
static int g_fn_name_off[NC_MAX_FUNCS];
static int g_fn_name_len[NC_MAX_FUNCS];
static int g_fn_params[NC_MAX_FUNCS];
static int g_fn_defined[NC_MAX_FUNCS];
static int g_fn_entry[NC_MAX_FUNCS];
static int g_fn_stub[NC_MAX_FUNCS];
static int g_fn_builtin[NC_MAX_FUNCS];
static int g_main_index;

/* Local symbols.  Slots are never reused within one function. */
static int g_lc_count;
static int g_lc_name_off[NC_MAX_LOCALS];
static int g_lc_name_len[NC_MAX_LOCALS];
static int g_lc_slot[NC_MAX_LOCALS];
static int g_lc_depth[NC_MAX_LOCALS];
static int g_local_slots;
static int g_scope_depth;

/* Loop nesting for break and continue. */
static int g_loop_depth;
static int g_loop_start[NC_MAX_LOOPS];
static int g_loop_break_n[NC_MAX_LOOPS];
static int g_loop_break_pos[NC_MAX_LOOPS * NC_MAX_BREAKS];

/* The most recent primary expression, used to recognise assignment. */
static int g_is_lvalue;
static int g_lvalue_slot;

/* Parameter names collected while parsing a function declarator. */
static int g_param_count;
static int g_param_name_off[NC_MAX_PARAMS];
static int g_param_name_len[NC_MAX_PARAMS];
static int g_param_has_name[NC_MAX_PARAMS];

/* Forward declarations.  Each definition below carries its Doxygen block. */
static void cc_fail(const char *msg, int pos);
static void cc_lex_next(void);
static void cc_parse_translation_unit(void);
static void cc_parse_params(void);
static void cc_parse_block_body(void);
static void cc_parse_statement(void);
static void cc_parse_declaration(void);
static void cc_parse_if(void);
static void cc_parse_while(void);
static void cc_parse_return(void);
static void cc_parse_break(void);
static void cc_parse_continue(void);
static void cc_parse_assignment(void);
static void cc_parse_conditional(void);
static void cc_parse_logical_or(void);
static void cc_parse_logical_and(void);
static void cc_parse_bit_or(void);
static void cc_parse_bit_xor(void);
static void cc_parse_bit_and(void);
static void cc_parse_equality(void);
static void cc_parse_relational(void);
static void cc_parse_shift(void);
static void cc_parse_additive(void);
static void cc_parse_multiplicative(void);
static void cc_parse_unary(void);
static void cc_parse_postfix(void);
static void cc_parse_primary(void);
static void cc_parse_call(int name_off, int name_len);

/** @brief Return whether a byte is C whitespace.
 * @ingroup native_compiler
 * @param c Byte value.
 * @return 1 for space, tab, carriage return, or newline, else 0.
 */
static int cc_is_space(int c)
{
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        return 1;
    }
    return 0;
}

/** @brief Return whether a byte is a decimal digit.
 * @ingroup native_compiler
 * @param c Byte value.
 * @return 1 for '0' through '9', else 0.
 */
static int cc_is_digit(int c)
{
    if (c >= '0' && c <= '9') {
        return 1;
    }
    return 0;
}

/** @brief Return whether a byte can start an identifier.
 * @ingroup native_compiler
 * @param c Byte value.
 * @return 1 for a letter or underscore, else 0.
 */
static int cc_is_ident_start(int c)
{
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
        return 1;
    }
    return 0;
}

/** @brief Return whether a byte can continue an identifier.
 * @ingroup native_compiler
 * @param c Byte value.
 * @return 1 for an identifier start byte or a digit, else 0.
 */
static int cc_is_ident_char(int c)
{
    if (cc_is_ident_start(c) || cc_is_digit(c)) {
        return 1;
    }
    return 0;
}

/** @brief Decode one hexadecimal digit.
 * @ingroup native_compiler
 * @param c Byte value.
 * @return 0 through 15, or -1 when the byte is not hexadecimal.
 */
static int cc_hex_value(int c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/** @brief Skip whitespace, comments, and preprocessor lines.
 * @ingroup native_compiler
 *
 * A line beginning with '#' is skipped.  This lets source carry includes
 * that the driver has resolved or that only name external builtins.
 */
static void cc_skip_space(void)
{
    int c;

    while (g_pos < g_src_len) {
        c = (unsigned char)g_src[g_pos];
        if (cc_is_space(c)) {
            g_pos++;
            continue;
        }
        if (c == '/' && g_pos + 1 < g_src_len &&
            g_src[g_pos + 1] == '/') {
            g_pos += 2;
            while (g_pos < g_src_len && g_src[g_pos] != '\n') {
                g_pos++;
            }
            continue;
        }
        if (c == '/' && g_pos + 1 < g_src_len &&
            g_src[g_pos + 1] == '*') {
            g_pos += 2;
            while (g_pos + 1 < g_src_len &&
                   !(g_src[g_pos] == '*' && g_src[g_pos + 1] == '/')) {
                g_pos++;
            }
            if (g_pos + 1 >= g_src_len) {
                cc_fail("unterminated comment", g_pos);
                return;
            }
            g_pos += 2;
            continue;
        }
        if (c == '#') {
            while (g_pos < g_src_len && g_src[g_pos] != '\n') {
                g_pos++;
            }
            continue;
        }
        break;
    }
}

/** @brief Record the first front-end error.
 * @ingroup native_compiler
 * @param msg Static error text.
 * @param pos Source byte offset to report.
 */
static void cc_fail(const char *msg, int pos)
{
    if (!g_err) {
        g_err = 1;
        g_err_pos = pos;
        g_err_msg = msg;
    }
}

/** @brief Compare a source span with a NUL-terminated string.
 * @ingroup native_compiler
 * @param off Span offset.
 * @param len Span length.
 * @param s NUL-terminated comparison string.
 * @return 1 when equal, else 0.
 */
static int cc_span_eq(int off, int len, const char *s)
{
    int i;

    for (i = 0; i < len; i++) {
        if (s[i] == 0 || g_src[off + i] != s[i]) {
            return 0;
        }
    }
    return s[len] == 0;
}

/** @brief Compare two source spans.
 * @ingroup native_compiler
 * @param off1 First span offset.
 * @param len1 First span length.
 * @param off2 Second span offset.
 * @param len2 Second span length.
 * @return 1 when the spans are identical, else 0.
 */
static int cc_span_eq_span(int off1, int len1, int off2, int len2)
{
    int i;

    if (len1 != len2) {
        return 0;
    }
    for (i = 0; i < len1; i++) {
        if (g_src[off1 + i] != g_src[off2 + i]) {
            return 0;
        }
    }
    return 1;
}

/** @brief Decode one escape sequence after the backslash.
 * @ingroup native_compiler
 * @return Decoded byte value.
 */
static int cc_lex_escape(void)
{
    int c;
    int v;
    int n;
    int d;

    if (g_pos >= g_src_len) {
        cc_fail("unterminated escape sequence", g_pos);
        return 0;
    }
    c = (unsigned char)g_src[g_pos++];
    if (c == 'n') {
        return '\n';
    }
    if (c == 't') {
        return '\t';
    }
    if (c == 'r') {
        return '\r';
    }
    if (c == '\\') {
        return '\\';
    }
    if (c == '\'') {
        return '\'';
    }
    if (c == '"') {
        return '"';
    }
    if (c == 'x') {
        v = 0;
        n = 0;
        while (n < 2 && g_pos < g_src_len) {
            d = cc_hex_value((unsigned char)g_src[g_pos]);
            if (d < 0) {
                break;
            }
            v = v * 16 + d;
            g_pos++;
            n++;
        }
        return v;
    }
    if (c >= '0' && c <= '7') {
        v = c - '0';
        n = 1;
        while (n < 3 && g_pos < g_src_len) {
            c = (unsigned char)g_src[g_pos];
            if (c < '0' || c > '7') {
                break;
            }
            v = v * 8 + (c - '0');
            g_pos++;
            n++;
        }
        return v;
    }
    return c;
}

/** @brief Lex one integer literal.
 * @ingroup native_compiler
 *
 * Decimal and 0x hexadecimal forms are accepted.  Integer suffixes u/U
 * and l/L are ignored.  Values wrap in 32 bits.
 */
static void cc_lex_number(void)
{
    unsigned v;
    int d;
    int c;

    v = 0;
    if (g_src[g_pos] == '0' && g_pos + 1 < g_src_len &&
        (g_src[g_pos + 1] == 'x' || g_src[g_pos + 1] == 'X')) {
        g_pos += 2;
        while (g_pos < g_src_len) {
            d = cc_hex_value((unsigned char)g_src[g_pos]);
            if (d < 0) {
                break;
            }
            v = v * 16u + (unsigned)d;
            g_pos++;
        }
    } else {
        while (g_pos < g_src_len && cc_is_digit((unsigned char)g_src[g_pos])) {
            v = v * 10u + (unsigned)(g_src[g_pos] - '0');
            g_pos++;
        }
    }
    while (g_pos < g_src_len) {
        c = (unsigned char)g_src[g_pos];
        if (c == 'u' || c == 'U' || c == 'l' || c == 'L') {
            g_pos++;
            continue;
        }
        break;
    }
    g_tok = T_NUMBER;
    g_tok_val = (int)v;
}

/** @brief Lex one character literal.
 * @ingroup native_compiler
 */
static void cc_lex_char(void)
{
    int v;

    g_pos++;
    if (g_pos >= g_src_len) {
        cc_fail("unterminated character literal", g_tok_pos);
        return;
    }
    if (g_src[g_pos] == '\\') {
        g_pos++;
        v = cc_lex_escape();
    } else {
        v = (unsigned char)g_src[g_pos];
        g_pos++;
    }
    if (g_pos >= g_src_len || g_src[g_pos] != '\'') {
        cc_fail("unterminated character literal", g_tok_pos);
        return;
    }
    g_pos++;
    g_tok = T_CHAR;
    g_tok_val = v;
}

/** @brief Lex one string literal and append it to the emitter data area.
 * @ingroup native_compiler
 */
static void cc_lex_string(void)
{
    int n;
    int v;

    n = 0;
    g_pos++;
    while (g_pos < g_src_len && g_src[g_pos] != '"') {
        if (g_src[g_pos] == '\\') {
            g_pos++;
            v = cc_lex_escape();
        } else {
            v = (unsigned char)g_src[g_pos];
            g_pos++;
        }
        if (n >= NC_CC_STRING_MAX - 1) {
            cc_fail("string literal too long", g_tok_pos);
            return;
        }
        g_str_buf[n] = (char)v;
        n++;
    }
    if (g_pos >= g_src_len) {
        cc_fail("unterminated string literal", g_tok_pos);
        return;
    }
    g_pos++;
    g_str_buf[n] = 0;
    g_tok = T_STRING;
    g_tok_val = nc_data_blob(g_str_buf, n + 1);
    if (g_tok_val < 0) {
        cc_fail("string data area overflow", g_tok_pos);
        g_tok_val = 0;
    }
}

/** @brief Lex the next token into the parser state.
 * @ingroup native_compiler
 */
static void cc_lex_next(void)
{
    int c;

    cc_skip_space();
    g_tok_pos = g_pos;
    g_tok_len = 0;
    g_tok_val = 0;
    if (g_err) {
        g_tok = T_EOF;
        return;
    }
    if (g_pos >= g_src_len) {
        g_tok = T_EOF;
        return;
    }
    c = (unsigned char)g_src[g_pos];
    if (cc_is_ident_start(c)) {
        g_pos++;
        while (g_pos < g_src_len &&
               cc_is_ident_char((unsigned char)g_src[g_pos])) {
            g_pos++;
        }
        g_tok = T_IDENT;
        g_tok_len = g_pos - g_tok_pos;
        return;
    }
    if (cc_is_digit(c)) {
        cc_lex_number();
        g_tok_len = g_pos - g_tok_pos;
        return;
    }
    if (c == '\'') {
        cc_lex_char();
        g_tok_len = g_pos - g_tok_pos;
        return;
    }
    if (c == '"') {
        cc_lex_string();
        g_tok_len = g_pos - g_tok_pos;
        return;
    }

    g_pos++;
    g_tok = c;
    if (c == '+' && g_pos < g_src_len && g_src[g_pos] == '+') {
        g_pos++;
        g_tok = P_INC;
    } else if (c == '+' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_PLUS_EQ;
    } else if (c == '-' && g_pos < g_src_len && g_src[g_pos] == '-') {
        g_pos++;
        g_tok = P_DEC;
    } else if (c == '-' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_MINUS_EQ;
    } else if (c == '*' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_STAR_EQ;
    } else if (c == '/' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_SLASH_EQ;
    } else if (c == '%' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_PERCENT_EQ;
    } else if (c == '=' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_EQ;
    } else if (c == '!' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_NE;
    } else if (c == '<' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_LE;
    } else if (c == '<' && g_pos < g_src_len && g_src[g_pos] == '<') {
        g_pos++;
        if (g_pos < g_src_len && g_src[g_pos] == '=') {
            g_pos++;
            g_tok = P_SHL_EQ;
        } else {
            g_tok = P_SHL;
        }
    } else if (c == '>' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_GE;
    } else if (c == '>' && g_pos < g_src_len && g_src[g_pos] == '>') {
        g_pos++;
        if (g_pos < g_src_len && g_src[g_pos] == '=') {
            g_pos++;
            g_tok = P_SHR_EQ;
        } else {
            g_tok = P_SHR;
        }
    } else if (c == '&' && g_pos < g_src_len && g_src[g_pos] == '&') {
        g_pos++;
        g_tok = P_AND_AND;
    } else if (c == '&' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_AMP_EQ;
    } else if (c == '|' && g_pos < g_src_len && g_src[g_pos] == '|') {
        g_pos++;
        g_tok = P_OR_OR;
    } else if (c == '|' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_PIPE_EQ;
    } else if (c == '^' && g_pos < g_src_len && g_src[g_pos] == '=') {
        g_pos++;
        g_tok = P_CARET_EQ;
    } else if (c == '~' || c == '?' || c == ':' || c == ';' || c == ',' ||
               c == '(' || c == ')' || c == '{' || c == '}' ||
               c == '[' || c == ']' || c == '.' || c == '=' ||
               c == '+' || c == '-' || c == '*' || c == '/' ||
               c == '%' || c == '<' || c == '>' || c == '!' ||
               c == '&' || c == '|' || c == '^') {
        g_tok = c;
    } else {
        cc_fail("unexpected character", g_tok_pos);
        g_tok = T_EOF;
    }
    g_tok_len = g_pos - g_tok_pos;
}

/** @brief Emit one emitter operation, recording emission errors.
 * @ingroup native_compiler
 * @param op NC_OP_* operation.
 * @param operand Operation operand.
 * @return 0 on success, -1 when the emitter reports an error.
 */
static int cc_out(int op, int operand)
{
    if (g_err) {
        return -1;
    }
    if (nc_emit(op, operand) != NC_OK) {
        cc_fail(nc_error(), g_tok_pos);
        return -1;
    }
    return 0;
}

/** @brief Emit a jump with a patchable target.
 * @ingroup native_compiler
 * @param op NC_OP_JMP, NC_OP_JZ, or NC_OP_JNZ.
 * @return Text word index of the jump, or -1 on error.
 */
static int cc_out_jump(int op)
{
    if (cc_out(op, -1) < 0) {
        return -1;
    }
    return nc_position() - 1;
}

/** @brief Map a builtin function name to its emitter id.
 * @ingroup native_compiler
 * @param off Name offset in the source.
 * @param len Name length.
 * @return NC_BUILTIN_* id, or 0 when the name is not a builtin.
 */
static int cc_builtin_id(int off, int len)
{
    if (cc_span_eq(off, len, "write")) {
        return NC_BUILTIN_WRITE;
    }
    if (cc_span_eq(off, len, "exit") || cc_span_eq(off, len, "sys_exit")) {
        return NC_BUILTIN_EXIT;
    }
    if (cc_span_eq(off, len, "putchar")) {
        return NC_BUILTIN_PUTCHAR;
    }
    if (cc_span_eq(off, len, "puts")) {
        return NC_BUILTIN_PUTS;
    }
    return 0;
}

/** @brief Return the expected argument count of a builtin.
 * @ingroup native_compiler
 * @param id NC_BUILTIN_* id.
 * @return Argument count, or -1 when unknown.
 */
static int cc_builtin_arity(int id)
{
    if (id == NC_BUILTIN_WRITE) {
        return 3;
    }
    if (id == NC_BUILTIN_EXIT) {
        return 1;
    }
    if (id == NC_BUILTIN_PUTCHAR) {
        return 1;
    }
    if (id == NC_BUILTIN_PUTS) {
        return 1;
    }
    return -1;
}

/** @brief Find a function symbol by source span.
 * @ingroup native_compiler
 * @param off Name offset.
 * @param len Name length.
 * @return Symbol index, or -1 when absent.
 */
static int cc_find_func(int off, int len)
{
    int i;

    for (i = 0; i < g_fn_count; i++) {
        if (cc_span_eq_span(g_fn_name_off[i], g_fn_name_len[i], off, len)) {
            return i;
        }
    }
    return -1;
}

/** @brief Add a new function symbol.
 * @ingroup native_compiler
 * @param off Name offset.
 * @param len Name length.
 * @return Symbol index, or -1 on overflow.
 */
static int cc_add_func(int off, int len)
{
    int i;

    if (g_fn_count >= NC_MAX_FUNCS) {
        cc_fail("too many functions", off);
        return -1;
    }
    i = g_fn_count;
    g_fn_count++;
    g_fn_name_off[i] = off;
    g_fn_name_len[i] = len;
    g_fn_params[i] = -1;
    g_fn_defined[i] = 0;
    g_fn_entry[i] = -1;
    g_fn_stub[i] = -1;
    g_fn_builtin[i] = cc_builtin_id(off, len);
    return i;
}

/** @brief Find a function symbol, adding it when necessary.
 * @ingroup native_compiler
 * @param off Name offset.
 * @param len Name length.
 * @return Symbol index, or -1 on error.
 */
static int cc_find_or_add_func(int off, int len)
{
    int i;

    i = cc_find_func(off, len);
    if (i >= 0) {
        return i;
    }
    return cc_add_func(off, len);
}

/** @brief Emit an out-of-line forward-call stub for a function.
 * @ingroup native_compiler
 * @param idx Function symbol index.
 * @return Text word index of the stub jump, or -1 on error.
 *
 * The stub is a two-word sequence: a jump over the stub, then a jump whose
 * target is patched when the function is defined or resolved to a builtin.
 */
static int cc_get_stub(int idx)
{
    int skip;
    int stub;

    if (idx < 0 || idx >= g_fn_count) {
        return -1;
    }
    if (g_fn_stub[idx] >= 0) {
        return g_fn_stub[idx];
    }
    skip = cc_out_jump(NC_OP_JMP);
    if (skip < 0) {
        return -1;
    }
    stub = cc_out_jump(NC_OP_JMP);
    if (stub < 0) {
        return -1;
    }
    nc_patch(skip, nc_position());
    g_fn_stub[idx] = stub;
    return stub;
}

/** @brief Resolve stubs that still refer to undefined functions.
 * @ingroup native_compiler
 *
 * A stub is patched to a builtin when the name matches one, and is a
 * compile error otherwise.  Stubs for defined functions were patched at
 * definition time.
 */
static void cc_resolve_stubs(void)
{
    int i;
    int target;
    int arity;

    for (i = 0; i < g_fn_count; i++) {
        if (g_fn_stub[i] < 0 || g_fn_defined[i]) {
            continue;
        }
        if (g_fn_builtin[i] > 0) {
            arity = cc_builtin_arity(g_fn_builtin[i]);
            if (g_fn_params[i] >= 0 && g_fn_params[i] != arity) {
                cc_fail("builtin argument count mismatch", g_fn_name_off[i]);
                continue;
            }
            target = nc_builtin(g_fn_builtin[i]);
            if (target < 0) {
                cc_fail("builtin is not available", g_fn_name_off[i]);
                continue;
            }
            nc_patch(g_fn_stub[i], target);
        } else {
            cc_fail("undefined function", g_fn_name_off[i]);
        }
    }
}

/** @brief Find a local variable by source span.
 * @ingroup native_compiler
 * @param off Name offset.
 * @param len Name length.
 * @return Local slot, or -1 when not in scope.
 */
static int cc_find_local(int off, int len)
{
    int i;

    for (i = g_lc_count - 1; i >= 0; i--) {
        if (cc_span_eq_span(g_lc_name_off[i], g_lc_name_len[i], off, len)) {
            return g_lc_slot[i];
        }
    }
    return -1;
}

/** @brief Add a local entry with a specified slot.
 * @ingroup native_compiler
 * @param off Name offset.
 * @param len Name length.
 * @param depth Scope depth.
 * @param slot Frame slot.
 * @return Slot on success, or -1 on error.
 */
static int cc_add_local_at(int off, int len, int depth, int slot)
{
    int i;

    if (slot < 0 || slot >= NC_MAX_LOCALS) {
        cc_fail("too many locals", off);
        return -1;
    }
    if (g_lc_count >= NC_MAX_LOCALS) {
        cc_fail("too many locals", off);
        return -1;
    }
    for (i = g_lc_count - 1; i >= 0; i--) {
        if (g_lc_depth[i] != depth) {
            break;
        }
        if (cc_span_eq_span(g_lc_name_off[i], g_lc_name_len[i], off, len)) {
            cc_fail("duplicate local variable", off);
            return -1;
        }
    }
    i = g_lc_count;
    g_lc_count++;
    g_lc_name_off[i] = off;
    g_lc_name_len[i] = len;
    g_lc_slot[i] = slot;
    g_lc_depth[i] = depth;
    return slot;
}

/** @brief Allocate the next local slot and add a symbol for it.
 * @ingroup native_compiler
 * @param off Name offset.
 * @param len Name length.
 * @return Slot on success, or -1 on error.
 */
static int cc_add_local(int off, int len)
{
    int slot;

    if (g_local_slots >= NC_MAX_LOCALS) {
        cc_fail("too many locals", off);
        return -1;
    }
    slot = g_local_slots;
    if (cc_add_local_at(off, len, g_scope_depth, slot) < 0) {
        return -1;
    }
    g_local_slots++;
    return slot;
}

/** @brief Remove locals declared at a scope depth.
 * @ingroup native_compiler
 * @param depth Scope depth being left.
 */
static void cc_remove_locals(int depth)
{
    while (g_lc_count > 0 && g_lc_depth[g_lc_count - 1] >= depth) {
        g_lc_count--;
    }
}

/** @brief Clear the entire local table for a new function.
 * @ingroup native_compiler
 */
static void cc_clear_locals(void)
{
    g_lc_count = 0;
    g_local_slots = 0;
    g_scope_depth = 0;
}

/** @brief Compare the current token with a NUL-terminated keyword.
 * @ingroup native_compiler
 * @param s Keyword text.
 * @return 1 when the current token is that identifier, else 0.
 */
static int cc_tok_is(const char *s)
{
    if (g_tok != T_IDENT) {
        return 0;
    }
    return cc_span_eq(g_tok_pos, g_tok_len, s);
}

/** @brief Return whether the current token starts a type specifier.
 * @ingroup native_compiler
 * @return 1 for a supported declaration keyword, else 0.
 */
static int cc_is_type_word(void)
{
    if (cc_tok_is("int") || cc_tok_is("void") || cc_tok_is("char") ||
        cc_tok_is("short") || cc_tok_is("long") || cc_tok_is("unsigned") ||
        cc_tok_is("signed") || cc_tok_is("const") || cc_tok_is("volatile") ||
        cc_tok_is("static")) {
        return 1;
    }
    return 0;
}

/** @brief Consume a sequence of type-specifier keywords.
 * @ingroup native_compiler
 * @param saw_void Set to 1 when a void keyword was consumed.
 * @return 1 when at least one type keyword was consumed, else 0.
 */
static int cc_skip_type_words(int *saw_void)
{
    int any;

    any = 0;
    *saw_void = 0;
    while (cc_is_type_word()) {
        if (cc_tok_is("void")) {
            *saw_void = 1;
        }
        any = 1;
        cc_lex_next();
    }
    return any;
}

/** @brief Consume one token, failing when it is not the expected token.
 * @ingroup native_compiler
 * @param tok Expected token value.
 */
static void cc_expect(int tok)
{
    if (g_tok != tok) {
        cc_fail("unexpected token", g_tok_pos);
        return;
    }
    cc_lex_next();
}

/** @brief Skip an array suffix in a parameter declaration.
 * @ingroup native_compiler
 *
 * Array parameters are accepted only as a spelling for an int value; the
 * expression language itself does not support indexing.
 */
static void cc_skip_array_suffix(void)
{
    int depth;

    while (g_tok == '[') {
        depth = 0;
        while (g_tok != T_EOF) {
            if (g_tok == '[') {
                depth++;
            } else if (g_tok == ']') {
                depth--;
                cc_lex_next();
                if (depth <= 0) {
                    break;
                }
                continue;
            }
            cc_lex_next();
        }
    }
}

/** @brief Parse a function parameter list.
 * @ingroup native_compiler
 *
 * The opening parenthesis has already been consumed.  Parameter names are
 * optional in prototypes and required in definitions.
 */
static void cc_parse_params(void)
{
    int saw_void;
    int star;
    int i;

    g_param_count = 0;
    if (g_tok == ')') {
        return;
    }
    saw_void = 0;
    cc_skip_type_words(&saw_void);
    star = 0;
    while (g_tok == '*') {
        star = 1;
        cc_lex_next();
    }
    if (saw_void && !star && g_tok == ')') {
        return;
    }
    g_param_has_name[0] = 0;
    g_param_name_off[0] = 0;
    g_param_name_len[0] = 0;
    if (g_tok == T_IDENT) {
        g_param_has_name[0] = 1;
        g_param_name_off[0] = g_tok_pos;
        g_param_name_len[0] = g_tok_len;
        cc_lex_next();
        cc_skip_array_suffix();
    }
    g_param_count = 1;

    while (g_tok == ',') {
        cc_lex_next();
        if (g_param_count >= NC_MAX_PARAMS) {
            cc_fail("too many parameters", g_tok_pos);
            return;
        }
        saw_void = 0;
        cc_skip_type_words(&saw_void);
        while (g_tok == '*') {
            cc_lex_next();
        }
        i = g_param_count;
        g_param_has_name[i] = 0;
        g_param_name_off[i] = 0;
        g_param_name_len[i] = 0;
        if (g_tok == T_IDENT) {
            g_param_has_name[i] = 1;
            g_param_name_off[i] = g_tok_pos;
            g_param_name_len[i] = g_tok_len;
            cc_lex_next();
            cc_skip_array_suffix();
        }
        g_param_count++;
    }
}

/** @brief Parse one function definition after its opening brace.
 * @ingroup native_compiler
 * @param name_off Function name offset.
 * @param name_len Function name length.
 */
static void cc_parse_function(int name_off, int name_len)
{
    int idx;
    int entry;
    int i;

    for (i = 0; i < g_param_count; i++) {
        if (!g_param_has_name[i]) {
            cc_fail("function definition needs parameter names", name_off);
            return;
        }
    }
    idx = cc_find_or_add_func(name_off, name_len);
    if (idx < 0) {
        return;
    }
    if (g_fn_defined[idx]) {
        cc_fail("duplicate function definition", name_off);
        return;
    }
    if (g_fn_params[idx] >= 0 && g_fn_params[idx] != g_param_count) {
        cc_fail("function parameter count mismatch", name_off);
        return;
    }
    g_fn_params[idx] = g_param_count;
    g_fn_defined[idx] = 1;
    entry = nc_position();
    g_fn_entry[idx] = entry;
    if (cc_out(NC_OP_FUNC_BEGIN, NC_CC_FRAME_BYTES) < 0) {
        return;
    }
    if (g_fn_stub[idx] >= 0) {
        nc_patch(g_fn_stub[idx], entry);
    }
    if (cc_span_eq(name_off, name_len, "main")) {
        g_main_index = idx;
        if (nc_set_main(entry) != NC_OK) {
            cc_fail(nc_error(), name_off);
            return;
        }
    }
    for (i = 0; i < g_param_count; i++) {
        cc_out(NC_OP_LOAD_ARG, i);
        cc_out(NC_OP_STORE_LOCAL, CC_LOCAL_OFFSET(i));
    }
    cc_clear_locals();
    for (i = 0; i < g_param_count; i++) {
        cc_add_local_at(g_param_name_off[i], g_param_name_len[i], 1, i);
    }
    g_local_slots = g_param_count;
    g_scope_depth = 0;
    cc_parse_block_body();
    if (!g_err) {
        cc_out(NC_OP_IMM, 0);
        cc_out(NC_OP_RET, 0);
    }
    cc_clear_locals();
}

/** @brief Parse the translation unit.
 * @ingroup native_compiler
 */
static void cc_parse_translation_unit(void)
{
    int name_off;
    int name_len;
    int saw_void;
    int idx;

    while (g_tok != T_EOF && !g_err) {
        if (g_tok == ';') {
            cc_lex_next();
            continue;
        }
        saw_void = 0;
        cc_skip_type_words(&saw_void);
        while (g_tok == '*') {
            cc_lex_next();
        }
        if (g_tok != T_IDENT) {
            cc_fail("expected function name", g_tok_pos);
            return;
        }
        name_off = g_tok_pos;
        name_len = g_tok_len;
        cc_lex_next();
        if (g_tok != '(') {
            cc_fail("only function definitions are supported", name_off);
            return;
        }
        cc_lex_next();
        cc_parse_params();
        cc_expect(')');
        if (g_err) {
            return;
        }
        if (g_tok == ';') {
            idx = cc_find_or_add_func(name_off, name_len);
            if (idx >= 0) {
                if (g_fn_defined[idx]) {
                    if (g_fn_params[idx] != g_param_count) {
                        cc_fail("prototype mismatch", name_off);
                    }
                } else {
                    g_fn_params[idx] = g_param_count;
                }
            }
            cc_lex_next();
            continue;
        }
        if (g_tok != '{') {
            cc_fail("expected function body", g_tok_pos);
            return;
        }
        cc_lex_next();
        cc_parse_function(name_off, name_len);
    }
}

/** @brief Parse a block body; the opening brace was already consumed.
 * @ingroup native_compiler
 */
static void cc_parse_block_body(void)
{
    g_scope_depth++;
    while (g_tok != '}' && g_tok != T_EOF && !g_err) {
        cc_parse_statement();
    }
    if (g_tok != '}') {
        cc_fail("expected closing brace", g_tok_pos);
        return;
    }
    cc_lex_next();
    cc_remove_locals(g_scope_depth);
    g_scope_depth--;
}

/** @brief Parse one statement.
 * @ingroup native_compiler
 */
static void cc_parse_statement(void)
{
    if (g_tok == '{') {
        cc_lex_next();
        cc_parse_block_body();
        return;
    }
    if (g_tok == ';') {
        cc_lex_next();
        return;
    }
    if (cc_tok_is("return")) {
        cc_parse_return();
        return;
    }
    if (cc_tok_is("if")) {
        cc_parse_if();
        return;
    }
    if (cc_tok_is("while")) {
        cc_parse_while();
        return;
    }
    if (cc_tok_is("break")) {
        cc_parse_break();
        return;
    }
    if (cc_tok_is("continue")) {
        cc_parse_continue();
        return;
    }
    if (cc_is_type_word()) {
        cc_parse_declaration();
        return;
    }
    cc_parse_assignment();
    cc_out(NC_OP_DROP, 0);
    cc_expect(';');
}

/** @brief Parse a local declaration.
 * @ingroup native_compiler
 */
static void cc_parse_declaration(void)
{
    int saw_void;
    int name_off;
    int name_len;
    int slot;

    saw_void = 0;
    cc_skip_type_words(&saw_void);
    while (1) {
        while (g_tok == '*') {
            cc_lex_next();
        }
        if (g_tok != T_IDENT) {
            cc_fail("expected variable name", g_tok_pos);
            return;
        }
        name_off = g_tok_pos;
        name_len = g_tok_len;
        cc_lex_next();
        if (g_tok == '[') {
            cc_fail("arrays are not supported", name_off);
            return;
        }
        slot = cc_add_local(name_off, name_len);
        if (slot < 0) {
            return;
        }
        if (g_tok == '=') {
            cc_lex_next();
            cc_parse_assignment();
            cc_out(NC_OP_STORE_LOCAL, CC_LOCAL_OFFSET(slot));
        } else {
            cc_out(NC_OP_IMM, 0);
            cc_out(NC_OP_STORE_LOCAL, CC_LOCAL_OFFSET(slot));
        }
        if (g_tok != ',') {
            break;
        }
        cc_lex_next();
    }
    cc_expect(';');
}

/** @brief Parse an if/else statement.
 * @ingroup native_compiler
 */
static void cc_parse_if(void)
{
    int jz;
    int jmp;

    cc_lex_next();
    cc_expect('(');
    cc_parse_assignment();
    cc_expect(')');
    jz = cc_out_jump(NC_OP_JZ);
    cc_parse_statement();
    if (cc_tok_is("else")) {
        cc_lex_next();
        jmp = cc_out_jump(NC_OP_JMP);
        if (jz >= 0) {
            nc_patch(jz, nc_position());
        }
        cc_parse_statement();
        if (jmp >= 0) {
            nc_patch(jmp, nc_position());
        }
    } else {
        if (jz >= 0) {
            nc_patch(jz, nc_position());
        }
    }
}

/** @brief Parse a while statement.
 * @ingroup native_compiler
 */
static void cc_parse_while(void)
{
    int start;
    int jz;
    int end;
    int d;
    int i;
    int base;

    cc_lex_next();
    cc_expect('(');
    start = nc_position();
    cc_parse_assignment();
    cc_expect(')');
    jz = cc_out_jump(NC_OP_JZ);
    if (g_loop_depth >= NC_MAX_LOOPS) {
        cc_fail("loops nested too deeply", g_tok_pos);
        return;
    }
    d = g_loop_depth;
    g_loop_depth++;
    g_loop_start[d] = start;
    g_loop_break_n[d] = 0;
    cc_parse_statement();
    cc_out(NC_OP_JMP, start);
    end = nc_position();
    if (jz >= 0) {
        nc_patch(jz, end);
    }
    base = d * NC_MAX_BREAKS;
    for (i = 0; i < g_loop_break_n[d]; i++) {
        nc_patch(g_loop_break_pos[base + i], end);
    }
    g_loop_depth--;
}

/** @brief Parse a return statement.
 * @ingroup native_compiler
 */
static void cc_parse_return(void)
{
    cc_lex_next();
    if (g_tok == ';') {
        cc_out(NC_OP_IMM, 0);
        cc_out(NC_OP_RET, 0);
        cc_lex_next();
        return;
    }
    cc_parse_assignment();
    cc_out(NC_OP_RET, 0);
    cc_expect(';');
}

/** @brief Parse a break statement.
 * @ingroup native_compiler
 */
static void cc_parse_break(void)
{
    int d;
    int pos;

    cc_lex_next();
    if (g_loop_depth <= 0) {
        cc_fail("break outside a loop", g_tok_pos);
        return;
    }
    d = g_loop_depth - 1;
    if (g_loop_break_n[d] >= NC_MAX_BREAKS) {
        cc_fail("too many break statements in one loop", g_tok_pos);
        return;
    }
    pos = cc_out_jump(NC_OP_JMP);
    g_loop_break_pos[d * NC_MAX_BREAKS + g_loop_break_n[d]] = pos;
    g_loop_break_n[d]++;
    cc_expect(';');
}

/** @brief Parse a continue statement.
 * @ingroup native_compiler
 */
static void cc_parse_continue(void)
{
    int d;

    cc_lex_next();
    if (g_loop_depth <= 0) {
        cc_fail("continue outside a loop", g_tok_pos);
        return;
    }
    d = g_loop_depth - 1;
    cc_out(NC_OP_JMP, g_loop_start[d]);
    cc_expect(';');
}

/** @brief Map an assignment operator to its arithmetic operation.
 * @ingroup native_compiler
 * @param tok Assignment token code.
 * @return NC_OP_* operation, or NC_OP_NOP when not a compound operator.
 */
static int cc_binary_op(int tok)
{
    if (tok == P_PLUS_EQ) {
        return NC_OP_ADD;
    }
    if (tok == P_MINUS_EQ) {
        return NC_OP_SUB;
    }
    if (tok == P_STAR_EQ) {
        return NC_OP_MUL;
    }
    if (tok == P_SLASH_EQ) {
        return NC_OP_DIV;
    }
    if (tok == P_PERCENT_EQ) {
        return NC_OP_REM;
    }
    if (tok == P_AMP_EQ) {
        return NC_OP_AND;
    }
    if (tok == P_PIPE_EQ) {
        return NC_OP_OR;
    }
    if (tok == P_CARET_EQ) {
        return NC_OP_XOR;
    }
    if (tok == P_SHL_EQ) {
        return NC_OP_SLL;
    }
    if (tok == P_SHR_EQ) {
        return NC_OP_SRA;
    }
    return NC_OP_NOP;
}

/** @brief Parse an assignment expression.
 * @ingroup native_compiler
 */
static void cc_parse_assignment(void)
{
    int slot;
    int op;

    cc_parse_conditional();
    if (g_tok == '=' || g_tok == P_PLUS_EQ || g_tok == P_MINUS_EQ ||
        g_tok == P_STAR_EQ || g_tok == P_SLASH_EQ || g_tok == P_PERCENT_EQ ||
        g_tok == P_AMP_EQ || g_tok == P_PIPE_EQ || g_tok == P_CARET_EQ ||
        g_tok == P_SHL_EQ || g_tok == P_SHR_EQ) {
        if (!g_is_lvalue) {
            cc_fail("assignment requires a local variable", g_tok_pos);
            return;
        }
        slot = g_lvalue_slot;
        op = g_tok;
        cc_lex_next();
        if (op == '=') {
            cc_out(NC_OP_DROP, 0);
            cc_parse_assignment();
            cc_out(NC_OP_DUP, 0);
            cc_out(NC_OP_STORE_LOCAL, CC_LOCAL_OFFSET(slot));
        } else {
            cc_parse_assignment();
            cc_out(cc_binary_op(op), 0);
            cc_out(NC_OP_DUP, 0);
            cc_out(NC_OP_STORE_LOCAL, CC_LOCAL_OFFSET(slot));
        }
        g_is_lvalue = 0;
    }
}

/** @brief Parse a conditional expression.
 * @ingroup native_compiler
 */
static void cc_parse_conditional(void)
{
    int jz;
    int jmp;

    cc_parse_logical_or();
    if (g_tok == '?') {
        cc_lex_next();
        jz = cc_out_jump(NC_OP_JZ);
        cc_parse_assignment();
        cc_expect(':');
        jmp = cc_out_jump(NC_OP_JMP);
        if (jz >= 0) {
            nc_patch(jz, nc_position());
        }
        cc_parse_conditional();
        if (jmp >= 0) {
            nc_patch(jmp, nc_position());
        }
        g_is_lvalue = 0;
    }
}

/** @brief Parse a logical-or expression.
 * @ingroup native_compiler
 */
static void cc_parse_logical_or(void)
{
    int jnz1;
    int jnz2;
    int jmp;

    cc_parse_logical_and();
    while (g_tok == P_OR_OR) {
        cc_lex_next();
        jnz1 = cc_out_jump(NC_OP_JNZ);
        cc_parse_logical_and();
        jnz2 = cc_out_jump(NC_OP_JNZ);
        cc_out(NC_OP_IMM, 0);
        jmp = cc_out_jump(NC_OP_JMP);
        if (jnz1 >= 0) {
            nc_patch(jnz1, nc_position());
        }
        if (jnz2 >= 0) {
            nc_patch(jnz2, nc_position());
        }
        cc_out(NC_OP_IMM, 1);
        if (jmp >= 0) {
            nc_patch(jmp, nc_position());
        }
        g_is_lvalue = 0;
    }
}

/** @brief Parse a logical-and expression.
 * @ingroup native_compiler
 */
static void cc_parse_logical_and(void)
{
    int jz1;
    int jz2;
    int jmp;

    cc_parse_bit_or();
    while (g_tok == P_AND_AND) {
        cc_lex_next();
        jz1 = cc_out_jump(NC_OP_JZ);
        cc_parse_bit_or();
        jz2 = cc_out_jump(NC_OP_JZ);
        cc_out(NC_OP_IMM, 1);
        jmp = cc_out_jump(NC_OP_JMP);
        if (jz1 >= 0) {
            nc_patch(jz1, nc_position());
        }
        if (jz2 >= 0) {
            nc_patch(jz2, nc_position());
        }
        cc_out(NC_OP_IMM, 0);
        if (jmp >= 0) {
            nc_patch(jmp, nc_position());
        }
        g_is_lvalue = 0;
    }
}

/** @brief Parse a bitwise-or expression.
 * @ingroup native_compiler
 */
static void cc_parse_bit_or(void)
{
    cc_parse_bit_xor();
    while (g_tok == '|') {
        cc_lex_next();
        cc_parse_bit_xor();
        cc_out(NC_OP_OR, 0);
        g_is_lvalue = 0;
    }
}

/** @brief Parse a bitwise-xor expression.
 * @ingroup native_compiler
 */
static void cc_parse_bit_xor(void)
{
    cc_parse_bit_and();
    while (g_tok == '^') {
        cc_lex_next();
        cc_parse_bit_and();
        cc_out(NC_OP_XOR, 0);
        g_is_lvalue = 0;
    }
}

/** @brief Parse a bitwise-and expression.
 * @ingroup native_compiler
 */
static void cc_parse_bit_and(void)
{
    cc_parse_equality();
    while (g_tok == '&') {
        cc_lex_next();
        cc_parse_equality();
        cc_out(NC_OP_AND, 0);
        g_is_lvalue = 0;
    }
}

/** @brief Parse an equality expression.
 * @ingroup native_compiler
 */
static void cc_parse_equality(void)
{
    int op;

    cc_parse_relational();
    while (g_tok == P_EQ || g_tok == P_NE) {
        if (g_tok == P_EQ) {
            op = NC_OP_EQ;
        } else {
            op = NC_OP_NE;
        }
        cc_lex_next();
        cc_parse_relational();
        cc_out(op, 0);
        g_is_lvalue = 0;
    }
}

/** @brief Parse a relational expression.
 * @ingroup native_compiler
 */
static void cc_parse_relational(void)
{
    int op;

    cc_parse_shift();
    while (g_tok == '<' || g_tok == '>' || g_tok == P_LE || g_tok == P_GE) {
        if (g_tok == '<') {
            op = NC_OP_LT;
        } else if (g_tok == '>') {
            op = NC_OP_GT;
        } else if (g_tok == P_LE) {
            op = NC_OP_LE;
        } else {
            op = NC_OP_GE;
        }
        cc_lex_next();
        cc_parse_shift();
        cc_out(op, 0);
        g_is_lvalue = 0;
    }
}

/** @brief Parse a shift expression.
 * @ingroup native_compiler
 */
static void cc_parse_shift(void)
{
    int op;

    cc_parse_additive();
    while (g_tok == P_SHL || g_tok == P_SHR) {
        if (g_tok == P_SHL) {
            op = NC_OP_SLL;
        } else {
            op = NC_OP_SRA;
        }
        cc_lex_next();
        cc_parse_additive();
        cc_out(op, 0);
        g_is_lvalue = 0;
    }
}

/** @brief Parse an additive expression.
 * @ingroup native_compiler
 */
static void cc_parse_additive(void)
{
    int op;

    cc_parse_multiplicative();
    while (g_tok == '+' || g_tok == '-') {
        if (g_tok == '+') {
            op = NC_OP_ADD;
        } else {
            op = NC_OP_SUB;
        }
        cc_lex_next();
        cc_parse_multiplicative();
        cc_out(op, 0);
        g_is_lvalue = 0;
    }
}

/** @brief Parse a multiplicative expression.
 * @ingroup native_compiler
 */
static void cc_parse_multiplicative(void)
{
    int op;

    cc_parse_unary();
    while (g_tok == '*' || g_tok == '/' || g_tok == '%') {
        if (g_tok == '*') {
            op = NC_OP_MUL;
        } else if (g_tok == '/') {
            op = NC_OP_DIV;
        } else {
            op = NC_OP_REM;
        }
        cc_lex_next();
        cc_parse_unary();
        cc_out(op, 0);
        g_is_lvalue = 0;
    }
}

/** @brief Parse a unary expression.
 * @ingroup native_compiler
 */
static void cc_parse_unary(void)
{
    int inc;
    int slot;

    if (g_tok == '+') {
        cc_lex_next();
        cc_parse_unary();
        g_is_lvalue = 0;
        return;
    }
    if (g_tok == '-') {
        cc_lex_next();
        cc_parse_unary();
        cc_out(NC_OP_NEG, 0);
        g_is_lvalue = 0;
        return;
    }
    if (g_tok == '!') {
        cc_lex_next();
        cc_parse_unary();
        cc_out(NC_OP_LNOT, 0);
        g_is_lvalue = 0;
        return;
    }
    if (g_tok == '~') {
        cc_lex_next();
        cc_parse_unary();
        cc_out(NC_OP_NOT, 0);
        g_is_lvalue = 0;
        return;
    }
    if (g_tok == P_INC || g_tok == P_DEC) {
        inc = (g_tok == P_INC);
        cc_lex_next();
        cc_parse_unary();
        if (!g_is_lvalue) {
            cc_fail("++/-- requires a local variable", g_tok_pos);
            return;
        }
        slot = g_lvalue_slot;
        cc_out(NC_OP_IMM, 1);
        if (inc) {
            cc_out(NC_OP_ADD, 0);
        } else {
            cc_out(NC_OP_SUB, 0);
        }
        cc_out(NC_OP_DUP, 0);
        cc_out(NC_OP_STORE_LOCAL, CC_LOCAL_OFFSET(slot));
        g_is_lvalue = 0;
        return;
    }
    cc_parse_postfix();
}

/** @brief Parse a postfix expression.
 * @ingroup native_compiler
 */
static void cc_parse_postfix(void)
{
    int inc;
    int slot;

    cc_parse_primary();
    while (g_tok == P_INC || g_tok == P_DEC) {
        if (!g_is_lvalue) {
            cc_fail("++/-- requires a local variable", g_tok_pos);
            return;
        }
        inc = (g_tok == P_INC);
        slot = g_lvalue_slot;
        cc_out(NC_OP_DUP, 0);
        cc_out(NC_OP_IMM, 1);
        if (inc) {
            cc_out(NC_OP_ADD, 0);
        } else {
            cc_out(NC_OP_SUB, 0);
        }
        cc_out(NC_OP_STORE_LOCAL, CC_LOCAL_OFFSET(slot));
        g_is_lvalue = 0;
        cc_lex_next();
    }
}

/** @brief Parse a call argument list and count the arguments.
 * @ingroup native_compiler
 * @param argc Destination for the argument count.
 */
static void cc_parse_call_args(int *argc)
{
    int n;

    n = 0;
    *argc = 0;
    if (g_tok != ')') {
        while (1) {
            cc_parse_assignment();
            n++;
            *argc = n;
            if (g_err) {
                return;
            }
            if (n > NC_MAX_PARAMS) {
                cc_fail("too many call arguments", g_tok_pos);
                return;
            }
            if (g_tok != ',') {
                break;
            }
            cc_lex_next();
        }
    }
    *argc = n;
}

/** @brief Parse and emit a function call.
 * @ingroup native_compiler
 * @param name_off Callee name offset.
 * @param name_len Callee name length.
 */
static void cc_parse_call(int name_off, int name_len)
{
    int argc;
    int idx;
    int target;

    cc_parse_call_args(&argc);
    cc_expect(')');
    if (g_err) {
        return;
    }
    idx = cc_find_or_add_func(name_off, name_len);
    if (idx < 0) {
        return;
    }
    if (g_fn_params[idx] < 0) {
        g_fn_params[idx] = argc;
    } else if (g_fn_params[idx] != argc) {
        cc_fail("argument count mismatch", name_off);
        return;
    }
    if (g_fn_entry[idx] >= 0) {
        target = g_fn_entry[idx];
    } else {
        target = cc_get_stub(idx);
    }
    if (target < 0) {
        return;
    }
    if (nc_call(target, argc) < 0) {
        cc_fail(nc_error(), name_off);
        return;
    }
    g_is_lvalue = 0;
}

/** @brief Parse a primary expression.
 * @ingroup native_compiler
 */
static void cc_parse_primary(void)
{
    int name_off;
    int name_len;
    int slot;

    if (g_tok == T_NUMBER || g_tok == T_CHAR) {
        cc_out(NC_OP_IMM, g_tok_val);
        cc_lex_next();
        g_is_lvalue = 0;
        return;
    }
    if (g_tok == T_STRING) {
        cc_out(NC_OP_LEA_DATA, g_tok_val);
        cc_lex_next();
        g_is_lvalue = 0;
        return;
    }
    if (g_tok == '(') {
        cc_lex_next();
        cc_parse_assignment();
        cc_expect(')');
        return;
    }
    if (g_tok == T_IDENT) {
        name_off = g_tok_pos;
        name_len = g_tok_len;
        cc_lex_next();
        if (g_tok == '(') {
            cc_lex_next();
            cc_parse_call(name_off, name_len);
            return;
        }
        slot = cc_find_local(name_off, name_len);
        if (slot < 0) {
            cc_fail("unknown local variable", name_off);
            return;
        }
        cc_out(NC_OP_LOAD_LOCAL, CC_LOCAL_OFFSET(slot));
        g_is_lvalue = 1;
        g_lvalue_slot = slot;
        return;
    }
    cc_fail("expected expression", g_tok_pos);
}

/** @brief Reset all front-end state before a compile.
 * @ingroup native_compiler
 */
static void cc_reset(void)
{
    int i;

    g_src = 0;
    g_src_len = 0;
    g_pos = 0;
    g_tok = T_EOF;
    g_tok_pos = 0;
    g_tok_len = 0;
    g_tok_val = 0;
    g_err = 0;
    g_err_pos = 0;
    g_err_msg = "";
    g_fn_count = 0;
    g_main_index = -1;
    for (i = 0; i < NC_MAX_FUNCS; i++) {
        g_fn_name_off[i] = 0;
        g_fn_name_len[i] = 0;
        g_fn_params[i] = -1;
        g_fn_defined[i] = 0;
        g_fn_entry[i] = -1;
        g_fn_stub[i] = -1;
        g_fn_builtin[i] = 0;
    }
    g_lc_count = 0;
    g_local_slots = 0;
    g_scope_depth = 0;
    for (i = 0; i < NC_MAX_LOCALS; i++) {
        g_lc_name_off[i] = 0;
        g_lc_name_len[i] = 0;
        g_lc_slot[i] = 0;
        g_lc_depth[i] = 0;
    }
    g_loop_depth = 0;
    for (i = 0; i < NC_MAX_LOOPS; i++) {
        g_loop_start[i] = 0;
        g_loop_break_n[i] = 0;
    }
    for (i = 0; i < NC_MAX_LOOPS * NC_MAX_BREAKS; i++) {
        g_loop_break_pos[i] = 0;
    }
    g_is_lvalue = 0;
    g_lvalue_slot = -1;
    g_param_count = 0;
    for (i = 0; i < NC_MAX_PARAMS; i++) {
        g_param_name_off[i] = 0;
        g_param_name_len[i] = 0;
        g_param_has_name[i] = 0;
    }
}

/** @brief Compile one C translation unit and drive the native emitter.
 * @ingroup native_compiler
 */
int nc_compile(const char *source, int length)
{
    cc_reset();
    if (source == 0) {
        cc_fail("null source", 0);
        return -1;
    }
    if (length < 0) {
        length = 0;
    }
    g_src = source;
    g_src_len = length;
    g_pos = 0;
    if (nc_position() == 0) {
        if (nc_begin() != NC_OK) {
            cc_fail(nc_error(), 0);
            return -1;
        }
    }
    cc_lex_next();
    cc_parse_translation_unit();
    if (!g_err) {
        cc_resolve_stubs();
    }
    if (!g_err) {
        if (g_main_index < 0 || !g_fn_defined[g_main_index]) {
            cc_fail("missing main function", 0);
        }
    }
    if (g_err) {
        return -1;
    }
    return 0;
}

/** @brief Whether the most recent nc_compile() failed.
 * @ingroup native_compiler
 */
int nc_compile_error(void)
{
    return g_err;
}

/** @brief Byte offset of the most recent front-end error.
 * @ingroup native_compiler
 */
int nc_compile_error_offset(void)
{
    return g_err_pos;
}

/** @brief Human-readable text for the most recent front-end error.
 * @ingroup native_compiler
 */
const char *nc_compile_error_message(void)
{
    return g_err_msg;
}
