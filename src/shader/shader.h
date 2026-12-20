/* Our own GLSL front end: the scene viewer's shaders preprocessed, parsed and type-checked into
   a tree that each backend (SPIR-V, Metal, DXBC) turns into what its API takes. It covers the
   GLSL that viewer.glsl uses, and names anything else as an error with its line. */
#ifndef SHADER_H
#define SHADER_H

#include "engine.h"

typedef enum { STAGE_VERTEX, STAGE_FRAGMENT, STAGE_COMPUTE } ShaderStage;

/* Errors unwind straight out of the compile, so checks need not be threaded through every
   function. The compiler's own setjmp needs no C library, but clang has none on arm64; Apple's
   arm64 build links libSystem anyway, so it uses that one there. */
#if defined(__APPLE__) && defined(__aarch64__)
int _setjmp(void *buffer);
_Noreturn void _longjmp(void *buffer, int value);
typedef u64 Unwind[48];
#define UNWIND_SET(buffer) _setjmp(buffer)
#define UNWIND_JUMP(buffer) _longjmp(buffer, 1)
#else
typedef void *Unwind[5];
#define UNWIND_SET(buffer) __builtin_setjmp(buffer)
#define UNWIND_JUMP(buffer) __builtin_longjmp(buffer, 1)
#endif

/* ---------------------------------------------------------------- types
   Interned: two types are the same exactly when their pointers are equal. */
typedef enum { KIND_VOID, KIND_NUMERIC, KIND_SAMPLER, KIND_IMAGE, KIND_STRUCT, KIND_ARRAY } TypeKind;
typedef enum { BASE_BOOL, BASE_INT, BASE_UINT, BASE_FLOAT } Base;   /* in order of implicit conversion */
typedef enum { SAMPLER_2D, SAMPLER_CUBE, SAMPLER_2D_SHADOW, SAMPLER_CUBE_ARRAY_SHADOW } SamplerKind;
typedef enum { FORMAT_RGBA16F, FORMAT_RG16F, FORMAT_RGBA32F } ImageFormat;

typedef struct Type Type;
typedef struct { const char *name; const Type *type; } Field;
struct Type {
    TypeKind kind;
    Base base;              /* numeric */
    u32 rows, columns;      /* numeric: a scalar is 1 x 1, a vector rows x 1, a matrix rows x columns */
    SamplerKind sampler;    /* sampler */
    ImageFormat format;     /* image */
    const Type *element;    /* array */
    u32 length;             /* array; 0 for a buffer's runtime-sized last member */
    const char *name;       /* struct */
    Field *fields;
    u32 field_count;
};

/* ---------------------------------------------------------------- symbols */
typedef enum {
    STORAGE_CONSTANT,       /* const: global or local, never written after its initializer */
    STORAGE_PRIVATE,        /* a global the shader writes */
    STORAGE_LOCAL,
    STORAGE_PARAMETER,
    STORAGE_INPUT,          /* in, from the previous stage or vertex attributes */
    STORAGE_OUTPUT,
    STORAGE_UNIFORM,        /* a loose uniform at a location */
    STORAGE_RESOURCE,       /* sampler or image at a binding */
    STORAGE_BLOCK_MEMBER,   /* a member of a uniform or buffer block, named without the block */
    STORAGE_SHARED,
    STORAGE_BUILTIN         /* gl_ */
} Storage;

typedef enum { PARAMETER_IN, PARAMETER_OUT, PARAMETER_INOUT } ParameterMode;
typedef enum { ACCESS_READ_WRITE, ACCESS_READ_ONLY, ACCESS_WRITE_ONLY } Access;
typedef enum { BLOCK_UNIFORM, BLOCK_BUFFER } BlockKind;

typedef enum {
    BUILTIN_VERTEX_ID, BUILTIN_INSTANCE_ID, BUILTIN_POSITION, BUILTIN_POINT_SIZE,
    BUILTIN_FRAG_COORD, BUILTIN_FRONT_FACING, BUILTIN_FRAG_DEPTH, BUILTIN_POINT_COORD,
    BUILTIN_GLOBAL_INVOCATION_ID, BUILTIN_LOCAL_INVOCATION_ID, BUILTIN_LOCAL_INVOCATION_INDEX, BUILTIN_WORK_GROUP_ID,
    BUILTIN_VARIABLE_COUNT
} BuiltinVariable;

typedef struct Block Block;
typedef struct Node Node;

typedef struct Symbol {
    const char *name;
    const Type *type;
    Storage storage;
    ParameterMode mode;      /* parameters */
    Access access;           /* images and buffer blocks */
    int flat;                /* inputs and outputs */
    i32 location, binding;   /* -1 when not given */
    Block *block;            /* block members */
    u32 member;
    BuiltinVariable builtin;
    Node *initializer;       /* constants and locals */
    int folded;              /* a scalar constant whose value is known: value holds its bits */
    u32 value;
    int used;                /* reached from main */
    u32 id;                  /* free for a backend */
} Symbol;

struct Block {
    const char *name;
    BlockKind kind;
    i32 binding;
    Access access;
    Symbol **members;
    u32 member_count;
    int used;
    u32 id;
};

/* ---------------------------------------------------------------- the tree */
typedef enum {
    /* expressions */
    NODE_CONSTANT,       /* scalar: bits in value */
    NODE_VARIABLE,       /* symbol */
    NODE_FIELD,          /* a.field number index */
    NODE_INDEX,          /* a[b] */
    NODE_SWIZZLE,        /* a.xyzw: count components in swizzle */
    NODE_CALL,           /* function, arguments from a, linked through next */
    NODE_BUILTIN_CALL,   /* builtin, overload; arguments as for a call */
    NODE_CONSTRUCT,      /* type(arguments): vectors, matrices, arrays, structs; one scalar fills a vector */
    NODE_CONVERT,        /* a to type, component by component (int, uint, float, bool) */
    NODE_NEGATE, NODE_NOT, NODE_BIT_NOT,
    NODE_PRE_INCREMENT, NODE_PRE_DECREMENT, NODE_POST_INCREMENT, NODE_POST_DECREMENT,
    NODE_ADD, NODE_SUBTRACT, NODE_MULTIPLY, NODE_DIVIDE, NODE_MODULO,   /* operands may be scalar with vector, or matrix */
    NODE_SHIFT_LEFT, NODE_SHIFT_RIGHT, NODE_BIT_AND, NODE_BIT_OR, NODE_BIT_XOR,
    NODE_LESS, NODE_GREATER, NODE_LESS_EQUAL, NODE_GREATER_EQUAL,       /* scalars */
    NODE_EQUAL, NODE_NOT_EQUAL,                                          /* any equal types: one bool */
    NODE_LOGICAL_AND, NODE_LOGICAL_OR,                                   /* short-circuit */
    NODE_SELECT,         /* a ? b : c */
    NODE_ASSIGN,         /* a = b; with operation set, a operation= b */
    NODE_COMMA,          /* a, b */
    /* statements */
    NODE_BLOCK,          /* statements from a, linked through next */
    NODE_DECLARE,        /* symbol, with its initializer on the symbol; a declaration of several names is several of these in a row */
    NODE_EXPRESSION,     /* a */
    NODE_IF,             /* if (a) b else c */
    NODE_FOR,            /* for (a; b; c) d: each may be null */
    NODE_WHILE,          /* while (a) b */
    NODE_DO,             /* do a while (b) */
    NODE_BREAK, NODE_CONTINUE,
    NODE_RETURN,         /* a may be null */
    NODE_DISCARD
} NodeKind;

typedef struct Function Function;

struct Node {
    NodeKind kind;
    u32 line;
    const Type *type;        /* expressions */
    Node *a, *b, *c, *d;
    Node *next;              /* the next argument or statement */
    Symbol *symbol;
    Function *function;
    u32 builtin, overload;   /* index into the builtin table, and which of its signatures matched */
    u8 swizzle[4];
    u32 count;               /* swizzle components, or argument count */
    u32 index;               /* field number */
    u32 value;               /* constant bits */
    NodeKind operation;      /* compound assignment: NODE_ADD for +=, and so on; NODE_ASSIGN for plain = */
};

struct Function {
    const char *name;
    const Type *return_type;
    Symbol **parameters;
    u32 parameter_count;
    Node *body;              /* null until defined */
    int used;
    u32 id;
};

/* ---------------------------------------------------------------- builtin functions
   Each signature lists the return type then the parameters: f, i, u, b for float, int, uint and
   bool, followed by n (one to four components, the same n across the signature), v (two to four)
   or a fixed count; s2, sc, s2s and scas for the samplers, im for an image, - for void. Several
   signatures are separated by |. */
#define BUILTIN_FUNCTIONS(X) \
    X(ABS, "abs", "fn fn|in in") \
    X(SIGN, "sign", "fn fn") \
    X(FLOOR, "floor", "fn fn") \
    X(CEIL, "ceil", "fn fn") \
    X(FRACT, "fract", "fn fn") \
    X(MOD, "mod", "fn fn fn|fn fn f1") \
    X(MIN, "min", "fn fn fn|fn fn f1|in in in|in in i1|un un un|un un u1") \
    X(MAX, "max", "fn fn fn|fn fn f1|in in in|in in i1|un un un|un un u1") \
    X(CLAMP, "clamp", "fn fn fn fn|fn fn f1 f1|in in in in|in in i1 i1|un un un un|un un u1 u1") \
    X(MIX, "mix", "fn fn fn fn|fn fn fn f1|fn fn fn bn") \
    X(STEP, "step", "fn fn fn|fn f1 fn") \
    X(SMOOTHSTEP, "smoothstep", "fn fn fn fn|fn f1 f1 fn") \
    X(SQRT, "sqrt", "fn fn") \
    X(INVERSE_SQRT, "inversesqrt", "fn fn") \
    X(POW, "pow", "fn fn fn") \
    X(EXP, "exp", "fn fn") \
    X(EXP2, "exp2", "fn fn") \
    X(LOG, "log", "fn fn") \
    X(LOG2, "log2", "fn fn") \
    X(SIN, "sin", "fn fn") \
    X(COS, "cos", "fn fn") \
    X(TAN, "tan", "fn fn") \
    X(ASIN, "asin", "fn fn") \
    X(ACOS, "acos", "fn fn") \
    X(ATAN, "atan", "fn fn fn|fn fn") \
    X(LENGTH, "length", "f1 fn") \
    X(DISTANCE, "distance", "f1 fn fn") \
    X(DOT, "dot", "f1 fn fn") \
    X(CROSS, "cross", "f3 f3 f3") \
    X(NORMALIZE, "normalize", "fn fn") \
    X(REFLECT, "reflect", "fn fn fn") \
    X(REFRACT, "refract", "fn fn fn f1") \
    X(ANY, "any", "b1 bv") \
    X(ALL, "all", "b1 bv") \
    X(LESS_THAN, "lessThan", "bv fv fv|bv iv iv|bv uv uv") \
    X(LESS_THAN_EQUAL, "lessThanEqual", "bv fv fv|bv iv iv|bv uv uv") \
    X(GREATER_THAN, "greaterThan", "bv fv fv|bv iv iv|bv uv uv") \
    X(GREATER_THAN_EQUAL, "greaterThanEqual", "bv fv fv|bv iv iv|bv uv uv") \
    X(FLOAT_BITS_TO_UINT, "floatBitsToUint", "un fn") \
    X(UINT_BITS_TO_FLOAT, "uintBitsToFloat", "fn un") \
    X(BITFIELD_REVERSE, "bitfieldReverse", "un un|in in") \
    X(DFDX, "dFdx", "fn fn") \
    X(DFDY, "dFdy", "fn fn") \
    X(FWIDTH, "fwidth", "fn fn") \
    X(TEXTURE, "texture", "f4 s2 f2|f4 s2 f2 f1|f4 sc f3|f1 s2s f3|f1 scas f4 f1") \
    X(TEXTURE_LOD, "textureLod", "f4 s2 f2 f1|f4 sc f3 f1") \
    X(TEXEL_FETCH, "texelFetch", "f4 s2 i2 i1") \
    X(TEXTURE_SIZE, "textureSize", "i2 s2 i1|i2 sc i1") \
    X(TEXTURE_QUERY_LOD, "textureQueryLod", "f2 s2 f2") \
    X(IMAGE_LOAD, "imageLoad", "f4 im i2") \
    X(IMAGE_STORE, "imageStore", "- im i2 f4") \
    X(IMAGE_SIZE, "imageSize", "i2 im") \
    X(ATOMIC_ADD, "atomicAdd", "u1 u1 u1|i1 i1 i1") \
    X(BARRIER, "barrier", "-")

#define BUILTIN_ENUM(id, name, signatures) BUILTIN_##id,
typedef enum { BUILTIN_FUNCTIONS(BUILTIN_ENUM) BUILTIN_FUNCTION_COUNT } BuiltinFunction;
#undef BUILTIN_ENUM

/* ---------------------------------------------------------------- a compiled stage */
typedef struct {
    ShaderStage stage;
    Function *main;
    Function **functions;        /* in the order defined; only those with used set are reached from main */
    u32 function_count;
    Symbol **globals;            /* every global variable and constant, in declaration order */
    u32 global_count;
    Block **blocks;
    u32 block_count;
    const Type **structs;        /* struct types, in declaration order */
    u32 struct_count;
    u32 local_size[3];           /* compute */
    Symbol *builtins[BUILTIN_VARIABLE_COUNT];   /* the gl_ variables this stage has; used marks the ones it reads or writes */
} Shader;

/* Compiles one stage of source: the stage's name is #defined as the source is preprocessed.
   Returns null on an error, written to error as "line N: what". The result lives until the next
   call. */
const Shader *shader_compile(const char *source, const char *stage_name, ShaderStage stage, char *error, u32 error_size);

/* The stage written back as GLSL 4.60 (glsl.c): the typed tree made text, so the OpenGL driver can
   check our front end by running what it understood. Returns the length, or 0 if out ran short. */
u64 shader_glsl(const Shader *shader, char *out, u64 room);

/* The stage as SPIR-V 1.3 for Vulkan 1.1 (spirv.c). OpenGL numbers uniform blocks, samplers,
   images and buffers separately, so each kind keeps its binding number in a descriptor set of its
   own: 0 uniform blocks, 1 samplers, 2 images, 3 buffer blocks. Loose uniforms become one push
   constant block laid out as std430 in location order. A vertex stage's outputs without a location
   take the next free ones, and the fragment stage compiled next finds them by name, so compile a
   program's vertex stage before its fragment stage. The words live until the next call. */
enum { SET_UNIFORM_BLOCKS, SET_SAMPLERS, SET_IMAGES, SET_BUFFERS };
#define NO_UNIFORM 0xFFFFFFFFu
typedef struct {
    const u32 *words;
    u32 word_count;
    u32 push_constant_size;
    u32 uniform_offset[32];   /* by location: where that loose uniform sits in the push constants, or NO_UNIFORM */
} Spirv;
int shader_spirv(const Shader *shader, Spirv *out, char *error, u32 error_size);

/* The stage as Metal Shading Language 2.1 (msl.c), for metal.c. Resource numbers, as the host
   binds them: [[buffer(b)]] for uniform block b (up to 7), [[buffer(8 + b)]] for buffer block b (up to 21), and
   [[buffer(30)]] for the loose uniforms, one struct in location order with Metal's own layout;
   [[texture(b)]] with [[sampler(b)]] for sampler b, [[texture(16 + b)]] for image b; vertex
   attributes at [[attribute(location)]]. The entry point is vertex_main, fragment_main or
   compute_main. Depth comes out 0..w, as on Vulkan; the host draws with a flipped viewport so
   rows sit in memory as OpenGL's do (see vkgl.c). Returns the length, or 0 if out ran short or
   the stage uses something Metal cannot match, written to error. */
u64 shader_msl(const Shader *shader, char *out, u64 room, char *error, u32 error_size);

/* A float as text that reads back to exactly its bits, for the text back ends. Returns the end. */
char *shader_float_text(char *text, float value);

/* The numeric type with these parts, for backends that build types of their own. */
const Type *numeric_type(Base base, u32 rows, u32 columns);

#endif
