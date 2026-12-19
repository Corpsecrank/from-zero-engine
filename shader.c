/* GLSL front end: preprocessor, lexer, and a recursive-descent parser that checks types as it
   goes, so the tree it builds is fully typed: every implicit conversion is an explicit
   NODE_CONVERT, every constructor is normalised (matrix scalars grouped into columns, a vector
   cut from a longer one becomes a swizzle) and scalar constants are folded. Errors unwind
   straight back to shader_compile. Rules follow the OpenGL Shading Language 4.60 specification. */

#include "shader.h"

/* ---------------------------------------------------------------- memory and errors */

#define ARENA_SIZE (64ull << 20)   /* ponytail: one fixed arena, reset per compile; viewer.glsl's largest stage needs a few MB */
static u8 *arena;
static u64 arena_used;
static void *unwind[5];            /* for __builtin_setjmp: no C library here */
static char *error_text;
static u32 error_room;

static void *grab(u64 size);

static char *put_text(char *out, char *end, const char *text) {
    while (*text && out < end) *out++ = *text++;
    return out;
}

static void __attribute__((noreturn)) fail_at(u32 line, const char *what, const char *detail) {
    char *out = error_text, *end = error_text + error_room - 1, number[16];
    *append_number(number, line) = 0;
    out = put_text(out, end, "line ");
    out = put_text(out, end, number);
    out = put_text(out, end, ": ");
    out = put_text(out, end, what);
    if (detail) {
        out = put_text(out, end, " '");
        out = put_text(out, end, detail);
        out = put_text(out, end, "'");
    }
    *out = 0;
    __builtin_longjmp(unwind, 1);
}

static void *grab(u64 size) {
    size = (size + 15) & ~15ull;
    if (arena_used + size > ARENA_SIZE) fail_at(0, "the shader compiler ran out of memory", 0);
    void *memory = arena + arena_used;
    arena_used += size;
    memset(memory, 0, size);
    return memory;
}

static void *grow(void *array, u32 count, u32 item_size) {   /* room for one more: capacity 4, doubling at each power of two */
    if (count == 0) return grab((u64)item_size * 4);
    if (count < 4 || (count & (count - 1))) return array;
    void *bigger = grab((u64)item_size * count * 2);
    memcpy(bigger, array, (u64)item_size * count);
    return bigger;
}
#define APPEND(array, count, item) do { (array) = grow((array), (count), sizeof *(array)); (array)[(count)++] = (item); } while (0)

/* ---------------------------------------------------------------- names
   Every identifier is interned, so names compare by pointer. */

#define NAME_SLOTS 4096
static const char **names;

static u32 hash(const char *text, u32 length) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < length; i++) h = (h ^ (u8)text[i]) * 16777619u;
    return h;
}

static const char *intern(const char *text, u32 length) {
    for (u32 slot = hash(text, length) & (NAME_SLOTS - 1);; slot = (slot + 1) & (NAME_SLOTS - 1)) {
        const char *name = names[slot];
        if (!name) {
            char *copy = grab(length + 1);
            memcpy(copy, text, length);
            names[slot] = copy;
            return copy;
        }
        u32 i = 0;
        while (i < length && name[i] == text[i]) i++;
        if (i == length && name[i] == 0) return name;
    }
}

static const char *word(const char *text) { return intern(text, (u32)text_length(text)); }

/* ---------------------------------------------------------------- preprocessor
   Only directives viewer.glsl uses: #version, #define NAME, #ifdef, #ifndef, #if with defined(),
   !, && and ||, #else, #endif. Lines it leaves out become empty, so line numbers stay true. */

#define MAX_DEFINES 32
static const char *defines[MAX_DEFINES];
static u32 define_count;

static int is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int is_digit(char c) { return c >= '0' && c <= '9'; }

typedef struct { const char *at; u32 line; } Cursor;

static void skip_spaces(Cursor *c) { while (*c->at == ' ' || *c->at == '\t') c->at++; }

static const char *read_name(Cursor *c) {
    skip_spaces(c);
    const char *start = c->at;
    if (!is_letter(*start)) fail_at(c->line, "a name was expected in this directive", 0);
    while (is_letter(*c->at) || is_digit(*c->at)) c->at++;
    return intern(start, (u32)(c->at - start));
}

static int is_defined(const char *name) {
    for (u32 i = 0; i < define_count; i++)
        if (defines[i] == name) return 1;
    return 0;
}

static int directive_or(Cursor *c);

static int directive_term(Cursor *c) {
    skip_spaces(c);
    if (*c->at == '!') {
        c->at++;
        return !directive_term(c);
    }
    if (*c->at == '(') {
        c->at++;
        int value = directive_or(c);
        skip_spaces(c);
        if (*c->at++ != ')') fail_at(c->line, "')' was expected in #if", 0);
        return value;
    }
    if (is_digit(*c->at)) {
        int value = 0;
        while (is_digit(*c->at)) value = value * 10 + (*c->at++ - '0');
        return value != 0;
    }
    const char *name = read_name(c);
    if (name != word("defined")) fail_at(c->line, "#if takes only defined(), !, && and ||, not", name);
    skip_spaces(c);
    int bracket = *c->at == '(';
    if (bracket) c->at++;
    int value = is_defined(read_name(c));
    skip_spaces(c);
    if (bracket && *c->at++ != ')') fail_at(c->line, "')' was expected after defined(", 0);
    return value;
}

static int directive_and(Cursor *c) {
    int value = directive_term(c);
    for (;;) {
        skip_spaces(c);
        if (c->at[0] != '&' || c->at[1] != '&') return value;
        c->at += 2;
        value = directive_term(c) && value;
    }
}

static int directive_or(Cursor *c) {
    int value = directive_and(c);
    for (;;) {
        skip_spaces(c);
        if (c->at[0] != '|' || c->at[1] != '|') return value;
        c->at += 2;
        value = directive_and(c) || value;
    }
}

static int at_line_end(Cursor *c) {   /* nothing but spaces or a comment left on the line */
    skip_spaces(c);
    return *c->at == '\n' || *c->at == 0 || (c->at[0] == '/' && (c->at[1] == '/' || c->at[1] == '*'));
}

static char *preprocess(const char *source) {
    u64 length = text_length(source);
    char *out = grab(length + 1), *o = out;
    struct { int active, taken; } stack[32];
    u32 depth = 0;
    int active = 1;
    Cursor c = { source, 1 };
    while (*c.at) {
        const char *line_start = c.at;
        skip_spaces(&c);
        if (*c.at == '#') {
            c.at++;
            const char *directive = read_name(&c);
            if (directive == word("version") || directive == word("line") || directive == word("extension")) {
                /* nothing to do: the stage's version is ours to choose */
            } else if (directive == word("define")) {
                const char *name = read_name(&c);
                if (!at_line_end(&c)) fail_at(c.line, "#define with a value is not supported:", name);
                if (active && !is_defined(name)) {
                    if (define_count == MAX_DEFINES) fail_at(c.line, "too many #defines", 0);
                    defines[define_count++] = name;
                }
            } else if (directive == word("ifdef") || directive == word("ifndef") || directive == word("if")) {
                if (depth == 32) fail_at(c.line, "#if nested too deeply", 0);
                int value = directive == word("if") ? directive_or(&c) : is_defined(read_name(&c));
                if (directive == word("ifndef")) value = !value;
                stack[depth].active = active;
                stack[depth].taken = value;
                depth++;
                active = active && value;
            } else if (directive == word("else")) {
                if (!depth) fail_at(c.line, "#else without #if", 0);
                active = stack[depth - 1].active && !stack[depth - 1].taken;
                stack[depth - 1].taken = 1;
            } else if (directive == word("endif")) {
                if (!depth) fail_at(c.line, "#endif without #if", 0);
                active = stack[--depth].active;
            } else {
                fail_at(c.line, "unsupported directive", directive);
            }
            while (*c.at && *c.at != '\n') c.at++;
        } else {
            c.at = line_start;
            while (*c.at && *c.at != '\n') {
                if (active) *o++ = *c.at;
                c.at++;
            }
        }
        if (*c.at == '\n') {
            *o++ = '\n';
            c.at++;
            c.line++;
        }
    }
    if (depth) fail_at(c.line, "#if without #endif", 0);
    *o = 0;
    return out;
}

/* ---------------------------------------------------------------- lexer */

typedef enum { TOKEN_END, TOKEN_NAME, TOKEN_INT, TOKEN_UINT, TOKEN_FLOAT, TOKEN_PUNCTUATION } TokenKind;
enum {   /* punctuation of more than one character; single characters are themselves */
    P_INCREMENT = 256, P_DECREMENT, P_ADD_ASSIGN, P_SUBTRACT_ASSIGN, P_MULTIPLY_ASSIGN, P_DIVIDE_ASSIGN, P_MODULO_ASSIGN,
    P_SHIFT_LEFT_ASSIGN, P_SHIFT_RIGHT_ASSIGN, P_AND_ASSIGN, P_OR_ASSIGN, P_XOR_ASSIGN,
    P_EQUAL, P_NOT_EQUAL, P_LESS_EQUAL, P_GREATER_EQUAL, P_LOGICAL_AND, P_LOGICAL_OR, P_SHIFT_LEFT, P_SHIFT_RIGHT
};

typedef struct {
    TokenKind kind;
    u32 punctuation;
    const char *name;
    u32 value;   /* int and uint bits, or float bits */
    u32 line;
} Token;

static Token *tokens;
static u32 token_count, position;

static u32 float_bits(float value) {
    u32 bits;
    memcpy(&bits, &value, 4);
    return bits;
}

static float bits_float(u32 bits) {
    float value;
    memcpy(&value, &bits, 4);
    return value;
}

/* Decimal to float: the digits as an integer, scaled by exact powers of ten in double precision,
   which is correctly rounded for the literals shaders use (under 16 digits, exponents within
   ±22 after the digits are counted); then rounded once more to float. */
static float decimal(u64 digits, i32 exponent) {
    static const double POWERS[] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
                                     1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
    double value = (double)digits;
    while (exponent > 22) value *= 1e22, exponent -= 22;
    while (exponent < -22) value /= 1e22, exponent += 22;
    value = exponent >= 0 ? value * POWERS[exponent] : value / POWERS[-exponent];
    return (float)value;
}

static void read_number(Cursor *c, Token *t) {
    const char *at = c->at;
    if (at[0] == '0' && (at[1] == 'x' || at[1] == 'X')) {
        u64 value = 0;
        at += 2;
        for (;; at++) {
            int d = is_digit(*at) ? *at - '0' : (*at >= 'a' && *at <= 'f') ? *at - 'a' + 10 : (*at >= 'A' && *at <= 'F') ? *at - 'A' + 10 : -1;
            if (d < 0) break;
            value = value * 16 + (u64)d;
        }
        if (value > 0xFFFFFFFFull) fail_at(c->line, "hexadecimal number too large", 0);
        t->kind = TOKEN_INT;
        t->value = (u32)value;
    } else {
        u64 digits = 0;
        i32 exponent = 0;
        int is_float = 0, significant = 0;
        for (; is_digit(*at); at++) {
            if (significant < 18) digits = digits * 10 + (u64)(*at - '0'), significant += digits != 0;
            else exponent++;
        }
        if (*at == '.') {
            is_float = 1;
            for (at++; is_digit(*at); at++)
                if (significant < 18) digits = digits * 10 + (u64)(*at - '0'), significant += digits != 0, exponent--;
        }
        if (*at == 'e' || *at == 'E') {
            is_float = 1;
            at++;
            int negative = *at == '-';
            if (*at == '-' || *at == '+') at++;
            if (!is_digit(*at)) fail_at(c->line, "an exponent needs digits", 0);
            i32 e = 0;
            while (is_digit(*at)) e = e * 10 + (*at++ - '0');
            exponent += negative ? -e : e;
        }
        if (*at == 'f' || *at == 'F') is_float = 1, at++;
        if (is_float) {
            t->kind = TOKEN_FLOAT;
            t->value = float_bits(decimal(digits, exponent));
        } else {
            if (digits > 0xFFFFFFFFull) fail_at(c->line, "number too large", 0);
            t->kind = TOKEN_INT;
            t->value = (u32)digits;
        }
    }
    if (t->kind == TOKEN_INT && (*at == 'u' || *at == 'U')) t->kind = TOKEN_UINT, at++;
    if (is_letter(*at) || is_digit(*at)) fail_at(c->line, "malformed number", 0);
    c->at = at;
}

static void lex(const char *text) {
    static const struct { const char *text; u32 code; } LONG[] = {
        { "<<=", P_SHIFT_LEFT_ASSIGN }, { ">>=", P_SHIFT_RIGHT_ASSIGN }, { "++", P_INCREMENT }, { "--", P_DECREMENT },
        { "+=", P_ADD_ASSIGN }, { "-=", P_SUBTRACT_ASSIGN }, { "*=", P_MULTIPLY_ASSIGN }, { "/=", P_DIVIDE_ASSIGN },
        { "%=", P_MODULO_ASSIGN }, { "&=", P_AND_ASSIGN }, { "|=", P_OR_ASSIGN }, { "^=", P_XOR_ASSIGN }, { "==", P_EQUAL },
        { "!=", P_NOT_EQUAL }, { "<=", P_LESS_EQUAL }, { ">=", P_GREATER_EQUAL }, { "&&", P_LOGICAL_AND }, { "||", P_LOGICAL_OR },
        { "<<", P_SHIFT_LEFT }, { ">>", P_SHIFT_RIGHT } };
    Cursor c = { text, 1 };
    tokens = 0;
    token_count = 0;
    for (;;) {
        while (*c.at == ' ' || *c.at == '\t' || *c.at == '\r' || *c.at == '\n') c.line += *c.at++ == '\n';
        if (c.at[0] == '/' && c.at[1] == '/') {
            while (*c.at && *c.at != '\n') c.at++;
            continue;
        }
        if (c.at[0] == '/' && c.at[1] == '*') {
            u32 start = c.line;
            for (c.at += 2; !(c.at[0] == '*' && c.at[1] == '/'); c.at++) {
                if (!*c.at) fail_at(start, "comment never closed", 0);
                c.line += *c.at == '\n';
            }
            c.at += 2;
            continue;
        }
        Token t = { TOKEN_END, 0, 0, 0, c.line };
        if (!*c.at) {
            APPEND(tokens, token_count, t);
            return;
        }
        if (is_letter(*c.at)) {
            const char *start = c.at;
            while (is_letter(*c.at) || is_digit(*c.at)) c.at++;
            t.kind = TOKEN_NAME;
            t.name = intern(start, (u32)(c.at - start));
        } else if (is_digit(*c.at) || (c.at[0] == '.' && is_digit(c.at[1]))) {
            read_number(&c, &t);
        } else {
            t.kind = TOKEN_PUNCTUATION;
            t.punctuation = (u8)*c.at;
            for (u32 i = 0; i < sizeof LONG / sizeof LONG[0]; i++) {
                u32 n = (u32)text_length(LONG[i].text), k = 0;
                while (k < n && c.at[k] == LONG[i].text[k]) k++;
                if (k == n) {
                    t.punctuation = LONG[i].code;
                    c.at += n - 1;
                    break;
                }
            }
            if (t.punctuation < 256) {
                const char *allowed = "+-*/%=<>!&|^~?:;,.()[]{}";
                while (*allowed && (u8)*allowed != t.punctuation) allowed++;
                if (!*allowed) fail_at(c.line, "unexpected character", (char[]){ (char)t.punctuation, 0 });
            }
            c.at++;
        }
        APPEND(tokens, token_count, t);
    }
}

/* ---------------------------------------------------------------- types */

static Type void_type = { KIND_VOID };
static Type numerics[4][4][4];   /* base, rows - 1, columns - 1 */
static Type samplers[4];
static Type images[3];
static const Type **array_types;   /* interned per compile */
static u32 array_type_count;

const Type *numeric_type(Base base, u32 rows, u32 columns) {
    Type *t = &numerics[base][rows - 1][columns - 1];
    t->kind = KIND_NUMERIC, t->base = base, t->rows = rows, t->columns = columns;
    return t;
}

static const Type *scalar(Base base) { return numeric_type(base, 1, 1); }

static const Type *sampler_type(SamplerKind kind) {
    samplers[kind].kind = KIND_SAMPLER;
    samplers[kind].sampler = kind;
    return &samplers[kind];
}

static const Type *image_type(ImageFormat format) {
    images[format].kind = KIND_IMAGE;
    images[format].format = format;
    images[format].base = BASE_FLOAT;
    return &images[format];
}

static const Type *array_of(const Type *element, u32 length) {
    for (u32 i = 0; i < array_type_count; i++)
        if (array_types[i]->element == element && array_types[i]->length == length) return array_types[i];
    Type *t = grab(sizeof *t);
    t->kind = KIND_ARRAY, t->element = element, t->length = length;
    APPEND(array_types, array_type_count, t);
    return t;
}

static int is_scalar(const Type *t) { return t->kind == KIND_NUMERIC && t->rows == 1 && t->columns == 1; }
static int is_vector(const Type *t) { return t->kind == KIND_NUMERIC && t->rows > 1 && t->columns == 1; }
static int is_matrix(const Type *t) { return t->kind == KIND_NUMERIC && t->columns > 1; }
static int is_number(const Type *t) { return t->kind == KIND_NUMERIC && t->base != BASE_BOOL; }
static int is_integer(const Type *t) { return t->kind == KIND_NUMERIC && (t->base == BASE_INT || t->base == BASE_UINT); }
static int is_bool(const Type *t) { return t == scalar(BASE_BOOL); }

static void type_name(const Type *t, char *out) {   /* for error messages */
    static const char *const BASES[] = { "b", "i", "u", "" }, *const SCALARS[] = { "bool", "int", "uint", "float" };
    static const char *const SAMPLERS[] = { "sampler2D", "samplerCube", "sampler2DShadow", "samplerCubeArrayShadow" };
    char *o = out;
    switch (t->kind) {
    case KIND_VOID: o = append_text(o, "void"); break;
    case KIND_NUMERIC:
        if (t->columns > 1) o = append_number(append_text(o, "mat"), t->columns);
        else if (t->rows > 1) o = append_number(append_text(append_text(o, BASES[t->base]), "vec"), t->rows);
        else o = append_text(o, SCALARS[t->base]);
        break;
    case KIND_SAMPLER: o = append_text(o, SAMPLERS[t->sampler]); break;
    case KIND_IMAGE: o = append_text(o, "image2D"); break;
    case KIND_STRUCT: o = append_text(o, t->name); break;
    case KIND_ARRAY:
        type_name(t->element, o);
        o += text_length(o);
        o = append_text(append_number(append_text(o, "["), t->length), "]");
        break;
    }
    *o = 0;
}

/* ---------------------------------------------------------------- scopes */

typedef struct { const char *name; Symbol *symbol; const Type *type; u32 depth; } Binding;   /* a variable, or a struct's name */
static Binding *bindings;
static u32 binding_count, depth;
static Function **functions;
static u32 function_count;
static Shader *shader;
static Function *current_function;
static u32 loop_depth;

static Binding *find(const char *name) {
    for (u32 i = binding_count; i-- > 0;)
        if (bindings[i].name == name) return &bindings[i];
    return 0;
}

static void bind(u32 line, const char *name, Symbol *symbol, const Type *type) {
    for (u32 i = binding_count; i-- > 0 && bindings[i].depth == depth;)
        if (bindings[i].name == name) fail_at(line, "already declared:", name);
    Binding b = { name, symbol, type, depth };
    APPEND(bindings, binding_count, b);
}

static void leave_scope(void) {
    while (binding_count && bindings[binding_count - 1].depth == depth) binding_count--;
    depth--;
}

static Symbol *new_symbol(const char *name, const Type *type, Storage storage) {
    Symbol *s = grab(sizeof *s);
    s->name = name, s->type = type, s->storage = storage, s->location = -1, s->binding = -1;
    return s;
}

static const Type *builtin_type_named(const char *name) {
    static const char *const SCALARS[] = { "bool", "int", "uint", "float" }, *const PREFIXES[] = { "bvec", "ivec", "uvec", "vec" };
    static const char *const SAMPLERS[] = { "sampler2D", "samplerCube", "sampler2DShadow", "samplerCubeArrayShadow" };
    if (name == word("void")) return &void_type;
    for (u32 b = 0; b < 4; b++) {
        if (name == word(SCALARS[b])) return scalar((Base)b);
        for (u32 n = 2; n <= 4; n++) {
            char text[8];
            *append_number(append_text(text, PREFIXES[b]), n) = 0;
            if (name == word(text)) return numeric_type((Base)b, n, 1);
        }
    }
    for (u32 n = 2; n <= 4; n++) {
        char text[8];
        *append_number(append_text(text, "mat"), n) = 0;
        if (name == word(text)) return numeric_type(BASE_FLOAT, n, n);
    }
    for (u32 s = 0; s < 4; s++)
        if (name == word(SAMPLERS[s])) return sampler_type((SamplerKind)s);
    if (name == word("image2D")) return image_type(FORMAT_RGBA16F);   /* the real format comes from layout() */
    return 0;
}

static const Type *type_named(const char *name) {
    const Type *t = builtin_type_named(name);
    if (t) return t;
    Binding *b = find(name);
    return b && b->type ? b->type : 0;
}

/* ---------------------------------------------------------------- tokens */

static Token *peek(void) { return &tokens[position]; }
static Token *peek_at(u32 ahead) { return &tokens[position + ahead < token_count ? position + ahead : token_count - 1]; }
static Token *next(void) { return &tokens[position < token_count - 1 ? position++ : position]; }
static u32 line(void) { return peek()->line; }

static int is_punctuation(Token *t, u32 p) { return t->kind == TOKEN_PUNCTUATION && t->punctuation == p; }
static int is_word(Token *t, const char *text) { return t->kind == TOKEN_NAME && t->name == word(text); }

static int accept(u32 p) {
    if (!is_punctuation(peek(), p)) return 0;
    position++;
    return 1;
}

static int accept_word(const char *text) {
    if (!is_word(peek(), text)) return 0;
    position++;
    return 1;
}

static void expect(u32 p) {
    if (accept(p)) return;
    char text[2] = { (char)p, 0 };
    fail_at(line(), "expected", p < 256 ? text : "operator");
}

static const char *expect_name(void) {
    if (peek()->kind != TOKEN_NAME) fail_at(line(), "a name was expected", 0);
    return next()->name;
}

/* ---------------------------------------------------------------- nodes and constants */

static Node *node(NodeKind kind, u32 at, const Type *type) {
    Node *n = grab(sizeof *n);
    n->kind = kind, n->line = at, n->type = type;
    return n;
}

static Node *constant(u32 at, const Type *type, u32 value) {
    Node *n = node(NODE_CONSTANT, at, type);
    n->value = value;
    return n;
}

static int known(const Node *n, u32 *value) {   /* a scalar whose value is fixed now */
    if (n->kind == NODE_CONSTANT) return *value = n->value, 1;
    if (n->kind == NODE_VARIABLE && n->symbol->folded) return *value = n->symbol->value, 1;
    return 0;
}

static u32 convert_bits(u32 bits, Base from, Base to) {
    float f = bits_float(bits);
    switch (to) {
    case BASE_BOOL: return from == BASE_FLOAT ? f != 0.0f : bits != 0;
    case BASE_INT: return from == BASE_FLOAT ? (u32)(i32)f : bits;
    case BASE_UINT: return from == BASE_FLOAT ? (u32)f : bits;
    case BASE_FLOAT: return float_bits(from == BASE_FLOAT ? f : from == BASE_INT ? (float)(i32)bits : (float)bits);
    }
    return bits;
}

/* The value of a binary operation on two known scalars of one base, or 0 when it cannot be
   folded here (division by zero, or an operation left to the GPU). */
static int fold_binary(NodeKind kind, Base base, u32 a, u32 b, u32 *out) {
    if (base == BASE_FLOAT) {
        float x = bits_float(a), y = bits_float(b), r;
        switch (kind) {
        case NODE_ADD: r = x + y; break;
        case NODE_SUBTRACT: r = x - y; break;
        case NODE_MULTIPLY: r = x * y; break;
        case NODE_DIVIDE: r = x / y; break;
        case NODE_LESS: return *out = x < y, 1;
        case NODE_GREATER: return *out = x > y, 1;
        case NODE_LESS_EQUAL: return *out = x <= y, 1;
        case NODE_GREATER_EQUAL: return *out = x >= y, 1;
        case NODE_EQUAL: return *out = x == y, 1;
        case NODE_NOT_EQUAL: return *out = x != y, 1;
        default: return 0;
        }
        return *out = float_bits(r), 1;
    }
    int is_signed = base == BASE_INT;
    i32 sa = (i32)a, sb = (i32)b;
    switch (kind) {
    case NODE_ADD: return *out = a + b, 1;
    case NODE_SUBTRACT: return *out = a - b, 1;
    case NODE_MULTIPLY: return *out = a * b, 1;
    case NODE_DIVIDE: return b ? (*out = is_signed ? (u32)(sa / sb) : a / b, 1) : 0;
    case NODE_MODULO: return b ? (*out = is_signed ? (u32)(sa % sb) : a % b, 1) : 0;
    case NODE_SHIFT_LEFT: return *out = a << (b & 31), 1;
    case NODE_SHIFT_RIGHT: return *out = is_signed ? (u32)(sa >> (b & 31)) : a >> (b & 31), 1;
    case NODE_BIT_AND: return *out = a & b, 1;
    case NODE_BIT_OR: return *out = a | b, 1;
    case NODE_BIT_XOR: return *out = a ^ b, 1;
    case NODE_LESS: return *out = is_signed ? sa < sb : a < b, 1;
    case NODE_GREATER: return *out = is_signed ? sa > sb : a > b, 1;
    case NODE_LESS_EQUAL: return *out = is_signed ? sa <= sb : a <= b, 1;
    case NODE_GREATER_EQUAL: return *out = is_signed ? sa >= sb : a >= b, 1;
    case NODE_EQUAL: return *out = a == b, 1;
    case NODE_NOT_EQUAL: return *out = a != b, 1;
    case NODE_LOGICAL_AND: return *out = a && b, 1;
    case NODE_LOGICAL_OR: return *out = a || b, 1;
    default: return 0;
    }
}

/* ---------------------------------------------------------------- conversions */

static int converts_implicitly(const Type *from, const Type *to) {   /* int to uint, int or uint to float, same shape */
    return from->kind == KIND_NUMERIC && to->kind == KIND_NUMERIC && from->rows == to->rows && from->columns == to->columns &&
           from->base != BASE_BOOL && from->base < to->base;
}

/* n as the given base, keeping its shape: explicit (constructors) or implicit. */
static Node *as_base(Node *n, Base base) {   /* the result takes n's place in any list n was in */
    if (n->type->kind != KIND_NUMERIC || n->type->base == base) return n;
    const Type *to = numeric_type(base, n->type->rows, n->type->columns);
    u32 value;
    Node *c;
    if (is_scalar(n->type) && known(n, &value)) {
        c = constant(n->line, to, convert_bits(value, n->type->base, base));
    } else {
        c = node(NODE_CONVERT, n->line, to);
        c->a = n;
    }
    c->next = n->next;
    n->next = 0;
    return c;
}

static Node *implicitly(Node *n, const Type *to, const char *where) {
    if (n->type == to) return n;
    if (!converts_implicitly(n->type, to)) {
        char have[64], want[64], text[160];
        type_name(n->type, have);
        type_name(to, want);
        *append_text(append_text(append_text(append_text(text, have), " cannot become "), want), where ? " in " : "") = 0;
        if (where) *append_text(text + text_length(text), where) = 0;
        fail_at(n->line, text, 0);
    }
    return as_base(n, to->base);
}

/* ---------------------------------------------------------------- l-values */

static int writable(const Node *n) {
    switch (n->kind) {
    case NODE_VARIABLE: {
        const Symbol *s = n->symbol;
        if (s->storage == STORAGE_BUILTIN)
            return s->builtin == BUILTIN_POSITION || s->builtin == BUILTIN_POINT_SIZE || s->builtin == BUILTIN_FRAG_DEPTH;
        if (s->storage == STORAGE_BLOCK_MEMBER) return s->block->kind == BLOCK_BUFFER && s->block->access != ACCESS_READ_ONLY;
        if (s->storage == STORAGE_PARAMETER) return 1;
        return s->storage == STORAGE_PRIVATE || s->storage == STORAGE_LOCAL || s->storage == STORAGE_OUTPUT || s->storage == STORAGE_SHARED;
    }
    case NODE_FIELD: case NODE_INDEX: return writable(n->a);
    case NODE_SWIZZLE:
        for (u32 i = 0; i < n->count; i++)
            for (u32 j = 0; j < i; j++)
                if (n->swizzle[i] == n->swizzle[j]) return 0;
        return writable(n->a);
    default: return 0;
    }
}

static void need_writable(const Node *n, const char *what) {
    if (!writable(n)) fail_at(n->line, what, 0);
}

/* ---------------------------------------------------------------- expressions */

static Node *expression(void);
static Node *assignment(void);
static Node *conditional(void);

/* + - * / % and the bit operations: unify the bases, then check the shapes. */
static Node *arithmetic(NodeKind kind, Node *a, Node *b, u32 at) {
    const Type *ta = a->type, *tb = b->type;
    int bits = kind == NODE_MODULO || kind == NODE_BIT_AND || kind == NODE_BIT_OR || kind == NODE_BIT_XOR ||
               kind == NODE_SHIFT_LEFT || kind == NODE_SHIFT_RIGHT;
    if (!is_number(ta) || !is_number(tb) || (bits && (!is_integer(ta) || !is_integer(tb))))
        fail_at(at, bits ? "this operator takes integers" : "this operator takes numbers", 0);
    if (kind != NODE_SHIFT_LEFT && kind != NODE_SHIFT_RIGHT) {
        Base base = ta->base > tb->base ? ta->base : tb->base;
        a = as_base(a, base), b = as_base(b, base);
        ta = a->type, tb = b->type;
    }
    const Type *result = 0;
    if (kind == NODE_MULTIPLY && is_matrix(ta) && is_matrix(tb)) {
        if (ta->columns == tb->rows) result = numeric_type(ta->base, ta->rows, tb->columns);
    } else if (kind == NODE_MULTIPLY && is_matrix(ta) && is_vector(tb)) {
        if (ta->columns == tb->rows) result = numeric_type(ta->base, ta->rows, 1);
    } else if (kind == NODE_MULTIPLY && is_vector(ta) && is_matrix(tb)) {
        if (ta->rows == tb->rows) result = numeric_type(ta->base, tb->columns, 1);
    } else if (is_scalar(ta)) {   /* a shift keeps its left side's base */
        result = kind == NODE_SHIFT_LEFT || kind == NODE_SHIFT_RIGHT ? numeric_type(ta->base, tb->rows, 1) : tb;
    } else if (is_scalar(tb) || (ta->rows == tb->rows && ta->columns == tb->columns)) {
        result = ta;
    }
    if (!result || ((is_matrix(ta) || is_matrix(tb)) && bits)) fail_at(at, "these operands' shapes do not fit this operator", 0);
    u32 x, y, folded;
    if (is_scalar(ta) && is_scalar(tb) && known(a, &x) && known(b, &y) && fold_binary(kind, ta->base, x, y, &folded))
        return constant(at, result, folded);
    Node *n = node(kind, at, result);
    n->a = a, n->b = b;
    return n;
}

static Node *comparison(NodeKind kind, Node *a, Node *b, u32 at) {
    if (kind == NODE_LOGICAL_AND || kind == NODE_LOGICAL_OR) {
        if (!is_bool(a->type) || !is_bool(b->type)) fail_at(at, "&& and || take bools", 0);
    } else if (kind == NODE_EQUAL || kind == NODE_NOT_EQUAL) {
        if (a->type->kind == KIND_NUMERIC && b->type->kind == KIND_NUMERIC && a->type->base != b->type->base) {
            Base base = a->type->base > b->type->base ? a->type->base : b->type->base;
            a = as_base(a, base), b = as_base(b, base);
        }
        if (a->type != b->type) fail_at(at, "== and != compare values of one type", 0);
    } else {
        if (!is_scalar(a->type) || !is_scalar(b->type) || !is_number(a->type) || !is_number(b->type))
            fail_at(at, "< > <= >= compare scalar numbers; lessThan() and the like compare vectors", 0);
        Base base = a->type->base > b->type->base ? a->type->base : b->type->base;
        a = as_base(a, base), b = as_base(b, base);
    }
    u32 x, y, folded;
    if (is_scalar(a->type) && known(a, &x) && known(b, &y) && fold_binary(kind, a->type->base, x, y, &folded))
        return constant(at, scalar(BASE_BOOL), folded);
    Node *n = node(kind, at, scalar(BASE_BOOL));
    n->a = a, n->b = b;
    return n;
}

static Node *arguments(u32 *count) {   /* after '(': a list linked through next, up to ')' */
    Node *first = 0, **link = &first;
    *count = 0;
    if (accept(')')) return 0;
    if (is_word(peek(), "void") && is_punctuation(peek_at(1), ')')) {
        position += 2;
        return 0;
    }
    do {
        *link = assignment();
        link = &(*link)->next;
        (*count)++;
    } while (accept(','));
    expect(')');
    return first;
}

/* type(arguments) for vectors, matrices and scalars, normalised for the backends. */
static Node *construct(const Type *type, Node *args, u32 count, u32 at) {
    if (type->kind == KIND_ARRAY) {
        if (count != type->length) fail_at(at, "an array constructor needs one value per element", 0);
        for (Node **a = &args; *a; a = &(*a)->next) {
            Node *rest = (*a)->next;
            *a = implicitly(*a, type->element, "an array constructor");
            (*a)->next = rest;
        }
    } else if (type->kind == KIND_STRUCT) {
        if (count != type->field_count) fail_at(at, "a struct constructor needs one value per field", 0);
        u32 i = 0;
        for (Node **a = &args; *a; a = &(*a)->next, i++) {
            Node *rest = (*a)->next;
            *a = implicitly(*a, type->fields[i].type, "a struct constructor");
            (*a)->next = rest;
        }
    } else if (type->kind != KIND_NUMERIC) {
        fail_at(at, "this type has no constructor", 0);
    } else {
        for (Node *a = args; a; a = a->next)
            if (a->type->kind != KIND_NUMERIC) fail_at(at, "constructors take numbers, vectors and matrices", 0);
        if (is_scalar(type)) {   /* float(x): the first component, converted */
            if (count != 1) fail_at(at, "a scalar constructor takes one value", 0);
            Node *a = args;
            if (!is_scalar(a->type)) {
                Node *first = is_matrix(a->type) ? node(NODE_INDEX, at, numeric_type(a->type->base, a->type->rows, 1)) : a;
                if (first != a) first->a = a, first->b = constant(at, scalar(BASE_INT), 0);
                a = node(NODE_SWIZZLE, at, scalar(a->type->base));
                a->a = first, a->count = 1;
            }
            return as_base(a, type->base);
        }
        if (count == 1 && args->type == type) return args;
        Node *first = args, **link = &first;
        u32 components = 0;
        for (Node *a = args, *rest; a; a = rest) {   /* each argument in the constructor's base */
            rest = a->next;
            Node *c = as_base(a, type->base);
            c->next = 0;
            components += c->type->rows * c->type->columns;
            *link = c;
            link = &c->next;
        }
        if (is_vector(type)) {
            if (count == 1 && is_scalar(first->type)) {
                /* one scalar fills every component: kept as a one-argument construct */
            } else if (count == 1 && is_vector(first->type) && first->type->rows > type->rows) {
                Node *s = node(NODE_SWIZZLE, at, type);
                s->a = first, s->count = type->rows;
                for (u32 i = 0; i < type->rows; i++) s->swizzle[i] = (u8)i;
                return s;
            } else if (components != type->rows) {
                fail_at(at, "a vector constructor needs exactly as many components as the vector", 0);
            }
            for (Node *a = first; a; a = a->next)
                if (is_matrix(a->type)) fail_at(at, "matrices in vector constructors are not supported", 0);
        } else {   /* matrix */
            if (count == 1 && (is_scalar(first->type) || is_matrix(first->type))) {
                /* a scalar on the diagonal, or another matrix resized: kept as a one-argument construct */
            } else if (components == type->rows * type->columns && count == type->rows * type->columns) {
                Node *columns = 0, **column_link = &columns, *a = first;   /* scalars grouped into columns */
                for (u32 c = 0; c < type->columns; c++) {
                    Node *column = node(NODE_CONSTRUCT, at, numeric_type(type->base, type->rows, 1));
                    column->a = a;
                    column->count = type->rows;
                    for (u32 r = 1; r < type->rows; r++) a = a->next;
                    Node *after = a->next;
                    a->next = 0;
                    a = after;
                    *column_link = column;
                    column_link = &column->next;
                }
                first = columns;
                count = type->columns;
            } else {
                for (Node *a = first; a; a = a->next)
                    if (a->type != numeric_type(type->base, type->rows, 1)) fail_at(at, "a matrix constructor takes columns, or every component", 0);
                if (count != type->columns) fail_at(at, "a matrix constructor takes one column per column", 0);
            }
        }
        args = first;
    }
    Node *n = node(NODE_CONSTRUCT, at, type);
    n->a = args, n->count = count;
    return n;
}

/* ---------------------------------------------------------------- builtin functions */

#define BUILTIN_NAME(id, name, signatures) name,
#define BUILTIN_SIGNATURES(id, name, signatures) signatures,
static const char *const BUILTIN_NAMES[] = { BUILTIN_FUNCTIONS(BUILTIN_NAME) };
static const char *const BUILTIN_SIGNATURE_TEXT[] = { BUILTIN_FUNCTIONS(BUILTIN_SIGNATURES) };

/* One type in a signature, given the generic size n (0 while unknown). Returns 0 when the code is
   generic and n is still open; sets *generic for a generic code. */
static const Type *signature_type(const char *code, u32 length, u32 n, int *generic, u32 *low, u32 *high) {
    *generic = 0;
    if (length == 1 && code[0] == '-') return &void_type;
    if (code[0] == 's') {
        if (length == 2 && code[1] == '2') return sampler_type(SAMPLER_2D);
        if (length == 2 && code[1] == 'c') return sampler_type(SAMPLER_CUBE);
        if (length == 3) return sampler_type(SAMPLER_2D_SHADOW);
        return sampler_type(SAMPLER_CUBE_ARRAY_SHADOW);
    }
    if (code[0] == 'i' && code[1] == 'm') return 0;   /* any image */
    Base base = code[0] == 'f' ? BASE_FLOAT : code[0] == 'i' ? BASE_INT : code[0] == 'u' ? BASE_UINT : BASE_BOOL;
    if (code[1] == 'n' || code[1] == 'v') {
        *generic = 1;
        *low = code[1] == 'n' ? 1 : 2, *high = 4;
        return n ? numeric_type(base, n, 1) : 0;
    }
    return numeric_type(base, (u32)(code[1] - '0'), 1);
}

static Node *call_builtin(u32 builtin, Node *args, u32 count, u32 at) {
    const char *text = BUILTIN_SIGNATURE_TEXT[builtin];
    int best_overload = -1, best_cost = 1 << 30;
    u32 best_n = 0;
    for (int overload = 0; *text; overload++) {
        const char *end = text;
        while (*end && *end != '|') end++;
        /* the codes: the return type first, then one per parameter */
        const char *codes[6];
        u32 lengths[6], code_count = 0;
        for (const char *c = text; c < end;) {
            while (*c == ' ') c++;
            const char *start = c;
            while (c < end && *c != ' ') c++;
            codes[code_count] = start, lengths[code_count++] = (u32)(c - start);
        }
        if (code_count - 1 == count) {
            u32 n = 0, low, high;
            int generic, cost = 0, fits = 1;
            Node *a = args;
            for (u32 p = 1; p < code_count && fits; p++, a = a->next) {   /* bind n from the first generic argument */
                signature_type(codes[p], lengths[p], 0, &generic, &low, &high);
                if (generic && !n && is_scalar(a->type) + is_vector(a->type) && a->type->rows >= low && a->type->rows <= high) n = a->type->rows;
            }
            a = args;
            for (u32 p = 1; p < code_count && fits; p++, a = a->next) {
                const Type *want = signature_type(codes[p], lengths[p], n, &generic, &low, &high);
                if (codes[p][0] == 'i' && codes[p][1] == 'm') fits = a->type->kind == KIND_IMAGE;
                else if (!want) fits = 0;
                else if (generic && (n < low || n > high)) fits = 0;
                else if (a->type == want) continue;
                else if (converts_implicitly(a->type, want)) cost++;
                else fits = 0;
            }
            if (fits && cost < best_cost) best_overload = overload, best_cost = cost, best_n = n;
        }
        text = *end ? end + 1 : end;
    }
    if (best_overload < 0) fail_at(at, "no version of this function takes these arguments:", BUILTIN_NAMES[builtin]);
    /* convert the arguments to the chosen signature */
    text = BUILTIN_SIGNATURE_TEXT[builtin];
    for (int skip = best_overload; skip; skip--) {
        while (*text != '|') text++;
        text++;
    }
    const char *codes[6], *c = text;
    u32 lengths[6], code_count = 0, low, high;
    int generic;
    while (*c && *c != '|') {
        while (*c == ' ') c++;
        const char *start = c;
        while (*c && *c != ' ' && *c != '|') c++;
        codes[code_count] = start, lengths[code_count++] = (u32)(c - start);
    }
    Node *first = args, **link = &first;
    for (u32 p = 1; p < code_count; p++) {
        Node *a = *link, *rest = a->next;
        const Type *want = signature_type(codes[p], lengths[p], best_n, &generic, &low, &high);
        if (want && a->type != want) *link = as_base(a, want->base);
        (*link)->next = rest;
        link = &(*link)->next;
    }
    if (builtin == BUILTIN_ATOMIC_ADD) {
        Node *target = first;
        while (target->kind == NODE_INDEX || target->kind == NODE_FIELD) target = target->a;
        if (target->kind != NODE_VARIABLE || (target->symbol->storage != STORAGE_SHARED && target->symbol->storage != STORAGE_BLOCK_MEMBER))
            fail_at(at, "atomicAdd works on shared variables and buffer members", 0);
        need_writable(first, "atomicAdd needs a variable it may write");
    }
    if ((builtin == BUILTIN_DFDX || builtin == BUILTIN_DFDY || builtin == BUILTIN_FWIDTH) && shader->stage != STAGE_FRAGMENT)
        fail_at(at, "derivatives exist only in fragment shaders", 0);
    if (builtin == BUILTIN_BARRIER && shader->stage != STAGE_COMPUTE) fail_at(at, "barrier() belongs in compute shaders", 0);
    Node *n = node(NODE_BUILTIN_CALL, at, signature_type(codes[0], lengths[0], best_n, &generic, &low, &high));
    n->builtin = builtin, n->overload = (u32)best_overload, n->a = first, n->count = count;
    return n;
}

static Node *call_function(const char *name, Node *args, u32 count, u32 at) {
    Function *best = 0;
    int best_cost = 1 << 30;
    for (u32 f = 0; f < function_count; f++) {
        Function *fn = functions[f];
        if (fn->name != name || fn->parameter_count != count) continue;
        int cost = 0, fits = 1;
        Node *a = args;
        for (u32 p = 0; p < count && fits; p++, a = a->next) {
            const Type *want = fn->parameters[p]->type;
            if (a->type == want) continue;
            if (fn->parameters[p]->mode == PARAMETER_IN && converts_implicitly(a->type, want)) cost++;
            else fits = 0;
        }
        if (fits && cost < best_cost) best = fn, best_cost = cost;
    }
    if (!best) {
        for (u32 b = 0; b < BUILTIN_FUNCTION_COUNT; b++)
            if (word(BUILTIN_NAMES[b]) == name) return call_builtin(b, args, count, at);
        for (u32 f = 0; f < function_count; f++)
            if (functions[f]->name == name) fail_at(at, "no version of this function takes these arguments:", name);
        fail_at(at, "unknown function", name);
    }
    Node *first = args, **link = &first;
    for (u32 p = 0; p < count; p++) {
        Node *a = *link, *rest = a->next;
        if (best->parameters[p]->mode != PARAMETER_IN) need_writable(a, "an out or inout argument must be a variable it may write");
        else *link = implicitly(a, best->parameters[p]->type, "a function argument");
        (*link)->next = rest;
        link = &(*link)->next;
    }
    Node *n = node(NODE_CALL, at, best->return_type);
    n->function = best, n->a = first, n->count = count;
    return n;
}

/* ---------------------------------------------------------------- primary and postfix */

static u32 constant_integer(int may_be_zero) {   /* an array size or layout value: a folded integer expression */
    Node *n = conditional();
    u32 value;
    if (!is_integer(n->type) || !is_scalar(n->type) || !known(n, &value)) fail_at(n->line, "a constant integer was expected", 0);
    if ((i32)value < !may_be_zero) fail_at(n->line, may_be_zero ? "this value cannot be negative" : "a size must be positive", 0);
    return value;
}
#define constant_count() constant_integer(0)

static Node *primary(void) {
    Token *t = next();
    u32 at = t->line;
    switch (t->kind) {
    case TOKEN_INT: return constant(at, scalar(BASE_INT), t->value);
    case TOKEN_UINT: return constant(at, scalar(BASE_UINT), t->value);
    case TOKEN_FLOAT: return constant(at, scalar(BASE_FLOAT), t->value);
    case TOKEN_PUNCTUATION:
        if (t->punctuation == '(') {
            Node *n = expression();
            expect(')');
            return n;
        }
        fail_at(at, "an expression was expected", 0);
    case TOKEN_END: fail_at(at, "the source ended inside an expression", 0);
    case TOKEN_NAME: break;
    }
    if (t->name == word("true") || t->name == word("false")) return constant(at, scalar(BASE_BOOL), t->name == word("true"));
    const Type *type = type_named(t->name);
    if (type) {   /* a constructor, perhaps of an array: type[n](...) */
        if (accept('[')) {
            u32 length = is_punctuation(peek(), ']') ? 0 : constant_count();
            expect(']');
            type = array_of(type, length);
        }
        expect('(');
        u32 count;
        Node *args = arguments(&count);
        if (type->kind == KIND_ARRAY && type->length == 0) type = array_of(type->element, count);
        return construct(type, args, count, at);
    }
    if (is_punctuation(peek(), '(')) {
        position++;
        u32 count;
        Node *args = arguments(&count);
        return call_function(t->name, args, count, at);
    }
    Binding *b = find(t->name);
    if (!b || !b->symbol) fail_at(at, "unknown name", t->name);
    Node *n = node(NODE_VARIABLE, at, b->symbol->type);
    n->symbol = b->symbol;
    if (b->symbol->folded) return constant(at, b->symbol->type, b->symbol->value);
    return n;
}

static int swizzle_letter(char c, u8 *index) {
    static const char *const SETS[] = { "xyzw", "rgba", "stpq" };
    for (u32 s = 0; s < 3; s++)
        for (u8 i = 0; i < 4; i++)
            if (SETS[s][i] == c) return *index = i, (int)s + 1;
    return 0;
}

static Node *postfix(Node *n) {
    for (;;) {
        u32 at = line();
        if (accept('[')) {
            Node *index = expression();
            expect(']');
            if (!is_integer(index->type) || !is_scalar(index->type)) fail_at(at, "an index must be an int or uint", 0);
            const Type *t = n->type, *result;
            if (t->kind == KIND_ARRAY) result = t->element;
            else if (is_matrix(t)) result = numeric_type(t->base, t->rows, 1);
            else if (is_vector(t)) result = scalar(t->base);
            else fail_at(at, "only arrays, vectors and matrices take an index", 0);
            u32 value;
            if (t->kind == KIND_ARRAY && t->length && known(index, &value) && value >= t->length) fail_at(at, "index past the end of the array", 0);
            Node *i = node(NODE_INDEX, at, result);
            i->a = n, i->b = index;
            n = i;
        } else if (accept('.')) {
            const char *name = expect_name();
            if (n->type->kind == KIND_STRUCT) {
                u32 f = 0;
                while (f < n->type->field_count && n->type->fields[f].name != name) f++;
                if (f == n->type->field_count) fail_at(at, "no such field:", name);
                Node *field = node(NODE_FIELD, at, n->type->fields[f].type);
                field->a = n, field->index = f;
                n = field;
            } else if (n->type->kind == KIND_NUMERIC && n->type->columns == 1) {
                u32 count = (u32)text_length(name);
                int set = 0;
                Node *s = node(NODE_SWIZZLE, at, 0);
                if (count > 4) fail_at(at, "a swizzle takes at most four components", 0);
                for (u32 i = 0; i < count; i++) {
                    int this_set = swizzle_letter(name[i], &s->swizzle[i]);
                    if (!this_set || (set && this_set != set) || s->swizzle[i] >= n->type->rows) fail_at(at, "not a swizzle of this vector:", name);
                    set = this_set;
                }
                s->a = n, s->count = count, s->type = numeric_type(n->type->base, count, 1);
                n = s;
            } else {
                fail_at(at, "this value has no fields:", name);
            }
        } else if (is_punctuation(peek(), P_INCREMENT) || is_punctuation(peek(), P_DECREMENT)) {
            int up = next()->punctuation == P_INCREMENT;
            need_writable(n, "++ and -- need a variable they may write");
            if (!is_number(n->type)) fail_at(at, "++ and -- take numbers", 0);
            Node *step = node(up ? NODE_POST_INCREMENT : NODE_POST_DECREMENT, at, n->type);
            step->a = n;
            n = step;
        } else {
            return n;
        }
    }
}

static Node *unary(void) {
    u32 at = line();
    Token *t = peek();
    if (t->kind == TOKEN_PUNCTUATION) {
        u32 p = t->punctuation;
        if (p == '-' || p == '+' || p == '!' || p == '~' || p == P_INCREMENT || p == P_DECREMENT) {
            position++;
            Node *a = unary();
            if (p == '+') {
                if (!is_number(a->type)) fail_at(at, "+ takes numbers", 0);
                return a;
            }
            if (p == P_INCREMENT || p == P_DECREMENT) {
                need_writable(a, "++ and -- need a variable they may write");
                if (!is_number(a->type)) fail_at(at, "++ and -- take numbers", 0);
                Node *n = node(p == P_INCREMENT ? NODE_PRE_INCREMENT : NODE_PRE_DECREMENT, at, a->type);
                n->a = a;
                return n;
            }
            u32 value;
            if (p == '-') {
                if (!is_number(a->type)) fail_at(at, "- takes numbers", 0);
                if (is_scalar(a->type) && known(a, &value))
                    return constant(at, a->type, a->type->base == BASE_FLOAT ? value ^ 0x80000000u : (u32)-(i32)value);
            } else if (p == '!') {
                if (!is_bool(a->type)) fail_at(at, "! takes a bool", 0);
                if (known(a, &value)) return constant(at, a->type, !value);
            } else if (!is_integer(a->type)) {
                fail_at(at, "~ takes integers", 0);
            }
            Node *n = node(p == '-' ? NODE_NEGATE : p == '!' ? NODE_NOT : NODE_BIT_NOT, at, a->type);
            n->a = a;
            return n;
        }
    }
    return postfix(primary());
}

static int precedence(Token *t, NodeKind *kind) {
    if (t->kind != TOKEN_PUNCTUATION) return 0;
    switch (t->punctuation) {
    case P_LOGICAL_OR: *kind = NODE_LOGICAL_OR; return 1;
    case P_LOGICAL_AND: *kind = NODE_LOGICAL_AND; return 2;
    case '|': *kind = NODE_BIT_OR; return 3;
    case '^': *kind = NODE_BIT_XOR; return 4;
    case '&': *kind = NODE_BIT_AND; return 5;
    case P_EQUAL: *kind = NODE_EQUAL; return 6;
    case P_NOT_EQUAL: *kind = NODE_NOT_EQUAL; return 6;
    case '<': *kind = NODE_LESS; return 7;
    case '>': *kind = NODE_GREATER; return 7;
    case P_LESS_EQUAL: *kind = NODE_LESS_EQUAL; return 7;
    case P_GREATER_EQUAL: *kind = NODE_GREATER_EQUAL; return 7;
    case P_SHIFT_LEFT: *kind = NODE_SHIFT_LEFT; return 8;
    case P_SHIFT_RIGHT: *kind = NODE_SHIFT_RIGHT; return 8;
    case '+': *kind = NODE_ADD; return 9;
    case '-': *kind = NODE_SUBTRACT; return 9;
    case '*': *kind = NODE_MULTIPLY; return 10;
    case '/': *kind = NODE_DIVIDE; return 10;
    case '%': *kind = NODE_MODULO; return 10;
    default: return 0;
    }
}

static Node *binary(int lowest) {
    Node *a = unary();
    for (;;) {
        NodeKind kind;
        int p = precedence(peek(), &kind);
        if (!p || p < lowest) return a;
        u32 at = next()->line;
        Node *b = binary(p + 1);
        int compares = kind == NODE_LOGICAL_AND || kind == NODE_LOGICAL_OR || (kind >= NODE_LESS && kind <= NODE_NOT_EQUAL);
        a = compares ? comparison(kind, a, b, at) : arithmetic(kind, a, b, at);
    }
}

static Node *conditional(void) {
    Node *a = binary(1);
    u32 at = line();
    if (!accept('?')) return a;
    if (!is_bool(a->type)) fail_at(at, "?: needs a bool condition", 0);
    Node *b = assignment();
    expect(':');
    Node *c = assignment();
    if (b->type != c->type && b->type->kind == KIND_NUMERIC && c->type->kind == KIND_NUMERIC) {
        if (converts_implicitly(b->type, c->type)) b = as_base(b, c->type->base);
        else if (converts_implicitly(c->type, b->type)) c = as_base(c, b->type->base);
    }
    if (b->type != c->type) fail_at(at, "both sides of ?: must have one type", 0);
    u32 value;
    if (known(a, &value)) return value ? b : c;
    Node *n = node(NODE_SELECT, at, b->type);
    n->a = a, n->b = b, n->c = c;
    return n;
}

static Node *assignment(void) {
    Node *a = conditional();
    static const struct { u32 punctuation; NodeKind kind; } OPERATORS[] = {
        { '=', NODE_ASSIGN }, { P_ADD_ASSIGN, NODE_ADD }, { P_SUBTRACT_ASSIGN, NODE_SUBTRACT }, { P_MULTIPLY_ASSIGN, NODE_MULTIPLY },
        { P_DIVIDE_ASSIGN, NODE_DIVIDE }, { P_MODULO_ASSIGN, NODE_MODULO }, { P_SHIFT_LEFT_ASSIGN, NODE_SHIFT_LEFT },
        { P_SHIFT_RIGHT_ASSIGN, NODE_SHIFT_RIGHT }, { P_AND_ASSIGN, NODE_BIT_AND }, { P_OR_ASSIGN, NODE_BIT_OR }, { P_XOR_ASSIGN, NODE_BIT_XOR } };
    Token *t = peek();
    for (u32 i = 0; i < sizeof OPERATORS / sizeof OPERATORS[0]; i++) {
        if (!is_punctuation(t, OPERATORS[i].punctuation)) continue;
        u32 at = next()->line;
        need_writable(a, "the left of an assignment must be a variable it may write");
        Node *b = assignment();
        if (OPERATORS[i].kind == NODE_ASSIGN) {
            b = implicitly(b, a->type, "an assignment");
        } else {   /* a op= b must give a's type back */
            Node *result = arithmetic(OPERATORS[i].kind, a, b, at);
            if (result->type != a->type) fail_at(at, "this compound assignment would change the variable's type", 0);
            if (result->kind == OPERATORS[i].kind) b = result->b;   /* b converted to a's base */
        }
        Node *n = node(NODE_ASSIGN, at, a->type);
        n->a = a, n->b = b, n->operation = OPERATORS[i].kind;
        return n;
    }
    return a;
}

static Node *expression(void) {
    Node *a = assignment();
    while (is_punctuation(peek(), ',')) {
        u32 at = next()->line;
        Node *n = node(NODE_COMMA, at, 0);
        n->a = a, n->b = assignment();
        n->type = n->b->type;
        a = n;
    }
    return a;
}

/* ---------------------------------------------------------------- declarations */

static const Type *array_suffix(const Type *type) {   /* name[n] after a declared name */
    if (!accept('[')) return type;
    u32 length = is_punctuation(peek(), ']') ? 0 : constant_count();
    expect(']');
    return array_of(type, length);
}

/* One declared variable with an optional initializer: constants fold when they are scalars. */
static Symbol *declare_variable(const char *name, const Type *type, Storage storage, u32 at) {
    if (type->kind == KIND_VOID) fail_at(at, "a variable cannot be void:", name);
    Symbol *s = new_symbol(name, type, storage);
    if (accept('=')) {
        Node *init = assignment();
        if (type->kind == KIND_ARRAY && type->length == 0 && init->type->kind == KIND_ARRAY && init->type->element == type->element)
            s->type = type = init->type;
        s->initializer = implicitly(init, type, "an initializer");
        u32 value;
        if (storage == STORAGE_CONSTANT && is_scalar(type) && known(s->initializer, &value)) s->folded = 1, s->value = value;
    } else if (storage == STORAGE_CONSTANT) {
        fail_at(at, "a const needs a value:", name);
    }
    bind(at, name, s, 0);
    return s;
}

/* One NODE_DECLARE per declared name, linked through next like any run of statements. */
static Node *local_declaration(int is_const) {
    const Type *base_type = type_named(expect_name());
    Node *first = 0, **link = &first;
    do {
        u32 name_line = line();
        const char *name = expect_name();
        const Type *type = array_suffix(base_type);
        Node *d = node(NODE_DECLARE, name_line, 0);
        d->symbol = declare_variable(name, type, is_const ? STORAGE_CONSTANT : STORAGE_LOCAL, name_line);
        *link = d;
        link = &d->next;
    } while (accept(','));
    expect(';');
    return first;
}

static int starts_declaration(void) {
    Token *t = peek();
    if (is_word(t, "const")) return 1;
    return t->kind == TOKEN_NAME && type_named(t->name) && peek_at(1)->kind == TOKEN_NAME;
}

/* ---------------------------------------------------------------- statements */

static Node *statement(void);

static Node *condition(void) {
    expect('(');
    Node *c = expression();
    expect(')');
    if (!is_bool(c->type)) fail_at(c->line, "a condition must be a bool", 0);
    return c;
}

static Node *block_statement(int new_scope) {   /* after '{' */
    u32 at = line();
    if (new_scope) depth++;
    Node *b = node(NODE_BLOCK, at, 0), **link = &b->a;
    while (!accept('}')) {
        if (peek()->kind == TOKEN_END) fail_at(at, "this block is never closed", 0);
        Node *s = statement();
        if (!s) continue;
        *link = s;
        while (s->next) s = s->next;   /* a declaration of several names is several statements */
        link = &s->next;
    }
    if (new_scope) leave_scope();
    return b;
}

static Node *statement(void) {
    u32 at = line();
    if (accept(';')) return 0;
    if (accept('{')) return block_statement(1);
    if (accept_word("if")) {
        Node *n = node(NODE_IF, at, 0);
        n->a = condition();
        depth++;
        n->b = statement();
        leave_scope();
        if (accept_word("else")) {
            depth++;
            n->c = statement();
            leave_scope();
        }
        return n;
    }
    if (accept_word("for")) {
        Node *n = node(NODE_FOR, at, 0);
        depth++;
        expect('(');
        if (!accept(';')) {
            if (starts_declaration()) n->a = local_declaration(accept_word("const"));
            else {
                n->a = node(NODE_EXPRESSION, at, 0);
                n->a->a = expression();
                expect(';');
            }
        }
        if (!accept(';')) {
            n->b = expression();
            if (!is_bool(n->b->type)) fail_at(at, "a for loop's condition must be a bool", 0);
            expect(';');
        }
        if (!accept(')')) {
            n->c = expression();
            expect(')');
        }
        loop_depth++;
        n->d = statement();
        loop_depth--;
        leave_scope();
        return n;
    }
    if (accept_word("while")) {
        Node *n = node(NODE_WHILE, at, 0);
        n->a = condition();
        loop_depth++;
        depth++;
        n->b = statement();
        leave_scope();
        loop_depth--;
        return n;
    }
    if (accept_word("do")) {
        Node *n = node(NODE_DO, at, 0);
        loop_depth++;
        depth++;
        n->a = statement();
        leave_scope();
        loop_depth--;
        if (!accept_word("while")) fail_at(line(), "do needs while", 0);
        n->b = condition();
        expect(';');
        return n;
    }
    if (accept_word("break") || accept_word("continue")) {
        if (!loop_depth) fail_at(at, "break and continue belong in loops", 0);
        expect(';');
        return node(is_word(&tokens[position - 2], "break") ? NODE_BREAK : NODE_CONTINUE, at, 0);
    }
    if (accept_word("return")) {
        Node *n = node(NODE_RETURN, at, 0);
        const Type *want = current_function->return_type;
        if (!accept(';')) {
            if (want->kind == KIND_VOID) fail_at(at, "a void function returns no value", 0);
            n->a = implicitly(expression(), want, "a return");
            expect(';');
        } else if (want->kind != KIND_VOID) {
            fail_at(at, "this function must return a value", 0);
        }
        return n;
    }
    if (accept_word("discard")) {
        if (shader->stage != STAGE_FRAGMENT) fail_at(at, "discard belongs in fragment shaders", 0);
        expect(';');
        return node(NODE_DISCARD, at, 0);
    }
    if (starts_declaration()) return local_declaration(accept_word("const"));
    Node *n = node(NODE_EXPRESSION, at, 0);
    n->a = expression();
    expect(';');
    return n;
}

/* ---------------------------------------------------------------- global declarations */

typedef struct {
    int std140, std430, has_format;
    i32 binding, location;
    ImageFormat format;
    u32 local_size[3];
    int has_local_size;
} Layout;

static Layout layout_qualifiers(void) {
    Layout l = { 0, 0, 0, -1, -1, FORMAT_RGBA16F, { 1, 1, 1 }, 0 };
    expect('(');
    do {
        u32 at = line();
        const char *name = expect_name();
        if (name == word("std140")) l.std140 = 1;
        else if (name == word("std430")) l.std430 = 1;
        else if (name == word("rgba16f")) l.format = FORMAT_RGBA16F, l.has_format = 1;
        else if (name == word("rg16f")) l.format = FORMAT_RG16F, l.has_format = 1;
        else if (name == word("rgba32f")) l.format = FORMAT_RGBA32F, l.has_format = 1;
        else {
            expect('=');
            u32 value = constant_integer(1);
            if (name == word("binding")) l.binding = (i32)value;
            else if (name == word("location")) l.location = (i32)value;
            else if (name == word("local_size_x")) l.local_size[0] = value, l.has_local_size = 1;
            else if (name == word("local_size_y")) l.local_size[1] = value, l.has_local_size = 1;
            else if (name == word("local_size_z")) l.local_size[2] = value, l.has_local_size = 1;
            else fail_at(at, "unsupported layout qualifier", name);
        }
    } while (accept(','));
    expect(')');
    return l;
}

static void add_global(Symbol *s) { APPEND(shader->globals, shader->global_count, s); }

static void interface_block(BlockKind kind, Access access, Layout l, u32 at) {
    Block *block = grab(sizeof *block);
    block->name = expect_name();
    block->kind = kind, block->binding = l.binding, block->access = access;
    if (l.binding < 0) fail_at(at, "a block needs a binding", 0);
    if (kind == BLOCK_UNIFORM ? !l.std140 : !l.std430) fail_at(at, kind == BLOCK_UNIFORM ? "uniform blocks must be std140" : "buffer blocks must be std430", 0);
    expect('{');
    while (!accept('}')) {
        u32 member_line = line();
        const Type *base_type = type_named(expect_name());
        if (!base_type) fail_at(member_line, "a member type was expected", 0);
        do {
            const char *name = expect_name();
            const Type *type = array_suffix(base_type);
            if (type->kind == KIND_ARRAY && !type->length && (kind != BLOCK_BUFFER || !is_punctuation(peek(), ';') || !is_punctuation(peek_at(1), '}')))
                fail_at(member_line, "only a buffer's last member may be an array without a size", 0);
            Symbol *s = new_symbol(name, type, STORAGE_BLOCK_MEMBER);
            s->block = block, s->member = block->member_count, s->access = access;
            APPEND(block->members, block->member_count, s);
            bind(member_line, name, s, 0);
        } while (accept(','));
        expect(';');
    }
    if (!is_punctuation(peek(), ';')) fail_at(line(), "named block instances are not supported", 0);
    expect(';');
    APPEND(shader->blocks, shader->block_count, block);
}

static void function_definition(const Type *return_type, const char *name, u32 at) {
    Function *fn = grab(sizeof *fn);
    fn->name = name, fn->return_type = return_type;
    depth++;
    if (!accept(')')) {
        if (is_word(peek(), "void") && is_punctuation(peek_at(1), ')')) position++;
        else do {
            ParameterMode mode = accept_word("out") ? PARAMETER_OUT : accept_word("inout") ? PARAMETER_INOUT : (accept_word("in"), PARAMETER_IN);
            accept_word("const");
            u32 parameter_line = line();
            const Type *type = type_named(expect_name());
            if (!type || type->kind == KIND_VOID) fail_at(parameter_line, "a parameter type was expected", 0);
            const char *parameter = peek()->kind == TOKEN_NAME ? expect_name() : word("");
            type = array_suffix(type);
            Symbol *s = new_symbol(parameter, type, STORAGE_PARAMETER);
            s->mode = mode;
            APPEND(fn->parameters, fn->parameter_count, s);
            if (*parameter) bind(parameter_line, parameter, s, 0);
        } while (accept(','));
        expect(')');
    }
    /* a prototype, or a second definition of one already declared */
    Function *earlier = 0;
    for (u32 f = 0; f < function_count; f++) {
        Function *other = functions[f];
        if (other->name != name || other->parameter_count != fn->parameter_count) continue;
        u32 p = 0;
        while (p < fn->parameter_count && other->parameters[p]->type == fn->parameters[p]->type) p++;
        if (p == fn->parameter_count) earlier = other;
    }
    if (earlier && earlier->return_type != return_type) fail_at(at, "this function was declared returning another type:", name);
    if (accept(';')) {
        leave_scope();
        if (!earlier) APPEND(functions, function_count, fn);
        return;
    }
    if (earlier && earlier->body) fail_at(at, "this function is already defined:", name);
    if (earlier) {   /* the definition's parameter names win */
        earlier->parameters = fn->parameters;
        fn = earlier;
    } else {
        APPEND(functions, function_count, fn);
    }
    expect('{');
    current_function = fn;
    fn->body = block_statement(0);
    current_function = 0;
    leave_scope();
    if (name == word("main")) {
        if (return_type->kind != KIND_VOID || fn->parameter_count) fail_at(at, "main takes nothing and returns nothing", 0);
        shader->main = fn;
    }
}

static void struct_definition(u32 at) {
    Type *t = grab(sizeof *t);
    t->kind = KIND_STRUCT;
    t->name = expect_name();
    expect('{');
    while (!accept('}')) {
        u32 field_line = line();
        const Type *base_type = type_named(expect_name());
        if (!base_type) fail_at(field_line, "a field type was expected", 0);
        do {
            Field f = { expect_name(), 0 };
            f.type = array_suffix(base_type);
            APPEND(t->fields, t->field_count, f);
        } while (accept(','));
        expect(';');
    }
    expect(';');
    bind(at, t->name, 0, t);
    APPEND(shader->structs, shader->struct_count, t);
}

static void global_declaration(void) {
    u32 at = line();
    Layout l = { 0, 0, 0, -1, -1, FORMAT_RGBA16F, { 1, 1, 1 }, 0 };
    int has_layout = accept_word("layout");
    if (has_layout) l = layout_qualifiers();
    if (accept_word("struct")) return struct_definition(at);
    int flat = accept_word("flat");
    Access access = accept_word("readonly") ? ACCESS_READ_ONLY : accept_word("writeonly") ? ACCESS_WRITE_ONLY : ACCESS_READ_WRITE;
    Storage storage = STORAGE_PRIVATE;
    if (accept_word("const")) storage = STORAGE_CONSTANT;
    else if (accept_word("in")) storage = STORAGE_INPUT;
    else if (accept_word("out")) storage = STORAGE_OUTPUT;
    else if (accept_word("uniform")) storage = STORAGE_UNIFORM;
    else if (accept_word("shared")) storage = STORAGE_SHARED;
    else if (accept_word("buffer")) return interface_block(BLOCK_BUFFER, access, l, at);
    if (access == ACCESS_READ_ONLY || access == ACCESS_WRITE_ONLY) {   /* also written after uniform: uniform readonly image2D */
    } else {
        access = accept_word("readonly") ? ACCESS_READ_ONLY : accept_word("writeonly") ? ACCESS_WRITE_ONLY : ACCESS_READ_WRITE;
    }
    if (storage == STORAGE_INPUT && accept(';')) {   /* layout(local_size_x = ...) in; */
        if (!l.has_local_size || shader->stage != STAGE_COMPUTE) fail_at(at, "only a compute shader's local size is declared this way", 0);
        memcpy(shader->local_size, l.local_size, sizeof l.local_size);
        return;
    }
    if (storage == STORAGE_UNIFORM && peek()->kind == TOKEN_NAME && is_punctuation(peek_at(1), '{')) return interface_block(BLOCK_UNIFORM, access, l, at);
    u32 type_line = line();
    const Type *base_type = type_named(expect_name());
    if (!base_type) fail_at(type_line, "a type was expected", 0);
    if (base_type->kind == KIND_IMAGE) {
        if (!l.has_format) fail_at(at, "an image needs a format in its layout", 0);
        base_type = image_type(l.format);
    }
    u32 name_line = line();
    const char *name = expect_name();
    if (accept('(')) {
        if (has_layout || storage != STORAGE_PRIVATE) fail_at(at, "qualifiers do not belong on functions", 0);
        return function_definition(base_type, name, at);
    }
    for (;;) {
        const Type *type = array_suffix(base_type);
        if (storage == STORAGE_UNIFORM && (type->kind == KIND_SAMPLER || type->kind == KIND_IMAGE)) storage = STORAGE_RESOURCE;
        Symbol *s = declare_variable(name, type, storage, name_line);
        s->flat = flat, s->access = access, s->binding = l.binding, s->location = l.location;
        if (storage == STORAGE_RESOURCE && l.binding < 0) fail_at(name_line, "a sampler or image needs a binding", 0);
        if (storage == STORAGE_UNIFORM && l.location < 0) fail_at(name_line, "a loose uniform needs a location", 0);
        if (s->initializer && storage != STORAGE_CONSTANT && storage != STORAGE_PRIVATE) fail_at(name_line, "only constants and plain globals take initial values", 0);
        if (storage == STORAGE_INPUT && shader->stage == STAGE_VERTEX && l.location < 0) fail_at(name_line, "a vertex input needs a location", 0);
        add_global(s);
        if (!accept(',')) break;
        name_line = line();
        name = expect_name();
    }
    expect(';');
}

/* ---------------------------------------------------------------- what main reaches */

static void reach(Node *n);

static void reach_symbol(Symbol *s) {
    if (s->used) return;
    s->used = 1;
    if (s->block) s->block->used = 1;
    if (s->initializer) reach(s->initializer);
}

static void reach(Node *n) {
    for (; n; n = n->next) {
        if (n->symbol) reach_symbol(n->symbol);
        if (n->function && !n->function->used) {
            n->function->used = 1;
            reach(n->function->body);
        }
        reach(n->a);   /* arguments and statements also follow next, which this loop walks */
        reach(n->b);
        reach(n->c);
        reach(n->d);
    }
}

/* ---------------------------------------------------------------- entry */

static void declare_builtins(ShaderStage stage) {
    static const struct { const char *name; BuiltinVariable which; ShaderStage stage; Base base; u32 rows; } BUILTINS[] = {
        { "gl_VertexID", BUILTIN_VERTEX_ID, STAGE_VERTEX, BASE_INT, 1 },
        { "gl_InstanceID", BUILTIN_INSTANCE_ID, STAGE_VERTEX, BASE_INT, 1 },
        { "gl_Position", BUILTIN_POSITION, STAGE_VERTEX, BASE_FLOAT, 4 },
        { "gl_PointSize", BUILTIN_POINT_SIZE, STAGE_VERTEX, BASE_FLOAT, 1 },
        { "gl_FragCoord", BUILTIN_FRAG_COORD, STAGE_FRAGMENT, BASE_FLOAT, 4 },
        { "gl_FrontFacing", BUILTIN_FRONT_FACING, STAGE_FRAGMENT, BASE_BOOL, 1 },
        { "gl_FragDepth", BUILTIN_FRAG_DEPTH, STAGE_FRAGMENT, BASE_FLOAT, 1 },
        { "gl_PointCoord", BUILTIN_POINT_COORD, STAGE_FRAGMENT, BASE_FLOAT, 2 },
        { "gl_GlobalInvocationID", BUILTIN_GLOBAL_INVOCATION_ID, STAGE_COMPUTE, BASE_UINT, 3 },
        { "gl_LocalInvocationID", BUILTIN_LOCAL_INVOCATION_ID, STAGE_COMPUTE, BASE_UINT, 3 },
        { "gl_LocalInvocationIndex", BUILTIN_LOCAL_INVOCATION_INDEX, STAGE_COMPUTE, BASE_UINT, 1 },
        { "gl_WorkGroupID", BUILTIN_WORK_GROUP_ID, STAGE_COMPUTE, BASE_UINT, 3 } };
    for (u32 i = 0; i < sizeof BUILTINS / sizeof BUILTINS[0]; i++) {
        if (BUILTINS[i].stage != stage) continue;
        Symbol *s = new_symbol(word(BUILTINS[i].name), numeric_type(BUILTINS[i].base, BUILTINS[i].rows, 1), STORAGE_BUILTIN);
        s->builtin = BUILTINS[i].which;
        shader->builtins[s->builtin] = s;
        bind(0, s->name, s, 0);
    }
}

const Shader *shader_compile(const char *source, const char *stage_name, ShaderStage stage, char *error, u32 error_size) {
    if (!arena) arena = allocate_memory(ARENA_SIZE);
    arena_used = 0;
    error_text = error, error_room = error_size;
    *error = 0;
    if (__builtin_setjmp(unwind)) return 0;
    names = grab(NAME_SLOTS * sizeof *names);
    bindings = 0, binding_count = 0, depth = 0, functions = 0, function_count = 0, array_types = 0, array_type_count = 0;
    loop_depth = 0, current_function = 0, define_count = 0, position = 0;
    shader = grab(sizeof *shader);
    shader->stage = stage;
    shader->local_size[0] = shader->local_size[1] = shader->local_size[2] = 1;
    defines[define_count++] = word(stage_name);
    lex(preprocess(source));
    declare_builtins(stage);
    while (peek()->kind != TOKEN_END) global_declaration();
    if (!shader->main) fail_at(peek()->line, "no main() in stage", stage_name);
    shader->main->used = 1;
    reach(shader->main->body);
    for (u32 f = 0; f < function_count; f++)
        if (functions[f]->used && !functions[f]->body) fail_at(0, "called but never defined:", functions[f]->name);
    shader->functions = functions, shader->function_count = function_count;
    return shader;
}
