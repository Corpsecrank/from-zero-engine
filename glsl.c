/* The typed tree written back as GLSL 4.60. Its use is as a check: the OpenGL driver compiles
   what our front end understood, so the renderer running on this text proves the front end's
   types, conversions, constructors and constant folding. Every expression is fully bracketed and
   every float is written with nine significant digits, enough to give back its exact bits. */

#include "shader.h"

static char *out, *end;
static int overflowed;

static void put(const char *text) {
    while (*text) {
        if (out == end) {
            overflowed = 1;
            return;
        }
        *out++ = *text++;
    }
}

static void put_number(u64 value) {
    char text[24];
    *append_number(text, value) = 0;
    put(text);
}

/* Nine significant digits as an integer and a power of ten: 123456789e-8. Scaling in double is
   exact enough that the nearest float to what is written is the one we started from. */
char *shader_float_text(char *text, float value) {
    u32 bits;
    memcpy(&bits, &value, 4);
    if (bits & 0x80000000u) *text++ = '-', value = -value;
    if (value == 0.0f) return append_text(text, "0.0");
    double v = value;
    i32 exponent = 0;
    while (v >= 1e9) v /= 10, exponent++;
    while (v < 1e8) v *= 10, exponent--;
    u64 digits = (u64)(v + 0.5);
    if (digits >= 1000000000ull) digits /= 10, exponent++;
    while (digits % 10 == 0 && exponent < 0) digits /= 10, exponent++;
    text = append_number(text, digits);
    if (exponent < 0) return append_number(append_text(text, "e-"), (u64)-exponent);
    return append_number(append_text(text, "e"), (u64)exponent);
}

static void put_float(float value) {
    char text[32];
    *shader_float_text(text, value) = 0;
    put(text);
}

static void put_type(const Type *t) {
    static const char *const SCALARS[] = { "bool", "int", "uint", "float" }, *const PREFIXES[] = { "bvec", "ivec", "uvec", "vec" };
    static const char *const SAMPLERS[] = { "sampler2D", "samplerCube", "sampler2DShadow", "samplerCubeArrayShadow" };
    switch (t->kind) {
    case KIND_VOID: put("void"); break;
    case KIND_NUMERIC:
        if (t->columns > 1) put("mat"), put_number(t->columns);
        else if (t->rows > 1) put(PREFIXES[t->base]), put_number(t->rows);
        else put(SCALARS[t->base]);
        break;
    case KIND_SAMPLER: put(SAMPLERS[t->sampler]); break;
    case KIND_IMAGE: put("image2D"); break;
    case KIND_STRUCT: put(t->name); break;
    case KIND_ARRAY:
        put_type(t->element);
        put("[");
        if (t->length) put_number(t->length);
        put("]");
        break;
    }
}

static void put_declared(const Type *t, const char *name) {   /* name[n] form, which a buffer's open array needs */
    const Type *element = t->kind == KIND_ARRAY ? t->element : t;
    put_type(element);
    put(" ");
    put(name);
    if (t->kind == KIND_ARRAY) {
        put("[");
        if (t->length) put_number(t->length);
        put("]");
    }
}

#define BUILTIN_NAME(id, name, signatures) name,
static const char *const BUILTIN_NAMES[] = { BUILTIN_FUNCTIONS(BUILTIN_NAME) };

static const char *operator_text(NodeKind kind) {
    switch (kind) {
    case NODE_ADD: return "+";
    case NODE_SUBTRACT: return "-";
    case NODE_MULTIPLY: return "*";
    case NODE_DIVIDE: return "/";
    case NODE_MODULO: return "%";
    case NODE_SHIFT_LEFT: return "<<";
    case NODE_SHIFT_RIGHT: return ">>";
    case NODE_BIT_AND: return "&";
    case NODE_BIT_OR: return "|";
    case NODE_BIT_XOR: return "^";
    case NODE_LESS: return "<";
    case NODE_GREATER: return ">";
    case NODE_LESS_EQUAL: return "<=";
    case NODE_GREATER_EQUAL: return ">=";
    case NODE_EQUAL: return "==";
    case NODE_NOT_EQUAL: return "!=";
    case NODE_LOGICAL_AND: return "&&";
    case NODE_LOGICAL_OR: return "||";
    default: return "?";
    }
}

static void expression(const Node *n);

static void argument_list(const Node *a) {
    put("(");
    for (; a; a = a->next) {
        expression(a);
        if (a->next) put(", ");
    }
    put(")");
}

static void expression(const Node *n) {
    switch (n->kind) {
    case NODE_CONSTANT: {
        float f;
        switch (n->type->base) {
        case BASE_BOOL: put(n->value ? "true" : "false"); break;
        case BASE_INT:
            if ((i32)n->value < 0) put("(-"), put_number((u64)-(i64)(i32)n->value), put(")");
            else put_number(n->value);
            break;
        case BASE_UINT: put_number(n->value), put("u"); break;
        case BASE_FLOAT:
            memcpy(&f, &n->value, 4);
            put("("), put_float(f), put(")");
            break;
        }
        break;
    }
    case NODE_VARIABLE: put(n->symbol->name); break;
    case NODE_FIELD: put("("), expression(n->a), put(")."), put(n->a->type->fields[n->index].name); break;
    case NODE_INDEX: put("("), expression(n->a), put(")["), expression(n->b), put("]"); break;
    case NODE_SWIZZLE:
        put("("), expression(n->a), put(").");
        for (u32 i = 0; i < n->count; i++) {
            char letter[2] = { "xyzw"[n->swizzle[i]], 0 };
            put(letter);
        }
        break;
    case NODE_CALL: put(n->function->name), argument_list(n->a); break;
    case NODE_BUILTIN_CALL: put(BUILTIN_NAMES[n->builtin]), argument_list(n->a); break;
    case NODE_CONSTRUCT: case NODE_CONVERT: put_type(n->type), argument_list(n->a); break;
    case NODE_NEGATE: put("(-"), expression(n->a), put(")"); break;
    case NODE_NOT: put("(!"), expression(n->a), put(")"); break;
    case NODE_BIT_NOT: put("(~"), expression(n->a), put(")"); break;
    case NODE_PRE_INCREMENT: put("(++"), expression(n->a), put(")"); break;
    case NODE_PRE_DECREMENT: put("(--"), expression(n->a), put(")"); break;
    case NODE_POST_INCREMENT: put("("), expression(n->a), put("++)"); break;
    case NODE_POST_DECREMENT: put("("), expression(n->a), put("--)"); break;
    case NODE_SELECT: put("("), expression(n->a), put(" ? "), expression(n->b), put(" : "), expression(n->c), put(")"); break;
    case NODE_ASSIGN:
        put("("), expression(n->a);
        put(" "), put(n->operation == NODE_ASSIGN ? "" : operator_text(n->operation)), put("= ");
        expression(n->b), put(")");
        break;
    case NODE_COMMA: put("("), expression(n->a), put(", "), expression(n->b), put(")"); break;
    default:
        put("("), expression(n->a), put(" "), put(operator_text(n->kind)), put(" "), expression(n->b), put(")");
        break;
    }
}

static void indent(u32 depth) {
    for (u32 i = 0; i < depth; i++) put("    ");
}

static void declaration(const Symbol *s) {
    if (s->storage == STORAGE_CONSTANT) put("const ");
    put_type(s->type), put(" "), put(s->name);
    if (s->initializer) put(" = "), expression(s->initializer);
    put(";\n");
}

static void statement(const Node *n, u32 depth);

static void body(const Node *n, u32 depth) {   /* a statement always as a braced block */
    put("{\n");
    for (const Node *s = n && n->kind == NODE_BLOCK ? n->a : n; s; s = s->next) statement(s, depth + 1);
    indent(depth), put("}");
}

static void statement(const Node *n, u32 depth) {
    indent(depth);
    switch (n->kind) {
    case NODE_BLOCK: body(n, depth), put("\n"); break;
    case NODE_DECLARE: declaration(n->symbol); break;
    case NODE_EXPRESSION: expression(n->a), put(";\n"); break;
    case NODE_IF:
        put("if ("), expression(n->a), put(") "), body(n->b, depth);
        if (n->c) put(" else "), body(n->c, depth);
        put("\n");
        break;
    case NODE_FOR:   /* the initializer in a block of its own, so it may declare several variables */
        put("{\n");
        for (const Node *d = n->a; d; d = d->next) statement(d, depth + 1);
        indent(depth + 1), put("for (; ");
        if (n->b) expression(n->b);
        put("; ");
        if (n->c) expression(n->c);
        put(") "), body(n->d, depth + 1), put("\n");
        indent(depth), put("}\n");
        break;
    case NODE_WHILE: put("while ("), expression(n->a), put(") "), body(n->b, depth), put("\n"); break;
    case NODE_DO: put("do "), body(n->a, depth), put(" while ("), expression(n->b), put(");\n"); break;
    case NODE_BREAK: put("break;\n"); break;
    case NODE_CONTINUE: put("continue;\n"); break;
    case NODE_RETURN:
        put("return");
        if (n->a) put(" "), expression(n->a);
        put(";\n");
        break;
    case NODE_DISCARD: put("discard;\n"); break;
    default: expression(n), put(";\n"); break;
    }
}

static void signature(const Function *f) {
    put_type(f->return_type), put(" "), put(f->name), put("(");
    for (u32 p = 0; p < f->parameter_count; p++) {
        const Symbol *s = f->parameters[p];
        if (s->mode == PARAMETER_OUT) put("out ");
        if (s->mode == PARAMETER_INOUT) put("inout ");
        put_type(s->type), put(" "), put(s->name);
        if (p + 1 < f->parameter_count) put(", ");
    }
    put(")");
}

static void global(const Symbol *s) {
    static const char *const FORMATS[] = { "rgba16f", "rg16f", "rgba32f" };
    static const char *const ACCESS[] = { "", "readonly ", "writeonly " };
    switch (s->storage) {
    case STORAGE_CONSTANT: case STORAGE_PRIVATE: declaration(s); return;
    case STORAGE_INPUT: case STORAGE_OUTPUT:
        if (s->location >= 0) put("layout(location = "), put_number((u64)s->location), put(") ");
        if (s->flat) put("flat ");
        put(s->storage == STORAGE_INPUT ? "in " : "out ");
        break;
    case STORAGE_UNIFORM: put("layout(location = "), put_number((u64)s->location), put(") uniform "); break;
    case STORAGE_RESOURCE:
        put("layout(");
        if (s->type->kind == KIND_IMAGE) put(FORMATS[s->type->format]), put(", ");
        put("binding = "), put_number((u64)s->binding), put(") uniform "), put(ACCESS[s->access]);
        break;
    case STORAGE_SHARED: put("shared "); break;
    default: return;
    }
    put_declared(s->type, s->name), put(";\n");
}

u64 shader_glsl(const Shader *shader, char *text, u64 room) {
    out = text, end = text + room - 1, overflowed = 0;
    put("#version 460 core\n");
    if (shader->stage == STAGE_COMPUTE) {
        put("layout(local_size_x = "), put_number(shader->local_size[0]);
        put(", local_size_y = "), put_number(shader->local_size[1]);
        put(", local_size_z = "), put_number(shader->local_size[2]), put(") in;\n");
    }
    for (u32 i = 0; i < shader->struct_count; i++) {
        const Type *t = shader->structs[i];
        put("struct "), put(t->name), put(" {");
        for (u32 f = 0; f < t->field_count; f++) put(" "), put_declared(t->fields[f].type, t->fields[f].name), put(";");
        put(" };\n");
    }
    for (u32 i = 0; i < shader->block_count; i++) {
        const Block *b = shader->blocks[i];
        if (!b->used) continue;
        static const char *const ACCESS[] = { "", "readonly ", "writeonly " };
        put(b->kind == BLOCK_UNIFORM ? "layout(std140, binding = " : "layout(std430, binding = "), put_number((u64)b->binding), put(") ");
        put(ACCESS[b->access]), put(b->kind == BLOCK_UNIFORM ? "uniform " : "buffer "), put(b->name), put(" {\n");
        for (u32 m = 0; m < b->member_count; m++) put("    "), put_declared(b->members[m]->type, b->members[m]->name), put(";\n");
        put("};\n");
    }
    for (u32 i = 0; i < shader->global_count; i++) {   /* inputs and outputs always, so stages still link */
        const Symbol *s = shader->globals[i];
        if (s->used || s->storage == STORAGE_INPUT || s->storage == STORAGE_OUTPUT) global(s);
    }
    for (u32 i = 0; i < shader->function_count; i++)   /* every prototype first, so definitions may come in any order */
        if (shader->functions[i]->used) signature(shader->functions[i]), put(";\n");
    for (u32 i = 0; i < shader->function_count; i++) {
        const Function *f = shader->functions[i];
        if (!f->used) continue;
        signature(f), put(" "), body(f->body, 0), put("\n");
    }
    *out = 0;
    return overflowed ? 0 : (u64)(out - text);
}
