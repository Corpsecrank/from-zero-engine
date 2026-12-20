/* The typed tree as Metal Shading Language 2.1, for metal.c.

   GLSL functions read globals freely: blocks, samplers, built-ins, the stage's inputs. Metal
   hands those only to the entry point, as parameters. So a stage becomes one struct, Stage:
   everything global is a member and every function a member function, which keeps the function
   bodies as they are in GLSL. The entry point fills a Stage from its parameters, calls main and
   returns the outputs.

   Where Metal differs:
   - samplers are a texture and a sampler, so a GLSL sampler is two names everywhere: x, x_sampler
   - texture calls go through glsl_ helpers written at the top, which also choose an explicit
     level outside fragment stages, where Metal has no derivatives
   - the component-wise builtins take one type throughout, so a scalar argument is widened
   - out parameters are references; arrays are metal::array, so they copy as in GLSL
   - buffer blocks of one open array become device pointers, others a pointer to their struct
   - shared variables are threadgroup storage declared in the kernel, reached through a pointer
   - names Metal or C++ reserve get an underscore */

#include "shader.h"

static char *out, *end;
static int overflowed;
static const Shader *shader;
static char *error_text;
static u32 error_room;
static Unwind unwind;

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

static _Noreturn void refuse(u32 line, const char *what) {
    char *e = error_text, *limit = error_text + error_room - 1;
    char text[256];
    char *t = append_text(append_number(append_text(text, "line "), line), ": ");
    t = append_text(t, what);
    *t = 0;
    for (const char *c = text; *c && e < limit; c++) *e++ = *c;
    *e = 0;
    UNWIND_JUMP(unwind);
}

static void put_name(const char *name) {
    static const char *const RESERVED[] = {
        "main", "half", "kernel", "vertex", "fragment", "device", "constant", "thread", "threadgroup", "sampler", "texture",
        "array", "level", "bias", "access", "metal", "this", "new", "delete", "class", "template", "operator", "default",
        "register", "auto", "namespace", "private", "public", "protected", "friend", "virtual", "typename", "using", "union",
        "enum", "char", "short", "long", "signed", "unsigned", "double", "goto", "sizeof", "static", "extern", "inline",
        "volatile", "mutable", "explicit", "export", "typeid", "try", "catch", "throw", "nullptr", "and", "or", "not",
        "xor", "compl", "bitand", "bitor", "stage", "result", "select", "min3", "max3", "saturate", "rsqrt", "fmod",
    };
    put(name);
    for (u32 i = 0; i < sizeof RESERVED / sizeof RESERVED[0]; i++)
        if (text_equal(name, RESERVED[i])) return put("_");
}

/* ---------------------------------------------------------------- types */

static void put_type(const Type *t);

static void put_numeric(Base base, u32 rows, u32 columns) {
    static const char *const SCALARS[] = { "bool", "int", "uint", "float" };
    put(SCALARS[base]);
    if (columns > 1) put_number(columns), put("x"), put_number(rows);
    else if (rows > 1) put_number(rows);
}

static void put_image(Access access) {
    static const char *const ACCESS[] = { "read_write", "read", "write" };
    put("texture2d<float, access::"), put(ACCESS[access]), put(">");
}

static void put_type(const Type *t) {
    static const char *const SAMPLERS[] = { "texture2d<float>", "texturecube<float>", "depth2d<float>", "depthcube_array<float>" };
    switch (t->kind) {
    case KIND_VOID: put("void"); break;
    case KIND_NUMERIC: put_numeric(t->base, t->rows, t->columns); break;
    case KIND_SAMPLER: put(SAMPLERS[t->sampler]); break;
    case KIND_IMAGE: put_image(ACCESS_READ_WRITE); break;
    case KIND_STRUCT: put_name(t->name); break;
    case KIND_ARRAY: put("array<"), put_type(t->element), put(", "), put_number(t->length), put(">"); break;
    }
}

/* Metal lays out vec4, mat4 and 4-byte scalars as std140 and std430 do, and those are all the
   viewer's blocks hold. A vec2, vec3 or smaller matrix, or a std140 array of scalars, would sit
   differently, so it is refused rather than given padding nothing needs yet. */
static void check_layout(const Type *t, int std140, u32 line) {
    if (t->kind == KIND_ARRAY) {
        if (std140 && t->element->kind == KIND_NUMERIC && t->element->rows < 4) refuse(line, "a std140 array of scalars or small vectors has no Metal layout here");
        return check_layout(t->element, std140, line);
    }
    if (t->kind == KIND_STRUCT) {
        for (u32 f = 0; f < t->field_count; f++) check_layout(t->fields[f].type, std140, line);
        return;
    }
    if (t->kind == KIND_NUMERIC && (t->rows == 2 || t->rows == 3)) refuse(line, "a vec2, vec3, mat2 or mat3 in a block has no Metal layout here");
}

/* ---------------------------------------------------------------- expressions */

static void expression(const Node *n);

static int single_array_block(const Block *b) { return b->member_count == 1 && b->members[0]->type->kind == KIND_ARRAY && b->members[0]->type->length == 0; }

static void put_block_name(const Block *b) { put(b->name), put("_block"); }

static void variable(const Symbol *s) {
    switch (s->storage) {
    case STORAGE_BLOCK_MEMBER:
        if (!single_array_block(s->block)) put_block_name(s->block), put("->");
        put_name(s->name);
        break;
    case STORAGE_UNIFORM: put("uniforms->"), put_name(s->name); break;
    case STORAGE_SHARED: put("(*"), put_name(s->name), put(")"); break;
    default: put_name(s->name); break;
    }
}

static void argument(const Node *a) {   /* a sampler is its texture and its sampler */
    expression(a);
    if (a->type->kind == KIND_SAMPLER) put(", "), put_name(a->symbol->name), put("_sampler");
}

/* Metal's min, max, clamp, mix, step, smoothstep take one type throughout: a scalar beside
   vectors is widened. */
static int widens(u32 builtin) {
    return builtin == BUILTIN_MIN || builtin == BUILTIN_MAX || builtin == BUILTIN_CLAMP || builtin == BUILTIN_MIX ||
           builtin == BUILTIN_STEP || builtin == BUILTIN_SMOOTHSTEP || builtin == BUILTIN_MOD;
}

static void arguments(const Node *call, int widen) {
    put("(");
    for (const Node *a = call->a; a; a = a->next) {
        if (widen && call->type->rows > 1 && a->type->kind == KIND_NUMERIC && a->type->rows == 1)
            put_type(call->type), put("("), expression(a), put(")");
        else
            argument(a);
        if (a->next) put(", ");
    }
    put(")");
}

static const char *builtin_name(const Node *n) {
    switch (n->builtin) {
    case BUILTIN_MOD: return "glsl_mod";
    case BUILTIN_MIX: return n->overload == 2 ? "select" : "mix";   /* mix by a bool vector picks */
    case BUILTIN_INVERSE_SQRT: return "rsqrt";
    case BUILTIN_ATAN: return n->overload == 0 ? "atan2" : "atan";
    case BUILTIN_BITFIELD_REVERSE: return "reverse_bits";
    case BUILTIN_DFDX: return "dfdx";
    case BUILTIN_DFDY: return "dfdy";
    case BUILTIN_TEXTURE: return "glsl_texture";
    case BUILTIN_TEXTURE_LOD: return "glsl_textureLod";
    case BUILTIN_TEXEL_FETCH: return "glsl_texelFetch";
    case BUILTIN_TEXTURE_SIZE: return "glsl_textureSize";
    case BUILTIN_TEXTURE_QUERY_LOD: return "glsl_textureQueryLod";
    case BUILTIN_IMAGE_LOAD: return "glsl_imageLoad";
    case BUILTIN_IMAGE_STORE: return "glsl_imageStore";
    case BUILTIN_IMAGE_SIZE: return "glsl_imageSize";
    case BUILTIN_ATOMIC_ADD: return "glsl_atomicAdd";
    case BUILTIN_BARRIER: return "glsl_barrier";
    }
#define BUILTIN_NAME(id, name, signatures) name,
    static const char *const NAMES[] = { BUILTIN_FUNCTIONS(BUILTIN_NAME) };
    return NAMES[n->builtin];   /* the same in Metal */
}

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

static void builtin_call(const Node *n) {
    static const char *const COMPARE[] = { "<", "<=", ">", ">=" };
    switch (n->builtin) {
    case BUILTIN_LESS_THAN: case BUILTIN_LESS_THAN_EQUAL: case BUILTIN_GREATER_THAN: case BUILTIN_GREATER_THAN_EQUAL:
        put("("), expression(n->a), put(" "), put(COMPARE[n->builtin - BUILTIN_LESS_THAN]), put(" "), expression(n->a->next), put(")");
        return;
    case BUILTIN_ATOMIC_ADD:   /* ponytail: shared memory only, all the viewer has; a buffer needs a device overload */
        if (n->a->kind != NODE_VARIABLE || n->a->symbol->storage != STORAGE_SHARED || n->a->type->base != BASE_UINT)
            refuse(n->line, "atomicAdd in MSL takes a shared uint only");
        break;
    case BUILTIN_FLOAT_BITS_TO_UINT: case BUILTIN_UINT_BITS_TO_FLOAT:
        put("as_type<"), put_type(n->type), put(">("), expression(n->a), put(")");
        return;
    }
    put(builtin_name(n)), arguments(n, widens(n->builtin));
}

static void construct(const Node *n) {
    const Type *t = n->type;
    if (n->count == 1 && n->a->type == t) return expression(n->a);   /* already converted by the front end */
    if (t->kind == KIND_NUMERIC && t->columns > 1 && n->count == 1 && n->a->type->columns > 1) {   /* mat3(mat4) and the like */
        put("glsl_matrix<"), put_number(t->columns), put(", "), put_number(t->rows), put(">("), expression(n->a), put(")");
        return;
    }
    put_type(t);
    if (t->kind == KIND_ARRAY || t->kind == KIND_STRUCT) {
        put("{");
        for (const Node *a = n->a; a; a = a->next) expression(a), put(a->next ? ", " : "");
        put("}");
        return;
    }
    arguments(n, 0);
}

static void expression(const Node *n) {
    switch (n->kind) {
    case NODE_CONSTANT: {
        switch (n->type->base) {
        case BASE_BOOL: put(n->value ? "true" : "false"); break;
        case BASE_INT:
            if ((i32)n->value < 0) put("(-"), put_number((u64)-(i64)(i32)n->value), put(")");
            else put_number(n->value);
            break;
        case BASE_UINT: put_number(n->value), put("u"); break;
        case BASE_FLOAT: {
            float f;
            char text[32];
            memcpy(&f, &n->value, 4);
            *shader_float_text(text, f) = 0;
            put("("), put(text), put("f)");
            break;
        }
        }
        break;
    }
    case NODE_VARIABLE: variable(n->symbol); break;
    case NODE_FIELD: put("("), expression(n->a), put(")."), put_name(n->a->type->fields[n->index].name); break;
    case NODE_INDEX: put("("), expression(n->a), put(")["), expression(n->b), put("]"); break;
    case NODE_SWIZZLE:
        put("("), expression(n->a), put(").");
        for (u32 i = 0; i < n->count; i++) {
            char letter[2] = { "xyzw"[n->swizzle[i]], 0 };
            put(letter);
        }
        break;
    case NODE_CALL: put_name(n->function->name), arguments(n, 0); break;
    case NODE_BUILTIN_CALL: builtin_call(n); break;
    case NODE_CONSTRUCT: construct(n); break;
    case NODE_CONVERT: put_type(n->type), put("("), expression(n->a), put(")"); break;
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
    case NODE_EQUAL: case NODE_NOT_EQUAL:
        if (n->a->type->kind != KIND_NUMERIC || n->a->type->columns > 1) refuse(n->line, "comparing structs, arrays or matrices is not supported");
        if (n->a->type->rows > 1) {   /* Metal compares vectors component by component */
            put(n->kind == NODE_EQUAL ? "all(" : "any("), expression(n->a), put(" "), put(operator_text(n->kind)), put(" "), expression(n->b), put(")");
            break;
        }
        /* fall through */
    default:
        put("("), expression(n->a), put(" "), put(operator_text(n->kind)), put(" "), expression(n->b), put(")");
        break;
    }
}

/* ---------------------------------------------------------------- statements and functions */

static void indent(u32 depth) {
    for (u32 i = 0; i < depth; i++) put("    ");
}

static void declaration(const Symbol *s) {
    if (s->storage == STORAGE_CONSTANT) put("const ");
    put_type(s->type), put(" "), put_name(s->name);
    if (s->initializer) put(" = "), expression(s->initializer);
    put(";\n");
}

static void statement(const Node *n, u32 depth);

static void body(const Node *n, u32 depth) {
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
    case NODE_FOR:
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
    case NODE_DISCARD: put("discard_fragment();\n"); break;
    default: expression(n), put(";\n"); break;
    }
}

static void parameter(const Symbol *s) {
    if (s->type->kind == KIND_SAMPLER) {
        put_type(s->type), put(" "), put_name(s->name), put(", sampler "), put_name(s->name), put("_sampler");
        return;
    }
    if (s->type->kind == KIND_IMAGE) put_image(s->access);
    else put_type(s->type);
    put(s->mode == PARAMETER_IN ? " " : " thread &"), put_name(s->name);
}

static void function(const Function *f) {
    put("    "), put_type(f->return_type), put(" ");
    if (f == shader->main) put("glsl_main");
    else put_name(f->name);
    put("(");
    for (u32 p = 0; p < f->parameter_count; p++) {
        parameter(f->parameters[p]);
        if (p + 1 < f->parameter_count) put(", ");
    }
    put(") "), body(f->body, 1), put("\n");
}

/* ---------------------------------------------------------------- the stage */

static void helpers(void) {
    int fragment = shader->stage == STAGE_FRAGMENT;
    const char *lod = fragment ? "" : ", level(0)";   /* no derivatives outside fragment stages */
    put("#include <metal_stdlib>\nusing namespace metal;\n\n");
    put("template <typename T, typename U> T glsl_mod(T x, U y) { return x - y * floor(x / y); }\n");
    put("template <int C, int R, int FC, int FR> matrix<float, C, R> glsl_matrix(matrix<float, FC, FR> m) {\n");
    put("    matrix<float, C, R> r(1.0f);\n");
    put("    for (int c = 0; c < C && c < FC; c++) for (int i = 0; i < R && i < FR; i++) r[c][i] = m[c][i];\n");
    put("    return r;\n}\n");
    put("float4 glsl_texture(texture2d<float> t, sampler s, float2 uv) { return t.sample(s, uv"), put(lod), put("); }\n");
    if (fragment) put("float4 glsl_texture(texture2d<float> t, sampler s, float2 uv, float b) { return t.sample(s, uv, bias(b)); }\n");
    put("float4 glsl_texture(texturecube<float> t, sampler s, float3 d) { return t.sample(s, d"), put(lod), put("); }\n");
    put("float glsl_texture(depth2d<float> t, sampler s, float3 c) { return t.sample_compare(s, c.xy, c.z"), put(lod), put("); }\n");
    put("float glsl_texture(depthcube_array<float> t, sampler s, float4 c, float depth) { return t.sample_compare(s, c.xyz, uint(c.w), depth"), put(lod), put("); }\n");
    put("float4 glsl_textureLod(texture2d<float> t, sampler s, float2 uv, float l) { return t.sample(s, uv, level(l)); }\n");
    put("float4 glsl_textureLod(texturecube<float> t, sampler s, float3 d, float l) { return t.sample(s, d, level(l)); }\n");
    put("float4 glsl_texelFetch(texture2d<float> t, sampler, int2 c, int l) { return t.read(uint2(c), uint(l)); }\n");
    put("int2 glsl_textureSize(texture2d<float> t, sampler, int l) { return int2(int(t.get_width(uint(l))), int(t.get_height(uint(l)))); }\n");
    put("int2 glsl_textureSize(texturecube<float> t, sampler, int l) { return int2(int(t.get_width(uint(l))), int(t.get_height(uint(l)))); }\n");
    if (fragment) put("float2 glsl_textureQueryLod(texture2d<float> t, sampler s, float2 uv) { return float2(t.calculate_clamped_lod(s, uv), t.calculate_unclamped_lod(s, uv)); }\n");
    put("template <access A> float4 glsl_imageLoad(texture2d<float, A> t, int2 c) { return t.read(uint2(c)); }\n");
    put("template <access A> void glsl_imageStore(texture2d<float, A> t, int2 c, float4 v) { t.write(v, uint2(c)); }\n");
    put("template <access A> int2 glsl_imageSize(texture2d<float, A> t) { return int2(int(t.get_width()), int(t.get_height())); }\n");
    if (shader->stage == STAGE_COMPUTE) {
        put("uint glsl_atomicAdd(threadgroup uint &x, uint v) { return atomic_fetch_add_explicit((threadgroup atomic_uint *)&x, v, memory_order_relaxed); }\n");
        put("void glsl_barrier() { threadgroup_barrier(mem_flags::mem_threadgroup); }\n");
    }
    put("\n");
}

static int is_input(const Symbol *s) { return s->storage == STORAGE_INPUT && s->used; }
static int is_output(const Symbol *s) { return s->storage == STORAGE_OUTPUT; }   /* all, so stages still match */

static const char *builtin_attribute(BuiltinVariable b) {
    switch (b) {
    case BUILTIN_VERTEX_ID: return "vertex_id";
    case BUILTIN_INSTANCE_ID: return "instance_id";
    case BUILTIN_POSITION: return "position";
    case BUILTIN_POINT_SIZE: return "point_size";
    case BUILTIN_FRAG_COORD: return "position";
    case BUILTIN_FRONT_FACING: return "front_facing";
    case BUILTIN_FRAG_DEPTH: return "depth(any)";
    case BUILTIN_POINT_COORD: return "point_coord";
    case BUILTIN_GLOBAL_INVOCATION_ID: return "thread_position_in_grid";
    case BUILTIN_LOCAL_INVOCATION_ID: return "thread_position_in_threadgroup";
    case BUILTIN_LOCAL_INVOCATION_INDEX: return "thread_index_in_threadgroup";
    case BUILTIN_WORK_GROUP_ID: return "threadgroup_position_in_grid";
    default: return "?";
    }
}

static int builtin_is_output(BuiltinVariable b) { return b == BUILTIN_POSITION || b == BUILTIN_POINT_SIZE || b == BUILTIN_FRAG_DEPTH; }

static const Symbol *used_builtin(BuiltinVariable b) {
    const Symbol *s = shader->builtins[b];
    return s && s->used ? s : 0;
}

/* The interface structs: what the vertex stage reads, what passes between stages, what the
   fragment stage writes. Each returns whether it has members. */
static int interface_struct(const char *name, int inputs, int vertex_attributes) {
    int any = 0;
    put("struct "), put(name), put(" {\n");
    for (u32 i = 0; i < shader->global_count; i++) {
        const Symbol *s = shader->globals[i];
        if (inputs ? !is_input(s) : !is_output(s)) continue;
        put("    "), put_type(s->type), put(" "), put_name(s->name);
        if (vertex_attributes) put(" [[attribute("), put_number((u64)s->location), put(")]]");
        else if (shader->stage == STAGE_FRAGMENT && !inputs) put(" [[color("), put_number((u64)(s->location >= 0 ? s->location : 0)), put(")]]");
        else {
            put(" [[user("), put_name(s->name), put(")"), put(s->flat ? ", flat" : ""), put("]]");
        }
        put(";\n");
        any = 1;
    }
    /* built-ins that travel in the structs: the fragment position in, a vertex's position and
       point size out, a fragment's depth out */
    static const struct { BuiltinVariable builtin; const char *declaration; } TRAVEL[] = {
        { BUILTIN_FRAG_COORD, "float4 gl_FragCoord" }, { BUILTIN_POSITION, "float4 gl_Position" },
        { BUILTIN_POINT_SIZE, "float gl_PointSize" }, { BUILTIN_FRAG_DEPTH, "float gl_FragDepth" } };
    for (u32 i = 0; i < 4; i++) {
        BuiltinVariable b = TRAVEL[i].builtin;
        int always = b == BUILTIN_POSITION && shader->stage == STAGE_VERTEX;
        if (inputs != (b == BUILTIN_FRAG_COORD) || !(always || used_builtin(b))) continue;
        put("    "), put(TRAVEL[i].declaration), put(" [["), put(builtin_attribute(b)), put("]];\n");
        any = 1;
    }
    put("};\n\n");
    return any;
}

static void entry_parameter(int *first) { put(*first ? "" : ",\n    "), *first = 0; }

u64 shader_msl(const Shader *compiled, char *text, u64 room, char *error, u32 error_size) {
    out = text, end = text + room - 1, overflowed = 0;
    shader = compiled;
    error_text = error, error_room = error_size;
    *error = 0;
    if (UNWIND_SET(unwind)) return 0;
    ShaderStage stage = shader->stage;
    helpers();

    for (u32 i = 0; i < shader->struct_count; i++) {
        const Type *t = shader->structs[i];
        put("struct "), put_name(t->name), put(" {");
        for (u32 f = 0; f < t->field_count; f++) put(" "), put_type(t->fields[f].type), put(" "), put_name(t->fields[f].name), put(";");
        put(" };\n");
    }
    for (u32 i = 0; i < shader->block_count; i++) {
        const Block *b = shader->blocks[i];
        if (!b->used) continue;
        for (u32 m = 0; m < b->member_count; m++) check_layout(b->members[m]->type, b->kind == BLOCK_UNIFORM, 0);
        if (b->binding > (b->kind == BLOCK_UNIFORM ? 7 : 21)) refuse(0, "a block's binding is past Metal's buffer slots as msl.c numbers them");
        if (single_array_block(b)) continue;
        put("struct "), put(b->name), put(" {");
        for (u32 m = 0; m < b->member_count; m++) {
            if (b->members[m]->type->kind == KIND_ARRAY && !b->members[m]->type->length) refuse(0, "a buffer block with an open array beside other members");
            put(" "), put_type(b->members[m]->type), put(" "), put_name(b->members[m]->name), put(";");
        }
        put(" };\n");
    }
    int uniforms = 0;
    for (u32 i = 0; i < shader->global_count; i++) uniforms |= shader->globals[i]->storage == STORAGE_UNIFORM && shader->globals[i]->used;
    if (uniforms) {   /* loose uniforms in location order */
        put("struct Uniforms {");
        for (i32 location = 0; location < 32; location++)
            for (u32 i = 0; i < shader->global_count; i++) {
                const Symbol *s = shader->globals[i];
                if (s->storage == STORAGE_UNIFORM && s->used && s->location == location) put(" "), put_type(s->type), put(" "), put_name(s->name), put(";");
            }
        put(" };\n");
    }
    for (u32 i = 0; i < shader->global_count; i++) {   /* constants at program scope */
        const Symbol *s = shader->globals[i];
        if (!s->used || s->storage != STORAGE_CONSTANT) continue;
        put("constant "), put_type(s->type), put(" "), put_name(s->name), put(" = "), expression(s->initializer), put(";\n");
    }
    put("\n");

    int vertex_in = 0, stage_out = 0, fragment_in = 0;
    if (stage == STAGE_VERTEX) {
        for (u32 i = 0; i < shader->global_count; i++) vertex_in |= is_input(shader->globals[i]);
        if (vertex_in) interface_struct("VertexIn", 1, 1);
        stage_out = interface_struct("StageOut", 0, 0);
    } else if (stage == STAGE_FRAGMENT) {
        fragment_in = interface_struct("StageIn", 1, 0);
        stage_out = interface_struct("FragmentOut", 0, 0);
    }

    /* Stage: members set by the entry point first, in this order, then outputs and private globals. */
    put("struct Stage {\n");
    for (u32 b = 0; b < BUILTIN_VARIABLE_COUNT; b++) {
        const Symbol *s = used_builtin((BuiltinVariable)b);
        if (s && !builtin_is_output((BuiltinVariable)b)) put("    "), put_type(s->type), put(" "), put(s->name), put(";\n");
    }
    for (u32 i = 0; i < shader->global_count; i++) {
        const Symbol *s = shader->globals[i];
        if (is_input(s)) put("    "), put_type(s->type), put(" "), put_name(s->name), put(";\n");
    }
    for (u32 i = 0; i < shader->block_count; i++) {
        const Block *b = shader->blocks[i];
        if (!b->used) continue;
        const char *space = b->kind == BLOCK_UNIFORM ? "constant " : b->access == ACCESS_READ_ONLY ? "const device " : "device ";
        put("    "), put(space);
        if (single_array_block(b)) put_type(b->members[0]->type->element), put(" *"), put_name(b->members[0]->name);
        else put(b->name), put(" *"), put_block_name(b);
        put(";\n");
    }
    if (uniforms) put("    constant Uniforms *uniforms;\n");
    for (u32 i = 0; i < shader->global_count; i++) {
        const Symbol *s = shader->globals[i];
        if (!s->used) continue;
        if (s->storage == STORAGE_RESOURCE && s->type->kind == KIND_SAMPLER)
            put("    "), put_type(s->type), put(" "), put_name(s->name), put(";\n    sampler "), put_name(s->name), put("_sampler;\n");
        if (s->storage == STORAGE_RESOURCE && s->type->kind == KIND_IMAGE) put("    "), put_image(s->access), put(" "), put_name(s->name), put(";\n");
        if (s->storage == STORAGE_SHARED) put("    threadgroup "), put_type(s->type), put(" *"), put_name(s->name), put(";\n");
    }
    for (u32 b = 0; b < BUILTIN_VARIABLE_COUNT; b++) {
        const Symbol *s = used_builtin((BuiltinVariable)b);
        if (s && builtin_is_output((BuiltinVariable)b)) put("    "), put_type(s->type), put(" "), put(s->name), put(";\n");
    }
    if (stage == STAGE_VERTEX && !used_builtin(BUILTIN_POSITION)) put("    float4 gl_Position;\n");
    for (u32 i = 0; i < shader->global_count; i++) {
        const Symbol *s = shader->globals[i];
        if (is_output(s) || (s->used && s->storage == STORAGE_PRIVATE)) {
            put("    "), put_type(s->type), put(" "), put_name(s->name);
            if (s->initializer) put(" = "), expression(s->initializer);
            put(";\n");
        }
    }
    put("\n");
    for (u32 i = 0; i < shader->function_count; i++)
        if (shader->functions[i]->used) function(shader->functions[i]);
    put("};\n\n");

    /* The entry point. */
    static const char *const KINDS[] = { "vertex", "fragment", "kernel" };
    put(KINDS[stage]), put(" ");
    put(stage == STAGE_COMPUTE || !stage_out ? "void" : stage == STAGE_VERTEX ? "StageOut" : "FragmentOut");
    put(stage == STAGE_VERTEX ? " vertex_main(\n    " : stage == STAGE_FRAGMENT ? " fragment_main(\n    " : " compute_main(\n    ");
    int first = 1;
    if (vertex_in) entry_parameter(&first), put("VertexIn stage_in [[stage_in]]");
    if (fragment_in) entry_parameter(&first), put("StageIn stage_in [[stage_in]]");
    for (u32 b = 0; b < BUILTIN_VARIABLE_COUNT; b++) {
        const Symbol *s = used_builtin((BuiltinVariable)b);
        if (!s || builtin_is_output((BuiltinVariable)b) || b == BUILTIN_FRAG_COORD) continue;
        entry_parameter(&first);
        if (b == BUILTIN_VERTEX_ID || b == BUILTIN_INSTANCE_ID || b == BUILTIN_LOCAL_INVOCATION_INDEX) put("uint");
        else put_type(s->type);
        put(" metal_"), put(s->name), put(" [["), put(builtin_attribute((BuiltinVariable)b)), put("]]");
    }
    for (u32 i = 0; i < shader->block_count; i++) {
        const Block *b = shader->blocks[i];
        if (!b->used) continue;
        entry_parameter(&first);
        put(b->kind == BLOCK_UNIFORM ? "constant " : b->access == ACCESS_READ_ONLY ? "const device " : "device ");
        if (single_array_block(b)) put_type(b->members[0]->type->element), put(" *"), put_name(b->members[0]->name);
        else put(b->name), put(" *"), put_block_name(b);
        put(" [[buffer("), put_number((u64)b->binding + (b->kind == BLOCK_UNIFORM ? 0 : 8)), put(")]]");
    }
    if (uniforms) entry_parameter(&first), put("constant Uniforms *uniforms [[buffer(30)]]");
    for (u32 i = 0; i < shader->global_count; i++) {
        const Symbol *s = shader->globals[i];
        if (!s->used || s->storage != STORAGE_RESOURCE) continue;
        entry_parameter(&first);
        if (s->type->kind == KIND_SAMPLER) {
            put_type(s->type), put(" "), put_name(s->name), put(" [[texture("), put_number((u64)s->binding), put(")]],\n    ");
            put("sampler "), put_name(s->name), put("_sampler [[sampler("), put_number((u64)s->binding), put(")]]");
        } else {
            put_image(s->access), put(" "), put_name(s->name), put(" [[texture("), put_number(16 + (u64)s->binding), put(")]]");
        }
    }
    put(") {\n");
    for (u32 i = 0; i < shader->global_count; i++) {   /* shared memory lives in the kernel */
        const Symbol *s = shader->globals[i];
        if (s->used && s->storage == STORAGE_SHARED) put("    threadgroup "), put_type(s->type), put(" "), put_name(s->name), put("_storage;\n");
    }
    put("    Stage stage = {");
    first = 1;
    for (u32 b = 0; b < BUILTIN_VARIABLE_COUNT; b++) {
        const Symbol *s = used_builtin((BuiltinVariable)b);
        if (!s || builtin_is_output((BuiltinVariable)b)) continue;
        put(first ? " " : ", "), first = 0;
        if (b == BUILTIN_FRAG_COORD) put("stage_in.gl_FragCoord");
        else put_type(s->type), put("(metal_"), put(s->name), put(")");
    }
    for (u32 i = 0; i < shader->global_count; i++)
        if (is_input(shader->globals[i])) put(first ? " " : ", "), first = 0, put("stage_in."), put_name(shader->globals[i]->name);
    for (u32 i = 0; i < shader->block_count; i++) {
        const Block *b = shader->blocks[i];
        if (!b->used) continue;
        put(first ? " " : ", "), first = 0;
        if (single_array_block(b)) put_name(b->members[0]->name);
        else put_block_name(b);
    }
    if (uniforms) put(first ? " " : ", "), first = 0, put("uniforms");
    for (u32 i = 0; i < shader->global_count; i++) {
        const Symbol *s = shader->globals[i];
        if (!s->used) continue;
        if (s->storage == STORAGE_RESOURCE) {
            put(first ? " " : ", "), first = 0, put_name(s->name);
            if (s->type->kind == KIND_SAMPLER) put(", "), put_name(s->name), put("_sampler");
        }
        if (s->storage == STORAGE_SHARED) put(first ? " " : ", "), first = 0, put("&"), put_name(s->name), put("_storage");
    }
    put(" };\n    stage.glsl_main();\n");
    if (stage == STAGE_VERTEX)   /* OpenGL's depth runs -w..w, Metal's 0..w */
        put("    stage.gl_Position.z = (stage.gl_Position.z + stage.gl_Position.w) * 0.5f;\n");
    if (stage_out && stage != STAGE_COMPUTE) {
        put(stage == STAGE_VERTEX ? "    StageOut result;\n" : "    FragmentOut result;\n");
        for (u32 i = 0; i < shader->global_count; i++)
            if (is_output(shader->globals[i])) put("    result."), put_name(shader->globals[i]->name), put(" = stage."), put_name(shader->globals[i]->name), put(";\n");
        for (u32 b = 0; b < BUILTIN_VARIABLE_COUNT; b++) {
            const Symbol *s = used_builtin((BuiltinVariable)b);
            if ((s && builtin_is_output((BuiltinVariable)b)) || (b == BUILTIN_POSITION && stage == STAGE_VERTEX)) {
                const char *name = b == BUILTIN_POSITION ? "gl_Position" : s->name;
                put("    result."), put(name), put(" = stage."), put(name), put(";\n");
            }
        }
        put("    return result;\n");
    }
    put("}\n");
    *out = 0;
    return overflowed ? 0 : (u64)(out - text);
}
