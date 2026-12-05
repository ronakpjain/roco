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

/* Parser limits for a single translation unit. */
#define NC_MAX_FUNCS NC_CC_MAX_FUNCS
#define NC_MAX_LOCALS NC_CC_MAX_LOCALS
#define NC_MAX_GLOBALS 96
#define NC_MAX_PARAMS NC_CC_MAX_PARAMS
#define NC_MAX_LOOPS 8
#define NC_MAX_BREAKS 8

/* Add one pointer step per level of indirection. The low bits retain the
   scalar type, so reducing a pointer by one step gives its element type. */
#define TYPE_VOID 0
#define TYPE_CHAR 1
#define TYPE_UCHAR 2
#define TYPE_SHORT 3
#define TYPE_USHORT 4
#define TYPE_INT 5
#define TYPE_UINT 6
#define TYPE_PTR 8
#define TYPE_QUALIFIER -2
#define TYPE_SIGNED -3
#define TYPE_UNSIGNED -4

/* Decoded string literal buffer, including the terminating NUL. */
static char g_str_buf[NC_CC_STRING_MAX];
static int g_str_len;
static int g_lex_dry;

/* Lexer state.  The source is caller-owned and not modified. */
static const char *g_src;
static int g_src_len;
static int g_pos;
static int g_tok;
static int g_tok_pos;
static int g_tok_len;
static int g_tok_val;
static int g_tok_unsigned;

/* Front-end error state. */
static int g_err;
static int g_err_pos;
static const char *g_err_msg;

/* Kernel mode selects absolute template symbols instead of host builtins. */
static int g_kernel_mode;
static const char *g_symbols;
static int g_kernel_entry_mask;

/* Function symbols.  A negative entry or stub means "not yet placed". */
static int g_fn_count;
static int g_fn_name_off[NC_MAX_FUNCS];
static int g_fn_name_len[NC_MAX_FUNCS];
static int g_fn_params[NC_MAX_FUNCS];
static int g_fn_defined[NC_MAX_FUNCS];
static int g_fn_entry[NC_MAX_FUNCS];
static int g_fn_stub[NC_MAX_FUNCS];
static int g_fn_builtin[NC_MAX_FUNCS];
static int g_fn_type[NC_MAX_FUNCS];
static int g_main_index;

/* Local symbols are dropped when their lexical scope ends. */
static int g_lc_count;
static int g_lc_name_off[NC_MAX_LOCALS];
static int g_lc_name_len[NC_MAX_LOCALS];
static int g_lc_offset[NC_MAX_LOCALS];
static int g_lc_type[NC_MAX_LOCALS];
static int g_lc_elements[NC_MAX_LOCALS];
static int g_lc_cols[NC_MAX_LOCALS];
static int g_lc_size[NC_MAX_LOCALS];
static int g_lc_depth[NC_MAX_LOCALS];
static int g_local_bytes;
static int g_scope_depth;

static int g_object_count;
static int g_object_name_off[NC_MAX_GLOBALS];
static int g_object_name_len[NC_MAX_GLOBALS];
static int g_object_offset[NC_MAX_GLOBALS];
static int g_object_addr[NC_MAX_GLOBALS];
static int g_object_type[NC_MAX_GLOBALS];
static int g_object_elements[NC_MAX_GLOBALS];
static int g_object_cols[NC_MAX_GLOBALS];
static int g_object_extern[NC_MAX_GLOBALS];

/* Loop nesting for break and continue. */
static int g_loop_depth;
static int g_loop_start[NC_MAX_LOOPS];
static int g_loop_break_n[NC_MAX_LOOPS];
static int g_loop_break_pos[NC_MAX_LOOPS * NC_MAX_BREAKS];

/* The expression stack's top is either a value or an lvalue address. */
static int g_expr_type;
static int g_expr_lvalue;
static int g_expr_count;
static int g_expr_cols;

/* Set while consuming declaration specifiers; `extern` objects are not
 * allocated and are addressed through the kernel template symbol table. */
static int g_extern_decl;

/* Parameter names collected while parsing a function declarator. */
static int g_param_count;
static int g_param_name_off[NC_MAX_PARAMS];
static int g_param_name_len[NC_MAX_PARAMS];
static int g_param_has_name[NC_MAX_PARAMS];
static int g_param_type[NC_MAX_PARAMS];

/* Forward declarations.  Each definition below carries its Doxygen block. */
static void cc_fail(const char *msg, int pos);
static void cc_lex_next(void);
static void cc_lex_save(int *state);
static void cc_lex_restore(const int *state);
static void cc_parse_translation_unit(void);
static void cc_parse_params(void);
static void cc_parse_block_body(void);
static void cc_parse_statement(void);
static void cc_parse_declaration(void);
static void cc_parse_if(void);
static void cc_parse_while(void);
static void cc_parse_for(void);
static void cc_parse_do(void);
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

/** @brief Look up an absolute address in the kernel template symbol table.
 * @ingroup native_compiler
 * @param off Name offset in the source.
 * @param len Name length.
 * @param address Receives the byte address when the name is present.
 * @return 1 when found, else 0.
 *
 * The table is a NUL-terminated sequence of `name 8hexadecimaldigits\n`
 * records.  It is scanned in place, so the frontend holds no copy and uses
 * no memory proportional to the platform image.
 */
static int cc_symbol_address(int off, int len, unsigned *address)
{
    const char *p;
    unsigned value;
    int i;
    int d;
    int match;

    p = g_symbols;
    if (p == 0 || len <= 0) {
        return 0;
    }
    while (*p != 0) {
        match = 1;
        for (i = 0; i < len; i++) {
            if (p[i] == 0 || p[i] == ' ' || p[i] == '\n' ||
                p[i] != g_src[off + i]) {
                match = 0;
                break;
            }
        }
        if (match && p[len] == ' ') {
            p += len + 1;
            value = 0;
            for (i = 0; i < 8; i++) {
                d = cc_hex_value((unsigned char)p[i]);
                if (d < 0) {
                    value = 0;
                    match = 0;
                    break;
                }
                value = (value << 4) | (unsigned)d;
            }
            if (match) {
                *address = value;
                return 1;
            }
        }
        while (*p != 0 && *p != '\n') {
            p++;
        }
        if (*p == '\n') {
            p++;
        }
    }
    return 0;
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
 * Decimal and hexadecimal forms are accepted. The u/U suffix marks unsigned
 * arithmetic; long and int both have 32 bits on this target.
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
            if (c == 'u' || c == 'U')
                g_tok_unsigned = 1;
            g_pos++;
            continue;
        }
        break;
    }
    g_tok = T_NUMBER;
    g_tok_val = (int)v;
    if (v > 0x7fffffffu)
        g_tok_unsigned = 1;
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
    g_str_len = n;
    g_tok = T_STRING;
    if (g_lex_dry) {
        g_tok_val = 0;
        return;
    }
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
    g_tok_unsigned = 0;
    g_str_len = 0;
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
    if (g_kernel_mode) {
        return 0;
    }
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
    if (cc_span_eq(off, len, "read"))
        return NC_BUILTIN_READ;
    if (cc_span_eq(off, len, "open"))
        return NC_BUILTIN_OPEN;
    if (cc_span_eq(off, len, "close"))
        return NC_BUILTIN_CLOSE;
    if (cc_span_eq(off, len, "seek"))
        return NC_BUILTIN_SEEK;
    if (cc_span_eq(off, len, "stat"))
        return NC_BUILTIN_STAT;
    if (cc_span_eq(off, len, "fstat"))
        return NC_BUILTIN_FSTAT;
    if (cc_span_eq(off, len, "mkdir"))
        return NC_BUILTIN_MKDIR;
    if (cc_span_eq(off, len, "rmdir"))
        return NC_BUILTIN_RMDIR;
    if (cc_span_eq(off, len, "unlink"))
        return NC_BUILTIN_UNLINK;
    if (cc_span_eq(off, len, "uptime"))
        return NC_BUILTIN_UPTIME;
    if (cc_span_eq(off, len, "getpid"))
        return NC_BUILTIN_GETPID;
    if (cc_span_eq(off, len, "replace_file"))
        return NC_BUILTIN_REPLACE_FILE;
    if (cc_span_eq(off, len, "yield"))
        return NC_BUILTIN_YIELD;
    if (cc_span_eq(off, len, "sbrk"))
        return NC_BUILTIN_SBRK;
    return 0;
}

/** @brief Return the expected argument count of a builtin.
 * @ingroup native_compiler
 * @param id NC_BUILTIN_* id.
 * @return Argument count, or -1 when unknown.
 */
static int cc_builtin_arity(int id)
{
    if (id == NC_BUILTIN_WRITE || id == NC_BUILTIN_READ || id == NC_BUILTIN_SEEK)
        return 3;
    if (id == NC_BUILTIN_OPEN || id == NC_BUILTIN_STAT || id == NC_BUILTIN_FSTAT ||
        id == NC_BUILTIN_REPLACE_FILE)
        return 2;
    if (id == NC_BUILTIN_EXIT || id == NC_BUILTIN_PUTCHAR || id == NC_BUILTIN_PUTS ||
        id == NC_BUILTIN_CLOSE || id == NC_BUILTIN_MKDIR || id == NC_BUILTIN_RMDIR ||
        id == NC_BUILTIN_UNLINK || id == NC_BUILTIN_SBRK)
        return 1;
    if (id == NC_BUILTIN_UPTIME || id == NC_BUILTIN_GETPID || id == NC_BUILTIN_YIELD)
        return 0;
    return -1;
}

/** @brief Map a kernel function name to its nc_set_kernel_entry() slot.
 * @ingroup native_compiler
 * @param off Name offset in the source.
 * @param len Name length.
 * @return Slot 0 through 4, or -1 when the name is not a kernel entry.
 */
static int cc_kernel_entry_slot(int off, int len)
{
    if (cc_span_eq(off, len, "kernel_init"))
        return NC_CC_KERNEL_INIT;
    if (cc_span_eq(off, len, "supervisor_main"))
        return NC_CC_KERNEL_SUPERVISOR;
    if (cc_span_eq(off, len, "supervisor_trap"))
        return NC_CC_KERNEL_TRAP;
    if (cc_span_eq(off, len, "machine_fatal"))
        return NC_CC_KERNEL_FATAL;
    if (cc_span_eq(off, len, "worker_loop"))
        return NC_CC_KERNEL_WORKER;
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
    g_fn_type[i] = TYPE_INT;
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

/** Return the declared result type, or int for an implicit call. */
static int cc_function_type(int off, int len)
{
    int index = cc_find_func(off, len);
    return index < 0 ? TYPE_INT : g_fn_type[index];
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
    unsigned address;

    for (i = 0; i < g_fn_count; i++) {
        if (g_fn_stub[i] < 0 || g_fn_defined[i]) {
            continue;
        }
        if (g_kernel_mode) {
            if (!cc_symbol_address(g_fn_name_off[i], g_fn_name_len[i], &address)) {
                cc_fail("undefined function", g_fn_name_off[i]);
                continue;
            }
            if (nc_patch_kernel_call(g_fn_stub[i], address) != NC_OK) {
                cc_fail(nc_error(), g_fn_name_off[i]);
            }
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

/** @brief Find an object by name, preferring the innermost lexical scope.
 * @ingroup native_compiler
 * @param off Name offset.
 * @param len Name length.
 * @return Local table index, -2 minus a global index, or -1 when not found.
 */
static int cc_find_object(int off, int len)
{
    int i;

    for (i = g_lc_count - 1; i >= 0; i--) {
        if (cc_span_eq_span(g_lc_name_off[i], g_lc_name_len[i], off, len)) {
            return i;
        }
    }
    for (i = g_object_count - 1; i >= 0; --i) {
        if (cc_span_eq_span(g_object_name_off[i], g_object_name_len[i], off, len))
            return -i - 2;
    }
    return -1;
}

/** Return the byte size of a scalar or pointer on RV32. */
static int cc_type_size(int type)
{
    if (type == TYPE_CHAR || type == TYPE_UCHAR)
        return 1;
    if (type == TYPE_SHORT || type == TYPE_USHORT)
        return 2;
    return 4;
}

/** Return a symbol's scalar type, or its element type for an array. */
static int cc_object_type(int id)
{
    return id >= 0 ? g_lc_type[id] : g_object_type[-id - 2];
}

/** Return zero for scalar objects or the number of array elements. */
static int cc_object_count(int id)
{
    return id >= 0 ? g_lc_elements[id] : g_object_elements[-id - 2];
}

/** Return zero for non-arrays or the inner dimension of a 2-D array. */
static int cc_object_cols(int id)
{
    return id >= 0 ? g_lc_cols[id] : g_object_cols[-id - 2];
}

/** Emit the address of an object in the stack frame or data section. */
static void cc_emit_object_addr(int id)
{
    if (id >= 0) {
        cc_out(NC_OP_LEA_LOCAL, g_lc_offset[id]);
    } else if (g_object_extern[-id - 2]) {
        cc_out(NC_OP_IMM, g_object_addr[-id - 2]);
    } else {
        cc_out(NC_OP_LEA_DATA, g_object_offset[-id - 2]);
    }
}

/** Allocate a local and add its symbol at the requested scope depth. */
static int cc_add_local(int off, int len, int depth, int type, int elements,
                        int cols)
{
    int size = cc_type_size(type);
    int i;

    if (elements > 0) {
        if (elements > NC_CC_FRAME_BYTES / size) {
            cc_fail("local array is too large", off);
            return -1;
        }
        size *= elements;
    }
    size = (size + 3) & ~3;
    if (g_lc_count >= NC_MAX_LOCALS || g_local_bytes + size > NC_CC_FRAME_BYTES) {
        cc_fail("function locals exceed the frame limit", off);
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
    g_local_bytes += size;
    g_lc_offset[i] = g_local_bytes - 4;
    g_lc_type[i] = type;
    g_lc_elements[i] = elements;
    g_lc_cols[i] = cols;
    g_lc_size[i] = size;
    g_lc_depth[i] = depth;
    return i;
}

/** @brief Remove locals declared at a scope depth.
 * @ingroup native_compiler
 * @param depth Scope depth being left.
 *
 * Locals are allocated in declaration order, so the removed entries are the
 * tail of the table.  Releasing their bytes lets sibling branches and later
 * blocks reuse the same frame slots; this matters for kernel functions with
 * a 96-byte path buffer in each arm of a long else-if chain.
 */
static void cc_remove_locals(int depth)
{
    while (g_lc_count > 0 && g_lc_depth[g_lc_count - 1] >= depth) {
        g_lc_count--;
        g_local_bytes -= g_lc_size[g_lc_count];
    }
}

/** @brief Clear the entire local table for a new function.
 * @ingroup native_compiler
 */
static void cc_clear_locals(void)
{
    g_lc_count = 0;
    g_local_bytes = 0;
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

/** Classify the current declaration token, returning -1 for other tokens. */
static int cc_type_word(void)
{
    if (cc_tok_is("int") || cc_tok_is("long"))
        return TYPE_INT;
    if (cc_tok_is("void"))
        return TYPE_VOID;
    if (cc_tok_is("char"))
        return TYPE_CHAR;
    if (cc_tok_is("short"))
        return TYPE_SHORT;
    if (cc_tok_is("signed"))
        return TYPE_SIGNED;
    if (cc_tok_is("unsigned"))
        return TYPE_UNSIGNED;
    if (cc_tok_is("const") || cc_tok_is("volatile") || cc_tok_is("static") ||
        cc_tok_is("extern") || cc_tok_is("restrict"))
        return TYPE_QUALIFIER;
    return -1;
}

/** Return whether the token begins a supported declaration. */
static int cc_is_type_word(void)
{
    return cc_type_word() != -1;
}

/** Consume the shared base type of a declaration, before any pointer stars. */
static int cc_parse_base_type(void)
{
    int type = -1;
    int sign = 0;
    int word = cc_type_word();
    g_extern_decl = 0;
    while (word != -1) {
        if (word == TYPE_UNSIGNED || word == TYPE_SIGNED)
            sign = word;
        else if (word == TYPE_QUALIFIER && cc_tok_is("extern"))
            g_extern_decl = 1;
        else if (word >= 0 && (type < 0 || word != TYPE_INT))
            type = word;
        cc_lex_next();
        word = cc_type_word();
    }
    if (type < 0)
        type = sign == 0 ? -1 : TYPE_INT;
    if (sign == TYPE_UNSIGNED && type > TYPE_VOID)
        ++type;
    return type;
}

/** Add the pointer levels and qualifiers from one declarator. */
static int cc_parse_pointers(int type)
{
    while (g_tok == '*') {
        type += TYPE_PTR;
        cc_lex_next();
        while (cc_tok_is("const") || cc_tok_is("volatile") || cc_tok_is("restrict"))
            cc_lex_next();
    }
    return type;
}

/** Parse a type name as used by a cast or sizeof. */
static int cc_parse_type(void)
{
    int base = cc_parse_base_type();
    return base < 0 ? -1 : cc_parse_pointers(base);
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
    g_param_count = 0;
    if (g_tok == ')')
        return;
    for (;;) {
        int type = cc_parse_type();
        int i = g_param_count;
        if (type == TYPE_VOID && i == 0 && g_tok == ')')
            return;
        if (type <= TYPE_VOID) {
            cc_fail("expected parameter type", g_tok_pos);
            return;
        }
        if (i == NC_MAX_PARAMS) {
            cc_fail("too many parameters", g_tok_pos);
            return;
        }
        g_param_has_name[i] = g_tok == T_IDENT;
        if (g_tok == T_IDENT) {
            g_param_name_off[i] = g_tok_pos;
            g_param_name_len[i] = g_tok_len;
            cc_lex_next();
        }
        if (g_tok == '[') {
            type += TYPE_PTR;
            cc_skip_array_suffix();
        }
        g_param_type[i] = type;
        g_param_count++;
        if (g_tok != ',')
            return;
        cc_lex_next();
    }
}

/** @brief Parse one function definition after its opening brace.
 * @ingroup native_compiler
 * @param name_off Function name offset.
 * @param name_len Function name length.
 * @param result_type Declared return type.
 */
static void cc_parse_function(int name_off, int name_len, int result_type)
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
        if (!g_kernel_mode) {
            cc_fail("function parameter count mismatch", name_off);
            return;
        }
        /* A kernel translation unit may carry a userspace prototype for a
         * name that kernel.c defines with a wider internal signature.  The
         * definition is authoritative in kernel mode; user mode keeps the
         * strict declaration check. */
    }
    g_fn_params[idx] = g_param_count;
    g_fn_type[idx] = result_type;
    g_fn_defined[idx] = 1;
    entry = nc_position();
    g_fn_entry[idx] = entry;
    if (cc_out(NC_OP_FUNC_BEGIN, NC_CC_FRAME_BYTES) < 0) {
        return;
    }
    if (g_fn_stub[idx] >= 0) {
        nc_patch(g_fn_stub[idx], entry);
    }
    if (g_kernel_mode) {
        int slot = cc_kernel_entry_slot(name_off, name_len);
        if (slot >= 0) {
            if (nc_set_kernel_entry(slot, entry) != NC_OK) {
                cc_fail(nc_error(), name_off);
                return;
            }
            g_kernel_entry_mask |= 1 << slot;
        }
    } else if (cc_span_eq(name_off, name_len, "main")) {
        g_main_index = idx;
        if (nc_set_main(entry) != NC_OK) {
            cc_fail(nc_error(), name_off);
            return;
        }
    }
    cc_clear_locals();
    for (i = 0; i < g_param_count; i++) {
        int id = cc_add_local(g_param_name_off[i], g_param_name_len[i],
                              1, g_param_type[i], 0, 0);
        if (id < 0)
            return;
        cc_out(NC_OP_LOAD_ARG, i);
        cc_out(NC_OP_STORE_LOCAL, g_lc_offset[id]);
    }
    g_scope_depth = 0;
    cc_parse_block_body();
    if (!g_err) {
        cc_out(NC_OP_IMM, 0);
        cc_out(NC_OP_RET, 0);
    }
    cc_clear_locals();
}

static int cc_constant_sum(void);

/** Parse a signed literal or a parenthesized constant. */
static int cc_constant_atom(void)
{
    int value;
    int sign = 1;
    if (g_tok == '-' || g_tok == '+') {
        if (g_tok == '-')
            sign = -1;
        cc_lex_next();
    }
    if (g_tok == '(') {
        cc_lex_next();
        value = cc_constant_sum();
        cc_expect(')');
    } else if (g_tok == T_NUMBER || g_tok == T_CHAR) {
        value = g_tok_val;
        cc_lex_next();
    } else {
        cc_fail("expected an integer constant", g_tok_pos);
        return 0;
    }
    return (int)((unsigned)sign * (unsigned)value);
}

/** Parse a constant product used in array lengths and static initializers. */
static int cc_constant_product(void)
{
    int value = cc_constant_atom();
    while ((g_tok == '*' || g_tok == '/' || g_tok == '%') && !g_err) {
        int op = g_tok;
        int right;
        cc_lex_next();
        right = cc_constant_atom();
        if (op == '*') {
            value = (int)((unsigned)value * (unsigned)right);
        } else if (right == 0) {
            cc_fail("division by zero in constant expression", g_tok_pos);
            return 0;
        } else if (op == '/') {
            value = value / right;
        } else {
            value = value % right;
        }
    }
    return value;
}

/** Evaluate the arithmetic needed by fixed array bounds. */
static int cc_constant_sum(void)
{
    int value = cc_constant_product();
    while ((g_tok == '+' || g_tok == '-') && !g_err) {
        int op = g_tok;
        int right;
        cc_lex_next();
        right = cc_constant_product();
        if (op == '+')
            value = (int)((unsigned)value + (unsigned)right);
        else
            value = (int)((unsigned)value - (unsigned)right);
    }
    return value;
}

/** Parse zero, one, or two array bounds for a declarator.
 * @param rows Receives the outer bound, -1 when `[]`, or 0 when absent.
 * @param cols Receives the inner bound, or 0 when absent.
 */
static void cc_parse_array_dims(int *rows, int *cols)
{
    *rows = 0;
    *cols = 0;
    if (g_tok != '[') {
        return;
    }
    cc_lex_next();
    if (g_tok == ']') {
        *rows = -1;
        cc_lex_next();
    } else {
        *rows = cc_constant_sum();
        if (*rows <= 0) {
            cc_fail("array length must be positive", g_tok_pos);
        }
        cc_expect(']');
    }
    if (g_tok == '[') {
        cc_lex_next();
        if (g_tok == ']') {
            cc_fail("inner array bound is required", g_tok_pos);
            return;
        }
        *cols = cc_constant_sum();
        if (*cols <= 0) {
            cc_fail("array length must be positive", g_tok_pos);
        }
        cc_expect(']');
    }
    if (g_tok == '[') {
        cc_fail("arrays with more than two dimensions are not supported",
                g_tok_pos);
    }
}

/** Count a flat brace initializer without emitting string data.
 * @return Number of initializer elements.
 *
 * The real parse follows immediately, so the string table grows only once.
 * Nested braces are rejected; the kernel and filesystem use a single flat
 * list for string pointers and integer tables.
 */
static int cc_count_initializer(void)
{
    int state[6];
    int count = 0;

    if (g_tok != '{') {
        return 0;
    }
    cc_lex_save(state);
    g_lex_dry = 1;
    cc_lex_next();
    while (!g_err && g_tok != '}' && g_tok != T_EOF) {
        if (g_tok == '{') {
            cc_fail("nested initializers are not supported", g_tok_pos);
            break;
        }
        count++;
        while (!g_err && g_tok != ',' && g_tok != '}' && g_tok != T_EOF) {
            cc_lex_next();
        }
        if (g_tok == ',') {
            cc_lex_next();
            continue;
        }
        break;
    }
    g_lex_dry = 0;
    cc_lex_restore(state);
    g_str_len = 0;
    return count;
}

/** Parse one constant or string value from an initializer list.
 * @param is_string Receives 1 for a string literal, else 0.
 * @return Integer constant, or the string's data offset.
 */
static int cc_parse_init_value(int *is_string)
{
    int value;

    if (g_tok == T_STRING) {
        *is_string = 1;
        value = g_tok_val;
        cc_lex_next();
        return value;
    }
    *is_string = 0;
    value = cc_constant_sum();
    return value;
}

/** Store one initializer value in the emitted data stream. */
static void cc_patch_init(int offset, int size, int is_string, int value)
{
    if (is_string) {
        if (size != 4) {
            cc_fail("string initializer requires a pointer", 0);
            return;
        }
        if (nc_data_word_at(offset, (unsigned)(nc_data_base() + value))
                != NC_OK) {
            cc_fail(nc_error(), 0);
        }
        return;
    }
    if (nc_data_value_at(offset, size, (unsigned)value) != NC_OK) {
        cc_fail(nc_error(), 0);
    }
}

/** Allocate and register a file-scope object. */
static void cc_define_global(int off, int len, int type, int is_extern)
{
    int rows;
    int cols;
    int size;
    int total;
    int index;
    int data_offset;
    int has_init;
    int i;
    int is_string;
    int value;
    unsigned address;

    cc_parse_array_dims(&rows, &cols);
    if (g_err)
        return;
    size = cc_type_size(type);
    if (type == TYPE_VOID) {
        cc_fail("invalid global object", off);
        return;
    }
    if (is_extern && g_tok == '=') {
        cc_fail("extern object cannot have an initializer", off);
        return;
    }
    has_init = g_tok == '=';
    if (has_init) {
        cc_lex_next();
    }
    if (rows < 0) {
        if (!has_init) {
            cc_fail("array length is required", off);
            return;
        }
        if (g_tok == '{') {
            rows = cc_count_initializer();
        } else if (g_tok == T_STRING && cols == 0 &&
                   (type == TYPE_CHAR || type == TYPE_UCHAR)) {
            rows = g_str_len + 1;
        } else {
            cc_fail("array length is required", off);
            return;
        }
        if (rows <= 0 || g_err) {
            cc_fail("array length must be positive", off);
            return;
        }
    }
    total = rows == 0 ? 1 : rows;
    if (cols > 0) {
        if (rows > 0x1000000 / cols) {
            cc_fail("global object is too large", off);
            return;
        }
        total = rows * cols;
    }
    if (g_object_count >= NC_MAX_GLOBALS) {
        cc_fail("too many global objects", off);
        return;
    }
    index = g_object_count;
    if (cc_find_object(off, len) != -1) {
        if (is_extern) {
            return;
        }
        cc_fail("duplicate global object", off);
        return;
    }
    if (is_extern) {
        if (!cc_symbol_address(off, len, &address)) {
            cc_fail("unknown external symbol", off);
            return;
        }
        g_object_name_off[index] = off;
        g_object_name_len[index] = len;
        g_object_offset[index] = -1;
        g_object_addr[index] = (int)address;
        g_object_type[index] = type;
        g_object_elements[index] = rows == 0 ? 0 : total;
        g_object_cols[index] = cols;
        g_object_extern[index] = 1;
        ++g_object_count;
        return;
    }
    if (rows != 0 && total > 65536 / size) {
        cc_fail("global object is too large", off);
        return;
    }
    if (rows == 0) {
        data_offset = nc_data_alloc(size, size);
        if (data_offset < 0) {
            cc_fail(nc_error(), off);
            return;
        }
        if (has_init) {
            value = cc_parse_init_value(&is_string);
            if (!g_err) {
                cc_patch_init(data_offset, size, is_string, value);
            }
        }
    } else if (has_init && g_tok == T_STRING) {
        if (cols != 0 || (type != TYPE_CHAR && type != TYPE_UCHAR)) {
            cc_fail("string initializer requires a character array", off);
            return;
        }
        if (total < g_str_len) {
            cc_fail("initializer string is too long", off);
            return;
        }
        data_offset = nc_data_alloc(total, 1);
        if (data_offset < 0) {
            cc_fail(nc_error(), off);
            return;
        }
        for (i = 0; i < total && i <= g_str_len && !g_err; i++) {
            if (nc_data_value_at(data_offset + i, 1,
                                 (unsigned char)g_str_buf[i]) != NC_OK) {
                cc_fail(nc_error(), off);
            }
        }
        cc_lex_next();
    } else {
        data_offset = nc_data_alloc(total * size, size);
        if (data_offset < 0) {
            cc_fail(nc_error(), off);
            return;
        }
        if (has_init) {
            if (g_tok != '{') {
                cc_fail("expected an initializer list", g_tok_pos);
                return;
            }
            cc_lex_next();
            i = 0;
            while (g_tok != '}' && g_tok != T_EOF && !g_err) {
                if (g_tok == '{') {
                    cc_fail("nested initializers are not supported", g_tok_pos);
                    break;
                }
                if (i >= total) {
                    cc_fail("too many initializers", g_tok_pos);
                    break;
                }
                value = cc_parse_init_value(&is_string);
                if (!g_err) {
                    if (is_string && type < TYPE_PTR) {
                        cc_fail("string initializer requires a pointer",
                                g_tok_pos);
                    } else {
                        cc_patch_init(data_offset + i * size, size, is_string,
                                      value);
                    }
                }
                i++;
                if (g_tok != ',') {
                    break;
                }
                cc_lex_next();
            }
            cc_expect('}');
        }
    }
    if (g_err) {
        return;
    }
    g_object_name_off[index] = off;
    g_object_name_len[index] = len;
    g_object_offset[index] = data_offset;
    g_object_addr[index] = 0;
    g_object_type[index] = type;
    g_object_elements[index] = rows == 0 ? 0 : total;
    g_object_cols[index] = cols;
    g_object_extern[index] = 0;
    ++g_object_count;
}

/** @brief Parse the translation unit.
 * @ingroup native_compiler
 */
static void cc_parse_translation_unit(void)
{
    int name_off;
    int name_len;
    int base;
    int type;
    int idx;
    int is_extern;

    while (g_tok != T_EOF && !g_err) {
        if (g_tok == ';') {
            cc_lex_next();
            continue;
        }
        base = cc_parse_base_type();
        is_extern = g_extern_decl;
        type = cc_parse_pointers(base < 0 ? TYPE_INT : base);
        if (g_tok != T_IDENT) {
            cc_fail("expected function name", g_tok_pos);
            return;
        }
        name_off = g_tok_pos;
        name_len = g_tok_len;
        cc_lex_next();
        if (g_tok != '(') {
            cc_define_global(name_off, name_len, type, is_extern);
            while (g_tok == ',' && !g_err) {
                cc_lex_next();
                type = cc_parse_pointers(base < 0 ? TYPE_INT : base);
                if (g_tok != T_IDENT) {
                    cc_fail("expected global name", g_tok_pos);
                    return;
                }
                name_off = g_tok_pos;
                name_len = g_tok_len;
                cc_lex_next();
                cc_define_global(name_off, name_len, type, is_extern);
            }
            cc_expect(';');
            continue;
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
                g_fn_type[idx] = type;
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
        cc_parse_function(name_off, name_len, type);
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
    if (cc_tok_is("for")) {
        cc_parse_for();
        return;
    }
    if (cc_tok_is("do")) {
        cc_parse_do();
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
    int base = cc_parse_base_type();
    for (;;) {
        int type = cc_parse_pointers(base);
        int name_off = g_tok_pos;
        int name_len = g_tok_len;
        int count;
        int cols;
        int total;
        int id;
        int size;
        if (g_tok != T_IDENT) {
            cc_fail("expected variable name", g_tok_pos);
            return;
        }
        cc_lex_next();
        cc_parse_array_dims(&count, &cols);
        if (count < 0) {
            cc_fail("local array length is required", name_off);
            return;
        }
        total = count;
        if (cols > 0) {
            if (count > 0x1000000 / cols) {
                cc_fail("local array is too large", name_off);
                return;
            }
            total = count * cols;
        }
        if (type <= TYPE_VOID || g_err) {
            cc_fail("invalid local type", name_off);
            return;
        }
        id = cc_add_local(name_off, name_len, g_scope_depth, type, total, cols);
        if (id < 0)
            return;
        if (count == 0) {
            cc_emit_object_addr(id);
            if (g_tok == '=') {
                cc_lex_next();
                cc_parse_assignment();
            } else {
                cc_out(NC_OP_IMM, 0);
            }
            size = cc_type_size(type);
            cc_out(size == 1 ? NC_OP_STORE8 :
                   (size == 2 ? NC_OP_STORE16 : NC_OP_STORE32), 0);
        } else if (g_tok == '=') {
            cc_fail("array initializers are not supported", g_tok_pos);
            return;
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

/** Start a loop scope with a known destination for continue. */
static int cc_enter_loop(int again)
{
    if (g_loop_depth >= NC_MAX_LOOPS) {
        cc_fail("loops nested too deeply", g_tok_pos);
        return 0;
    }
    g_loop_start[g_loop_depth] = again;
    g_loop_break_n[g_loop_depth] = 0;
    ++g_loop_depth;
    return 1;
}

/** Patch breaks and a conditional exit to the first instruction after a loop. */
static void cc_leave_loop(int condition_exit)
{
    int d = g_loop_depth - 1;
    int end = nc_position();
    int i;
    if (condition_exit >= 0)
        nc_patch(condition_exit, end);
    for (i = 0; i < g_loop_break_n[d]; ++i)
        nc_patch(g_loop_break_pos[d * NC_MAX_BREAKS + i], end);
    g_loop_depth--;
}

/** Parse a while statement and branch back to its condition. */
static void cc_parse_while(void)
{
    int start;
    int jz;

    cc_lex_next();
    cc_expect('(');
    start = nc_position();
    cc_parse_assignment();
    cc_expect(')');
    jz = cc_out_jump(NC_OP_JZ);
    if (!cc_enter_loop(start))
        return;
    cc_parse_statement();
    cc_out(NC_OP_JMP, start);
    cc_leave_loop(jz);
}

/** Parse a for loop, emitting the update before the loop body. */
static void cc_parse_for(void)
{
    int test;
    int exit_jump = -1;
    int skip_update;
    int update;

    cc_lex_next();
    cc_expect('(');
    ++g_scope_depth;
    if (cc_is_type_word()) {
        cc_parse_declaration();
    } else {
        if (g_tok != ';') {
            cc_parse_assignment();
            cc_out(NC_OP_DROP, 0);
        }
        cc_expect(';');
    }
    test = nc_position();
    if (g_tok != ';') {
        cc_parse_assignment();
        exit_jump = cc_out_jump(NC_OP_JZ);
    }
    cc_expect(';');
    skip_update = cc_out_jump(NC_OP_JMP);
    update = nc_position();
    if (g_tok != ')') {
        cc_parse_assignment();
        cc_out(NC_OP_DROP, 0);
    }
    cc_expect(')');
    cc_out(NC_OP_JMP, test);
    if (skip_update >= 0)
        nc_patch(skip_update, nc_position());
    if (cc_enter_loop(update)) {
        cc_parse_statement();
        cc_out(NC_OP_JMP, update);
        cc_leave_loop(exit_jump);
    }
    cc_remove_locals(g_scope_depth);
    --g_scope_depth;
}

/** Parse a do/while loop with a forward stub for continue. */
static void cc_parse_do(void)
{
    int first;
    int again;
    int body;
    cc_lex_next();
    first = cc_out_jump(NC_OP_JMP);
    again = cc_out_jump(NC_OP_JMP);
    body = nc_position();
    if (first >= 0)
        nc_patch(first, body);
    if (!cc_enter_loop(again))
        return;
    cc_parse_statement();
    if (again >= 0)
        nc_patch(again, nc_position());
    if (!cc_tok_is("while")) {
        cc_fail("expected while after do", g_tok_pos);
    } else {
        cc_lex_next();
        cc_expect('(');
        cc_parse_assignment();
        cc_expect(')');
        cc_expect(';');
        cc_out(NC_OP_JNZ, body);
    }
    cc_leave_loop(-1);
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

/** @brief Return the scalar base type of an encoded type.
 * @ingroup native_compiler
 * @param type Encoded type.
 * @return Base type with all pointer levels removed.
 */
static int cc_expr_base(int type)
{
    return type & (TYPE_PTR - 1);
}

/** @brief Return whether a type contains at least one pointer level.
 * @ingroup native_compiler
 * @param type Encoded type.
 * @return 1 for a pointer type, else 0.
 */
static int cc_expr_is_pointer(int type)
{
    return type >= TYPE_PTR;
}

/** @brief Apply the integer promotions to a type.
 * @ingroup native_compiler
 * @param type Encoded type.
 * @return Promoted type; pointers are unchanged.
 */
static int cc_expr_promote(int type)
{
    if (cc_expr_is_pointer(type)) {
        return type;
    }
    if (type == TYPE_UINT) {
        return TYPE_UINT;
    }
    return TYPE_INT;
}

/** @brief Return whether a type is unsigned for arithmetic purposes.
 * @ingroup native_compiler
 * @param type Encoded type.
 * @return 1 for an unsigned integer or any pointer, else 0.
 */
static int cc_expr_is_unsigned(int type)
{
    if (cc_expr_is_pointer(type)) {
        return 1;
    }
    type = cc_expr_base(type);
    if (type == TYPE_UCHAR || type == TYPE_USHORT || type == TYPE_UINT) {
        return 1;
    }
    return 0;
}

/** @brief Return whether a binary operation uses unsigned conversions.
 * @ingroup native_compiler
 * @param left Left operand type.
 * @param right Right operand type.
 * @return 1 when the operation is unsigned, else 0.
 */
static int cc_expr_unsigned_pair(int left, int right)
{
    if (cc_expr_is_pointer(left) || cc_expr_is_pointer(right)) {
        return 1;
    }
    left = cc_expr_promote(left);
    right = cc_expr_promote(right);
    if (left == TYPE_UINT || right == TYPE_UINT) {
        return 1;
    }
    return 0;
}

/** @brief Compute the result type of integer arithmetic.
 * @ingroup native_compiler
 * @param left Left operand type.
 * @param right Right operand type.
 * @return TYPE_INT or TYPE_UINT after the usual conversions.
 */
static int cc_expr_arith_type(int left, int right)
{
    left = cc_expr_promote(left);
    right = cc_expr_promote(right);
    if (left == TYPE_UINT || right == TYPE_UINT) {
        return TYPE_UINT;
    }
    return TYPE_INT;
}

/** @brief Compute the common type of a conditional operator's arms.
 * @ingroup native_compiler
 * @param left True-arm type.
 * @param right False-arm type.
 * @return Common encoded type.
 */
static int cc_expr_common_type(int left, int right)
{
    if (cc_expr_is_pointer(left)) {
        return left;
    }
    if (cc_expr_is_pointer(right)) {
        return right;
    }
    return cc_expr_arith_type(left, right);
}

/** @brief Load the scalar addressed by the top of the evaluator stack.
 * @ingroup native_compiler
 * @param type Type of the addressed object.
 */
static void cc_expr_load(int type)
{
    int size = cc_type_size(type);

    if (size == 1) {
        cc_out(type == TYPE_CHAR ? NC_OP_LOAD8S : NC_OP_LOAD8, 0);
    } else if (size == 2) {
        cc_out(type == TYPE_SHORT ? NC_OP_LOAD16S : NC_OP_LOAD16, 0);
    } else {
        cc_out(NC_OP_LOAD32, 0);
    }
}

/** @brief Store the top value through the address below it and keep it.
 * @ingroup native_compiler
 * @param type Type of the addressed object.
 */
static void cc_expr_store_keep(int type)
{
    int size = cc_type_size(type);

    if (size == 1) {
        cc_out(NC_OP_STORE8_KEEP, 0);
    } else if (size == 2) {
        cc_out(NC_OP_STORE16_KEEP, 0);
    } else {
        cc_out(NC_OP_STORE32_KEEP, 0);
    }
}

/** @brief Convert the top value to a type, truncating small integers.
 * @ingroup native_compiler
 * @param type Destination type.
 */
static void cc_expr_cast_top(int type)
{
    if (type == TYPE_CHAR) {
        cc_out(NC_OP_SEXT8, 0);
    } else if (type == TYPE_UCHAR) {
        cc_out(NC_OP_ZEXT8, 0);
    } else if (type == TYPE_SHORT) {
        cc_out(NC_OP_SEXT16, 0);
    } else if (type == TYPE_USHORT) {
        cc_out(NC_OP_ZEXT16, 0);
    }
    g_expr_type = type;
    g_expr_lvalue = 0;
    g_expr_count = 0;
}

/** @brief Scale the top value by an element size.
 * @ingroup native_compiler
 * @param size Element size in bytes.
 */
static void cc_expr_scale_top(int size)
{
    if (size != 1) {
        cc_out(NC_OP_IMM, size);
        cc_out(NC_OP_MUL, 0);
    }
}

/** @brief Materialize the top lvalue as an rvalue.
 * @ingroup native_compiler
 *
 * An lvalue keeps its address on the evaluator stack.  Arrays decay to a
 * pointer to their first element; scalars are loaded with the operation
 * selected by their declared type.
 */
static void cc_expr_rvalue(void)
{
    if (!g_expr_lvalue) {
        return;
    }
    if (g_expr_count > 0) {
        if (g_expr_cols > 0) {
            cc_fail("decay of a two-dimensional array is not supported",
                    g_tok_pos);
            return;
        }
        g_expr_type += TYPE_PTR;
        g_expr_count = 0;
        g_expr_cols = 0;
        g_expr_lvalue = 0;
        return;
    }
    cc_expr_load(g_expr_type);
    g_expr_lvalue = 0;
}

/** @brief Save the one-token lexer state for a lookahead.
 * @ingroup native_compiler
 * @param state Six-word save area.
 */
static void cc_lex_save(int *state)
{
    state[0] = g_pos;
    state[1] = g_tok;
    state[2] = g_tok_pos;
    state[3] = g_tok_len;
    state[4] = g_tok_val;
    state[5] = g_tok_unsigned;
}

/** @brief Restore the one-token lexer state after a lookahead.
 * @ingroup native_compiler
 * @param state Six-word save area filled by cc_lex_save().
 */
static void cc_lex_restore(const int *state)
{
    g_pos = state[0];
    g_tok = state[1];
    g_tok_pos = state[2];
    g_tok_len = state[3];
    g_tok_val = state[4];
    g_tok_unsigned = state[5];
}

/** @brief Map a compound-assignment operator to its arithmetic operation.
 * @ingroup native_compiler
 * @param tok Assignment token code.
 * @param left Left-hand-side type.
 * @param right Right-hand-side type.
 * @return NC_OP_* operation, or NC_OP_NOP when not a compound operator.
 */
static int cc_binary_op(int tok, int left, int right)
{
    int uns = cc_expr_unsigned_pair(left, right);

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
        return uns ? NC_OP_DIVU : NC_OP_DIV;
    }
    if (tok == P_PERCENT_EQ) {
        return uns ? NC_OP_REMU : NC_OP_REM;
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
        if (cc_expr_is_unsigned(cc_expr_promote(left))) {
            return NC_OP_SRL;
        }
        return NC_OP_SRA;
    }
    return NC_OP_NOP;
}

/** @brief Parse an assignment expression without materializing its value.
 * @ingroup native_compiler
 *
 * The left operand is parsed lazily, so any addressable object or
 * dereference may be assigned through.  The result remains an lvalue only
 * when no assignment operator was present.
 */
static void cc_parse_assignment_expr(void)
{
    int left_type;
    int right_type;
    int op;
    int value_op;

    cc_parse_conditional();
    if (g_tok != '=' && g_tok != P_PLUS_EQ && g_tok != P_MINUS_EQ &&
        g_tok != P_STAR_EQ && g_tok != P_SLASH_EQ && g_tok != P_PERCENT_EQ &&
        g_tok != P_AMP_EQ && g_tok != P_PIPE_EQ && g_tok != P_CARET_EQ &&
        g_tok != P_SHL_EQ && g_tok != P_SHR_EQ) {
        return;
    }
    if (!g_expr_lvalue) {
        cc_fail("assignment requires an lvalue", g_tok_pos);
        return;
    }
    if (g_expr_count > 0) {
        cc_fail("assignment to an array is not supported", g_tok_pos);
        return;
    }
    left_type = g_expr_type;
    op = g_tok;
    cc_lex_next();
    if (op == '=') {
        cc_parse_assignment_expr();
        if (g_err) {
            return;
        }
        cc_expr_rvalue();
        cc_expr_cast_top(left_type);
    } else {
        cc_out(NC_OP_DUP, 0);
        cc_expr_load(left_type);
        cc_parse_assignment_expr();
        if (g_err) {
            return;
        }
        cc_expr_rvalue();
        right_type = g_expr_type;
        if (cc_expr_is_pointer(left_type)) {
            if (op != P_PLUS_EQ && op != P_MINUS_EQ) {
                cc_fail("invalid pointer compound assignment", g_tok_pos);
                return;
            }
            cc_expr_scale_top(cc_type_size(left_type - TYPE_PTR));
        }
        value_op = cc_binary_op(op, left_type, right_type);
        cc_out(value_op, 0);
        cc_expr_cast_top(left_type);
    }
    cc_expr_store_keep(left_type);
    g_expr_type = left_type;
    g_expr_lvalue = 0;
    g_expr_count = 0;
}

/** @brief Parse an assignment expression and leave its rvalue.
 * @ingroup native_compiler
 */
static void cc_parse_assignment(void)
{
    cc_parse_assignment_expr();
    cc_expr_rvalue();
}

/** @brief Parse a conditional expression.
 * @ingroup native_compiler
 */
static void cc_parse_conditional(void)
{
    int jz;
    int jmp;
    int true_type;
    int false_type;

    cc_parse_logical_or();
    if (g_tok != '?') {
        return;
    }
    cc_expr_rvalue();
    cc_lex_next();
    jz = cc_out_jump(NC_OP_JZ);
    cc_parse_assignment();
    true_type = g_expr_type;
    cc_expect(':');
    jmp = cc_out_jump(NC_OP_JMP);
    if (jz >= 0) {
        nc_patch(jz, nc_position());
    }
    cc_parse_conditional();
    cc_expr_rvalue();
    false_type = g_expr_type;
    if (jmp >= 0) {
        nc_patch(jmp, nc_position());
    }
    g_expr_type = cc_expr_common_type(true_type, false_type);
    g_expr_lvalue = 0;
    g_expr_count = 0;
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
        cc_expr_rvalue();
        cc_lex_next();
        jnz1 = cc_out_jump(NC_OP_JNZ);
        cc_parse_logical_and();
        cc_expr_rvalue();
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
        g_expr_type = TYPE_INT;
        g_expr_lvalue = 0;
        g_expr_count = 0;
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
        cc_expr_rvalue();
        cc_lex_next();
        jz1 = cc_out_jump(NC_OP_JZ);
        cc_parse_bit_or();
        cc_expr_rvalue();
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
        g_expr_type = TYPE_INT;
        g_expr_lvalue = 0;
        g_expr_count = 0;
    }
}

/** @brief Parse a bitwise-or expression.
 * @ingroup native_compiler
 */
static void cc_parse_bit_or(void)
{
    int left_type;

    cc_parse_bit_xor();
    while (g_tok == '|') {
        cc_expr_rvalue();
        left_type = g_expr_type;
        cc_lex_next();
        cc_parse_bit_xor();
        cc_expr_rvalue();
        cc_out(NC_OP_OR, 0);
        g_expr_type = cc_expr_arith_type(left_type, g_expr_type);
        g_expr_lvalue = 0;
        g_expr_count = 0;
    }
}

/** @brief Parse a bitwise-xor expression.
 * @ingroup native_compiler
 */
static void cc_parse_bit_xor(void)
{
    int left_type;

    cc_parse_bit_and();
    while (g_tok == '^') {
        cc_expr_rvalue();
        left_type = g_expr_type;
        cc_lex_next();
        cc_parse_bit_and();
        cc_expr_rvalue();
        cc_out(NC_OP_XOR, 0);
        g_expr_type = cc_expr_arith_type(left_type, g_expr_type);
        g_expr_lvalue = 0;
        g_expr_count = 0;
    }
}

/** @brief Parse a bitwise-and expression.
 * @ingroup native_compiler
 */
static void cc_parse_bit_and(void)
{
    int left_type;

    cc_parse_equality();
    while (g_tok == '&') {
        cc_expr_rvalue();
        left_type = g_expr_type;
        cc_lex_next();
        cc_parse_equality();
        cc_expr_rvalue();
        cc_out(NC_OP_AND, 0);
        g_expr_type = cc_expr_arith_type(left_type, g_expr_type);
        g_expr_lvalue = 0;
        g_expr_count = 0;
    }
}

/** @brief Parse an equality expression.
 * @ingroup native_compiler
 */
static void cc_parse_equality(void)
{
    int op;
    int tok;

    cc_parse_relational();
    while (g_tok == P_EQ || g_tok == P_NE) {
        cc_expr_rvalue();
        tok = g_tok;
        cc_lex_next();
        cc_parse_relational();
        cc_expr_rvalue();
        op = tok == P_EQ ? NC_OP_EQ : NC_OP_NE;
        cc_out(op, 0);
        g_expr_type = TYPE_INT;
        g_expr_lvalue = 0;
        g_expr_count = 0;
    }
}

/** @brief Parse a relational expression.
 * @ingroup native_compiler
 */
static void cc_parse_relational(void)
{
    int op;
    int tok;
    int left_type;
    int uns;

    cc_parse_shift();
    while (g_tok == '<' || g_tok == '>' || g_tok == P_LE || g_tok == P_GE) {
        cc_expr_rvalue();
        left_type = g_expr_type;
        tok = g_tok;
        cc_lex_next();
        cc_parse_shift();
        cc_expr_rvalue();
        uns = cc_expr_unsigned_pair(left_type, g_expr_type);
        if (tok == '<') {
            op = uns ? NC_OP_LTU : NC_OP_LT;
        } else if (tok == '>') {
            op = uns ? NC_OP_GTU : NC_OP_GT;
        } else if (tok == P_LE) {
            op = uns ? NC_OP_LEU : NC_OP_LE;
        } else {
            op = uns ? NC_OP_GEU : NC_OP_GE;
        }
        cc_out(op, 0);
        g_expr_type = TYPE_INT;
        g_expr_lvalue = 0;
        g_expr_count = 0;
    }
}

/** @brief Parse a shift expression.
 * @ingroup native_compiler
 */
static void cc_parse_shift(void)
{
    int op;
    int tok;
    int left_type;

    cc_parse_additive();
    while (g_tok == P_SHL || g_tok == P_SHR) {
        cc_expr_rvalue();
        left_type = g_expr_type;
        tok = g_tok;
        cc_lex_next();
        cc_parse_additive();
        cc_expr_rvalue();
        if (tok == P_SHL) {
            op = NC_OP_SLL;
        } else if (cc_expr_is_unsigned(cc_expr_promote(left_type))) {
            op = NC_OP_SRL;
        } else {
            op = NC_OP_SRA;
        }
        cc_out(op, 0);
        g_expr_type = cc_expr_promote(left_type);
        g_expr_lvalue = 0;
        g_expr_count = 0;
    }
}

/** @brief Emit one additive operation with pointer scaling.
 * @ingroup native_compiler
 * @param tok '+' or '-'.
 * @param left Left operand type.
 * @param right Right operand type.
 */
static void cc_emit_additive(int tok, int left, int right)
{
    int size;

    if (tok == '+') {
        if (cc_expr_is_pointer(left)) {
            if (cc_expr_is_pointer(right)) {
                cc_fail("cannot add two pointers", g_tok_pos);
                return;
            }
            cc_expr_scale_top(cc_type_size(left - TYPE_PTR));
            cc_out(NC_OP_ADD, 0);
            g_expr_type = left;
        } else if (cc_expr_is_pointer(right)) {
            cc_out(NC_OP_SWAP, 0);
            cc_expr_scale_top(cc_type_size(right - TYPE_PTR));
            cc_out(NC_OP_SWAP, 0);
            cc_out(NC_OP_ADD, 0);
            g_expr_type = right;
        } else {
            cc_out(NC_OP_ADD, 0);
            g_expr_type = cc_expr_arith_type(left, right);
        }
    } else {
        if (cc_expr_is_pointer(left)) {
            if (cc_expr_is_pointer(right)) {
                cc_out(NC_OP_SUB, 0);
                size = cc_type_size(left - TYPE_PTR);
                if (size != 1) {
                    cc_out(NC_OP_IMM, size);
                    cc_out(NC_OP_DIV, 0);
                }
                g_expr_type = TYPE_INT;
            } else {
                cc_expr_scale_top(cc_type_size(left - TYPE_PTR));
                cc_out(NC_OP_SUB, 0);
                g_expr_type = left;
            }
        } else {
            if (cc_expr_is_pointer(right)) {
                cc_fail("cannot subtract a pointer from an integer", g_tok_pos);
                return;
            }
            cc_out(NC_OP_SUB, 0);
            g_expr_type = cc_expr_arith_type(left, right);
        }
    }
    g_expr_lvalue = 0;
    g_expr_count = 0;
}

/** @brief Parse an additive expression.
 * @ingroup native_compiler
 */
static void cc_parse_additive(void)
{
    int tok;
    int left_type;

    cc_parse_multiplicative();
    while (g_tok == '+' || g_tok == '-') {
        cc_expr_rvalue();
        left_type = g_expr_type;
        tok = g_tok;
        cc_lex_next();
        cc_parse_multiplicative();
        cc_expr_rvalue();
        cc_emit_additive(tok, left_type, g_expr_type);
    }
}

/** @brief Parse a multiplicative expression.
 * @ingroup native_compiler
 */
static void cc_parse_multiplicative(void)
{
    int op;
    int tok;
    int left_type;
    int right_type;

    cc_parse_unary();
    while (g_tok == '*' || g_tok == '/' || g_tok == '%') {
        cc_expr_rvalue();
        left_type = g_expr_type;
        tok = g_tok;
        cc_lex_next();
        cc_parse_unary();
        cc_expr_rvalue();
        right_type = g_expr_type;
        if (tok == '*') {
            op = NC_OP_MUL;
        } else if (tok == '/') {
            op = cc_expr_unsigned_pair(left_type, right_type) ?
                 NC_OP_DIVU : NC_OP_DIV;
        } else {
            op = cc_expr_unsigned_pair(left_type, right_type) ?
                 NC_OP_REMU : NC_OP_REM;
        }
        cc_out(op, 0);
        g_expr_type = cc_expr_arith_type(left_type, right_type);
        g_expr_lvalue = 0;
        g_expr_count = 0;
    }
}

/** @brief Parse a unary expression.
 * @ingroup native_compiler
 */
static void cc_parse_unary(void)
{
    int inc;
    int type;
    int step;
    int state[6];

    if (g_tok == '+') {
        cc_lex_next();
        cc_parse_unary();
        cc_expr_rvalue();
        g_expr_type = cc_expr_promote(g_expr_type);
        return;
    }
    if (g_tok == '-') {
        cc_lex_next();
        cc_parse_unary();
        cc_expr_rvalue();
        cc_out(NC_OP_NEG, 0);
        g_expr_type = cc_expr_promote(g_expr_type);
        return;
    }
    if (g_tok == '!') {
        cc_lex_next();
        cc_parse_unary();
        cc_expr_rvalue();
        cc_out(NC_OP_LNOT, 0);
        g_expr_type = TYPE_INT;
        g_expr_lvalue = 0;
        g_expr_count = 0;
        return;
    }
    if (g_tok == '~') {
        cc_lex_next();
        cc_parse_unary();
        cc_expr_rvalue();
        cc_out(NC_OP_NOT, 0);
        g_expr_type = cc_expr_promote(g_expr_type);
        return;
    }
    if (g_tok == '&') {
        cc_lex_next();
        cc_parse_unary();
        if (!g_expr_lvalue) {
            cc_fail("address-of requires an lvalue", g_tok_pos);
            return;
        }
        g_expr_type += TYPE_PTR;
        g_expr_count = 0;
        g_expr_lvalue = 0;
        return;
    }
    if (g_tok == '*') {
        cc_lex_next();
        cc_parse_unary();
        if (g_expr_lvalue && g_expr_count > 0) {
            g_expr_count = 0;
            return;
        }
        if (!cc_expr_is_pointer(g_expr_type)) {
            cc_fail("dereference requires a pointer", g_tok_pos);
            return;
        }
        cc_expr_rvalue();
        g_expr_type -= TYPE_PTR;
        g_expr_lvalue = 1;
        g_expr_count = 0;
        return;
    }
    if (g_tok == P_INC || g_tok == P_DEC) {
        inc = g_tok == P_INC;
        cc_lex_next();
        cc_parse_unary();
        if (!g_expr_lvalue || g_expr_count > 0) {
            cc_fail("++/-- requires a scalar lvalue", g_tok_pos);
            return;
        }
        type = g_expr_type;
        step = 1;
        if (cc_expr_is_pointer(type)) {
            step = cc_type_size(type - TYPE_PTR);
        }
        cc_out(NC_OP_DUP, 0);
        cc_expr_load(type);
        cc_out(NC_OP_IMM, step);
        cc_out(inc ? NC_OP_ADD : NC_OP_SUB, 0);
        cc_expr_cast_top(type);
        cc_expr_store_keep(type);
        g_expr_type = type;
        g_expr_lvalue = 0;
        g_expr_count = 0;
        return;
    }
    if (g_tok == '(') {
        cc_lex_save(state);
        cc_lex_next();
        if (cc_is_type_word()) {
            type = cc_parse_type();
            cc_expect(')');
            if (g_err) {
                return;
            }
            cc_parse_unary();
            cc_expr_rvalue();
            cc_expr_cast_top(type);
            return;
        }
        cc_lex_restore(state);
    }
    cc_parse_postfix();
}

/** @brief Parse one postfix index operation.
 * @ingroup native_compiler
 *
 * The base value or lvalue is already on the evaluator stack.
 */
static void cc_parse_index(void)
{
    int element_type;
    int cols;
    int remaining;
    int step;

    cols = 0;
    remaining = 0;
    if (g_expr_lvalue && g_expr_count > 0) {
        element_type = g_expr_type;
        cols = g_expr_cols;
        if (cols > 0) {
            remaining = cols;
        }
    } else {
        if (!cc_expr_is_pointer(g_expr_type)) {
            cc_fail("indexing requires an array or pointer", g_tok_pos);
            return;
        }
        element_type = g_expr_type - TYPE_PTR;
        cc_expr_rvalue();
    }
    cc_lex_next();
    cc_parse_assignment();
    if (g_err) {
        return;
    }
    cc_expect(']');
    if (g_err) {
        return;
    }
    step = cc_type_size(element_type);
    if (cols > 0) {
        step *= cols;
    }
    cc_expr_scale_top(step);
    cc_out(NC_OP_ADD, 0);
    g_expr_type = element_type;
    g_expr_lvalue = 1;
    g_expr_count = remaining;
    g_expr_cols = 0;
}

/** @brief Parse a postfix expression.
 * @ingroup native_compiler
 */
static void cc_parse_postfix(void)
{
    int inc;
    int type;
    int step;

    cc_parse_primary();
    while (!g_err) {
        if (g_tok == '[') {
            cc_parse_index();
            continue;
        }
        if (g_tok != P_INC && g_tok != P_DEC) {
            break;
        }
        if (!g_expr_lvalue || g_expr_count > 0) {
            cc_fail("++/-- requires a scalar lvalue", g_tok_pos);
            return;
        }
        inc = g_tok == P_INC;
        type = g_expr_type;
        step = 1;
        if (cc_expr_is_pointer(type)) {
            step = cc_type_size(type - TYPE_PTR);
        }
        /* Postfix yields the old value: keep the loaded value aside,
           store the adjusted value through the address, and leave only
           the old value behind. */
        cc_out(NC_OP_DUP, 0);
        cc_expr_load(type);
        cc_out(NC_OP_SWAP, 0);
        cc_out(NC_OP_DUP, 0);
        cc_expr_load(type);
        cc_out(NC_OP_IMM, step);
        cc_out(inc ? NC_OP_ADD : NC_OP_SUB, 0);
        cc_expr_cast_top(type);
        if (cc_type_size(type) == 1)
            cc_out(NC_OP_STORE8, 0);
        else if (cc_type_size(type) == 2)
            cc_out(NC_OP_STORE16, 0);
        else
            cc_out(NC_OP_STORE32, 0);
        g_expr_type = type;
        g_expr_lvalue = 0;
        g_expr_count = 0;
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
    int result_type;

    result_type = cc_function_type(name_off, name_len);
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
    g_expr_type = result_type;
    g_expr_lvalue = 0;
    g_expr_count = 0;
    if (result_type != TYPE_VOID) {
        cc_expr_cast_top(result_type);
    }
}

/** @brief Return the byte size of a type or array operand.
 * @ingroup native_compiler
 * @param type Element type.
 * @param count Array element count, or zero for a scalar.
 * @return Size in bytes.
 */
static int cc_sizeof_type(int type, int count)
{
    int size = cc_type_size(type);

    if (count > 0) {
        size *= count;
    }
    return size;
}

/** @brief Parse a sizeof operand and return its size.
 * @ingroup native_compiler
 *
 * Type names, simple object names, and general expressions are accepted.
 * A simple name is resolved without emitting code.
 * @return Size in bytes.
 */
static int cc_sizeof_size(void)
{
    int state[6];
    int type;
    int count;
    int id;
    int off;
    int len;

    if (g_tok == '(') {
        cc_lex_save(state);
        cc_lex_next();
        if (cc_is_type_word()) {
            type = cc_parse_type();
            cc_expect(')');
            if (g_err) {
                return 0;
            }
            return cc_type_size(type);
        }
        cc_lex_restore(state);
        cc_lex_next();
        if (g_tok == T_IDENT) {
            off = g_tok_pos;
            len = g_tok_len;
            cc_lex_next();
            if (g_tok == ')') {
                id = cc_find_object(off, len);
                if (id != -1) {
                    type = cc_object_type(id);
                    count = cc_object_count(id);
                    cc_lex_next();
                    return cc_sizeof_type(type, count);
                }
            }
        }
        cc_lex_restore(state);
        cc_lex_next();
        cc_parse_assignment_expr();
        type = g_expr_type;
        count = g_expr_count;
        cc_out(NC_OP_DROP, 0);
        cc_expect(')');
        return cc_sizeof_type(type, count);
    }
    cc_parse_unary();
    type = g_expr_type;
    count = g_expr_count;
    cc_out(NC_OP_DROP, 0);
    return cc_sizeof_type(type, count);
}

/** @brief Parse sizeof and push its result.
 * @ingroup native_compiler
 */
static void cc_parse_sizeof(void)
{
    int size;

    cc_lex_next();
    size = cc_sizeof_size();
    cc_out(NC_OP_IMM, size);
    g_expr_type = TYPE_INT;
    g_expr_lvalue = 0;
    g_expr_count = 0;
}

/** @brief Parse a primary expression.
 * @ingroup native_compiler
 */
static void cc_parse_primary(void)
{
    int name_off;
    int name_len;
    int id;

    if (cc_tok_is("sizeof")) {
        cc_parse_sizeof();
        return;
    }
    if (g_tok == T_NUMBER || g_tok == T_CHAR) {
        cc_out(NC_OP_IMM, g_tok_val);
        if (g_tok == T_NUMBER && g_tok_unsigned) {
            g_expr_type = TYPE_UINT;
        } else {
            g_expr_type = TYPE_INT;
        }
        g_expr_lvalue = 0;
        g_expr_count = 0;
        cc_lex_next();
        return;
    }
    if (g_tok == T_STRING) {
        cc_out(NC_OP_LEA_DATA, g_tok_val);
        g_expr_type = TYPE_CHAR + TYPE_PTR;
        g_expr_lvalue = 0;
        g_expr_count = 0;
        cc_lex_next();
        return;
    }
    if (g_tok == '(') {
        cc_lex_next();
        cc_parse_assignment_expr();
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
        id = cc_find_object(name_off, name_len);
        if (id == -1) {
            cc_fail("unknown object", name_off);
            return;
        }
        cc_emit_object_addr(id);
        g_expr_type = cc_object_type(id);
        g_expr_count = cc_object_count(id);
        g_expr_cols = cc_object_cols(id);
        g_expr_lvalue = 1;
        return;
    }
    cc_fail("expected expression", g_tok_pos);
}

/** @brief Reset all front-end state before a compile.
 * @ingroup native_compiler
 */
static void cc_reset(void)
{
    g_src = 0;
    g_src_len = 0;
    g_pos = 0;
    g_tok = T_EOF;
    g_tok_pos = 0;
    g_tok_len = 0;
    g_tok_val = 0;
    g_tok_unsigned = 0;
    g_str_len = 0;
    g_lex_dry = 0;
    g_err = 0;
    g_err_pos = 0;
    g_err_msg = "";
    g_kernel_mode = 0;
    g_symbols = 0;
    g_kernel_entry_mask = 0;
    g_fn_count = 0;
    g_object_count = 0;
    g_main_index = -1;
    g_lc_count = 0;
    g_local_bytes = 0;
    g_scope_depth = 0;
    g_loop_depth = 0;
    g_expr_lvalue = 0;
    g_expr_type = TYPE_INT;
    g_expr_count = 0;
    g_expr_cols = 0;
    g_extern_decl = 0;
    g_param_count = 0;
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

/** @brief Compile the supervisor kernel against a template symbol table.
 * @ingroup native_compiler
 */
int nc_compile_kernel(const char *source, int length, const char *symbols)
{
    int required;

    cc_reset();
    if (source == 0) {
        cc_fail("null source", 0);
        return -1;
    }
    if (length < 0) {
        length = 0;
    }
    g_kernel_mode = 1;
    g_symbols = symbols == 0 ? "" : symbols;
    g_src = source;
    g_src_len = length;
    g_pos = 0;
    cc_lex_next();
    cc_parse_translation_unit();
    if (!g_err) {
        cc_resolve_stubs();
    }
    if (!g_err) {
        required = 0;
        while (required < NC_CC_KERNEL_ENTRIES) {
            if ((g_kernel_entry_mask & (1 << required)) == 0) {
                break;
            }
            required++;
        }
        if (required == NC_CC_KERNEL_INIT) {
            cc_fail("missing kernel_init", 0);
        } else if (required == NC_CC_KERNEL_SUPERVISOR) {
            cc_fail("missing supervisor_main", 0);
        } else if (required == NC_CC_KERNEL_TRAP) {
            cc_fail("missing supervisor_trap", 0);
        } else if (required == NC_CC_KERNEL_FATAL) {
            cc_fail("missing machine_fatal", 0);
        } else if (required == NC_CC_KERNEL_WORKER) {
            cc_fail("missing worker_loop", 0);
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
    return g_err_msg == 0 ? "" : g_err_msg;
}
