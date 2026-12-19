/* Direct3D 12 backend. No Windows SDK and no shader compiler: COM interfaces are
   called through their vtables by method index, and both shaders are assembled
   here as DXBC (shader model 5.0) tokens inside a DXBC container whose checksum
   (a variant of MD5) is computed by hand. The outside symbols are the D3D12
   runtime's own exports and kernel32's event calls. It renders off-screen and
   reads the frame back. The D3D12 debug layer, when present, counts messages. */

#include "engine.h"

typedef struct { u32 a; u16 b, c; u8 d[8]; } Guid;
typedef void *Com;   /* any COM object: its first field points to its table of methods */
typedef struct { u64 pointer; } DescriptorHandle;

/* COM(object, method index, result type, parameter types...)(object, arguments...) */
#define COM(object, index, result, ...) ((result (*)(Com, ##__VA_ARGS__))(*(void ***)(object))[index])
#define RELEASE(object) do { if (object) COM(object, 2, u32)(object); } while (0)

__declspec(dllimport) i32 D3D12CreateDevice(Com adapter, u32 feature_level, const Guid *iid, Com *device);
__declspec(dllimport) i32 D3D12GetDebugInterface(const Guid *iid, Com *debug);
__declspec(dllimport) i32 D3D12SerializeRootSignature(const void *description, u32 version, Com *blob, Com *error_blob);
__declspec(dllimport) void *CreateEventA(void *security, i32 manual_reset, i32 initial_state, const char *name);
__declspec(dllimport) u32 WaitForSingleObject(void *handle, u32 milliseconds);
__declspec(dllimport) i32 CloseHandle(void *handle);

static const Guid IID_DEVICE = { 0x189819f1, 0x1db6, 0x4b57, { 0xbe, 0x54, 0x18, 0x21, 0x33, 0x9b, 0x85, 0xf7 } };
static const Guid IID_COMMAND_QUEUE = { 0x0ec870a6, 0x5d7e, 0x4c22, { 0x8c, 0xfc, 0x5b, 0xaa, 0xe0, 0x76, 0x16, 0xed } };
static const Guid IID_COMMAND_ALLOCATOR = { 0x6102dee4, 0xaf59, 0x4b09, { 0xb9, 0x99, 0xb4, 0x4d, 0x73, 0xf0, 0x9b, 0x24 } };
static const Guid IID_COMMAND_LIST = { 0x5b160d0f, 0xac1b, 0x4185, { 0x8b, 0xa8, 0xb3, 0xae, 0x42, 0xa5, 0xa4, 0x55 } };
static const Guid IID_ROOT_SIGNATURE = { 0xc54a6b66, 0x72df, 0x4ee8, { 0x8b, 0xe5, 0xa9, 0x46, 0xa1, 0x42, 0x92, 0x14 } };
static const Guid IID_PIPELINE_STATE = { 0x765a30f3, 0xf624, 0x4c6f, { 0xa8, 0x28, 0xac, 0xe9, 0x48, 0x62, 0x24, 0x45 } };
static const Guid IID_RESOURCE = { 0x696442be, 0xa72e, 0x4059, { 0xbc, 0x79, 0x5b, 0x5c, 0x98, 0x04, 0x0f, 0xad } };
static const Guid IID_DESCRIPTOR_HEAP = { 0x8efb471d, 0x616c, 0x4f49, { 0x90, 0xf7, 0x12, 0x7b, 0xb7, 0x63, 0xfa, 0x51 } };
static const Guid IID_FENCE = { 0x0a753dcf, 0xc4d8, 0x4b91, { 0xad, 0xf6, 0xbe, 0x5a, 0x60, 0xd9, 0x5a, 0x76 } };
static const Guid IID_DEBUG = { 0x344488b7, 0x6846, 0x474b, { 0xb9, 0x89, 0xf0, 0x27, 0x44, 0x82, 0x45, 0xe0 } };
static const Guid IID_INFO_QUEUE = { 0x0742a90b, 0xc387, 0x483f, { 0xb9, 0x46, 0x30, 0xa7, 0xe4, 0xe6, 0x14, 0x58 } };

typedef struct { u32 type, priority, flags, node_mask; } QueueDescription;
typedef struct { u32 type, count, flags, node_mask; } HeapDescription;
typedef struct { u32 type, cpu_page, memory_pool, creation_nodes, visible_nodes; } HeapProperties;
typedef struct { u32 dimension; u64 alignment, width; u32 height; u16 depth, mip_levels; u32 format, sample_count, sample_quality, layout, flags; } ResourceDescription;
typedef struct { u32 format; float values[4]; } ClearValue;
typedef struct { u32 type; union { struct { u32 shader_register, space, count; } constants; struct { u32 shader_register, space; } descriptor; struct { u32 count; const void *ranges; } table; }; u32 visibility; } RootParameter;
typedef struct { u32 parameter_count; const RootParameter *parameters; u32 sampler_count; const void *samplers; u32 flags; } RootSignatureDescription;
typedef struct { const void *code; u64 size; } Bytecode;
typedef struct { u32 blend, logic, source, destination, operation, source_alpha, destination_alpha, alpha_operation, logic_op; u8 write_mask; } TargetBlend;
typedef struct { u32 fail, depth_fail, pass, compare; } StencilOperations;
typedef struct { const char *semantic; u32 semantic_index, format, slot, offset, slot_class, step_rate; } InputElement;
typedef struct {
    Com root_signature;
    Bytecode vertex, pixel, domain, hull, geometry;
    struct { const void *declarations; u32 entry_count; const u32 *strides; u32 stride_count, rasterized_stream; } stream_output;
    struct { u32 alpha_to_coverage, independent; TargetBlend targets[8]; } blend;
    u32 sample_mask;
    struct { u32 fill, cull, front_counter_clockwise; i32 depth_bias; float bias_clamp, slope_bias; u32 depth_clip, multisample, antialiased_lines, forced_samples, conservative; } rasterizer;
    struct { u32 depth_enable, depth_write_mask, depth_function, stencil_enable; u8 stencil_read_mask, stencil_write_mask; StencilOperations front, back; } depth_stencil;
    struct { const InputElement *elements; u32 count; } input_layout;
    u32 strip_cut, topology_type, target_count, target_formats[8], depth_format, sample_count, sample_quality, node_mask;
    struct { const void *blob; u64 size; } cached;
    u32 flags;
} PipelineDescription;
typedef struct { u32 type, flags; Com resource; u32 subresource, before, after; } Barrier;
typedef struct { float x, y, width, height, min_depth, max_depth; } Viewport;
typedef struct { i32 left, top, right, bottom; } Rectangle;
typedef struct { u64 address; u32 size, stride; } VertexBufferView;
typedef struct { Com resource; u32 type; union { u32 subresource; struct { u64 offset; u32 format, width, height, depth, row_pitch; } footprint; }; } CopyLocation;
typedef struct { u32 category, severity, id; const char *description; u64 length; } DebugMessage;

enum {   /* the API constants we use */
    FORMAT_R32G32B32_FLOAT = 6, FORMAT_R32G32_UINT = 17, FORMAT_D32_FLOAT = 40, FORMAT_B8G8R8A8_UNORM = 87,
    HEAP_DEFAULT = 1, HEAP_UPLOAD = 2, HEAP_READBACK = 3,
    STATE_RENDER_TARGET = 0x4, STATE_DEPTH_WRITE = 0x10, STATE_COPY_DEST = 0x400, STATE_COPY_SOURCE = 0x800, STATE_GENERIC_READ = 0xAC3
};

/* ======================================================================
   DXBC by hand: shader model 5.0 tokens, signatures and the container
   ====================================================================== */

enum { OPERAND_TEMP = 0, OPERAND_INPUT = 1, OPERAND_OUTPUT = 2, OPERAND_IMMEDIATE = 4, OPERAND_RESOURCE = 7, OPERAND_CONSTANT_BUFFER = 8 };
enum { DXBC_ADD = 0, DXBC_AND = 1, DXBC_FTOI = 27, DXBC_IADD = 30, DXBC_IEQ = 32, DXBC_ISHL = 41, DXBC_MAD = 50, DXBC_MIN = 51,
       DXBC_MAX = 52, DXBC_MOV = 54, DXBC_MOVC = 55, DXBC_MUL = 56, DXBC_RET = 62, DXBC_ROUND_NI = 65, DXBC_USHR = 85,
       DXBC_UTOF = 86, DXBC_DCL_CONSTANT_BUFFER = 89, DXBC_DCL_INPUT = 95, DXBC_DCL_INPUT_PS = 98, DXBC_DCL_OUTPUT = 101,
       DXBC_DCL_OUTPUT_SIV = 103, DXBC_DCL_TEMPS = 104, DXBC_DCL_RESOURCE_STRUCTURED = 162, DXBC_LD_STRUCTURED = 167 };
enum { SATURATE = 1 << 13 };
#define SWIZZLE(x, y, z, w) ((x) | (y) << 2 | (z) << 4 | (w) << 6)
#define XYZW SWIZZLE(0, 1, 2, 3)
#define XXXX SWIZZLE(0, 0, 0, 0)
#define YYYY SWIZZLE(1, 1, 1, 1)
#define ZZZZ SWIZZLE(2, 2, 2, 2)
#define WWWW SWIZZLE(3, 3, 3, 3)
#define XYZX SWIZZLE(0, 1, 2, 0)
#define XYXX SWIZZLE(0, 1, 0, 0)

static u32 tokens[512];
static u32 token_count, instruction_start;

static void token(u32 value) { tokens[token_count++] = value; }

static void begin(u32 opcode) {
    instruction_start = token_count;
    token(opcode);
}

static void end(void) { tokens[instruction_start] |= (token_count - instruction_start) << 24; }

/* Operand tokens: 4 components, then a write mask or a read swizzle, the register type and one index. */
static void destination(u32 type, u32 index, u32 mask) {
    token(2 | 0 << 2 | mask << 4 | type << 12 | 1 << 20);
    token(index);
}

static void source(u32 type, u32 index, u32 swizzle) {
    token(2 | 1 << 2 | swizzle << 4 | type << 12 | 1 << 20);
    token(index);
}

static void constant_buffer(u32 element) {
    token(2 | 1 << 2 | XYZW << 4 | OPERAND_CONSTANT_BUFFER << 12 | 2 << 20);
    token(0);   /* cb0 */
    token(element);
}

static void immediate(u32 x, u32 y, u32 z, u32 w) {
    token(2 | OPERAND_IMMEDIATE << 12);
    token(x);
    token(y);
    token(z);
    token(w);
}

static void scalar(u32 value) {
    token(1 | OPERAND_IMMEDIATE << 12);
    token(value);
}

static u32 bits(float value) {
    union { float f; u32 u; } converted = { value };
    return converted.u;
}

/* dst = op(a, b) and dst = op(a, b, c) where operands are pre-encoded through these helpers. */
#define INSTRUCTION(opcode, ...) do { begin(opcode); __VA_ARGS__; end(); } while (0)

static void build_vertex_tokens(void) {
    token_count = 0;
    token(1 << 16 | 5 << 4 | 0);   /* vertex shader, model 5.0 */
    token(0);                      /* length, patched below */
    INSTRUCTION(DXBC_DCL_CONSTANT_BUFFER, token(2 | 1 << 2 | XYZW << 4 | OPERAND_CONSTANT_BUFFER << 12 | 2 << 20); token(0); token(4));
    INSTRUCTION(DXBC_DCL_INPUT, destination(OPERAND_INPUT, 0, 0x7));
    INSTRUCTION(DXBC_DCL_INPUT, destination(OPERAND_INPUT, 1, 0x7));
    INSTRUCTION(DXBC_DCL_INPUT, destination(OPERAND_INPUT, 2, 0x3));
    INSTRUCTION(DXBC_DCL_OUTPUT_SIV, destination(OPERAND_OUTPUT, 0, 0xF); token(1 /* position */));
    INSTRUCTION(DXBC_DCL_OUTPUT, destination(OPERAND_OUTPUT, 1, 0xF));
    INSTRUCTION(DXBC_DCL_OUTPUT, destination(OPERAND_OUTPUT, 2, 0x3));
    INSTRUCTION(DXBC_DCL_TEMPS, token(1));

    /* clip = columns of the matrix weighted by x, y, z, plus the last column */
    INSTRUCTION(DXBC_MUL, destination(OPERAND_TEMP, 0, 0xF); constant_buffer(0); source(OPERAND_INPUT, 0, XXXX));
    INSTRUCTION(DXBC_MAD, destination(OPERAND_TEMP, 0, 0xF); constant_buffer(1); source(OPERAND_INPUT, 0, YYYY); source(OPERAND_TEMP, 0, XYZW));
    INSTRUCTION(DXBC_MAD, destination(OPERAND_TEMP, 0, 0xF); constant_buffer(2); source(OPERAND_INPUT, 0, ZZZZ); source(OPERAND_TEMP, 0, XYZW));
    INSTRUCTION(DXBC_ADD, destination(OPERAND_TEMP, 0, 0xF); source(OPERAND_TEMP, 0, XYZW); constant_buffer(3));
    INSTRUCTION(DXBC_MOV, destination(OPERAND_OUTPUT, 0, 0xF); source(OPERAND_TEMP, 0, XYZW));
    INSTRUCTION(DXBC_MOV, destination(OPERAND_OUTPUT, 1, 0x7); source(OPERAND_INPUT, 1, XYZX));
    INSTRUCTION(DXBC_MOV, destination(OPERAND_OUTPUT, 1, 0x8); source(OPERAND_TEMP, 0, WWWW));   /* view depth for fog */
    INSTRUCTION(DXBC_MOV, destination(OPERAND_OUTPUT, 2, 0x3); source(OPERAND_INPUT, 2, XYXX));
    INSTRUCTION(DXBC_RET, (void)0);
    tokens[1] = token_count;
}

/* The same arithmetic as the software rasterizer's shade(). Inputs: v1 = u, v, light, view depth; v2 = kind, colour. */
static void build_pixel_tokens(void) {
    static const float horizon[3] = { HORIZON_RGB };
    token_count = 0;
    token(0 << 16 | 5 << 4 | 0);   /* pixel shader, model 5.0 */
    token(0);
    INSTRUCTION(DXBC_DCL_RESOURCE_STRUCTURED, token(OPERAND_RESOURCE << 12 | 1 << 20); token(0); token(4 /* stride */));
    INSTRUCTION(DXBC_DCL_INPUT_PS | 2 << 11 /* linear */, destination(OPERAND_INPUT, 1, 0xF));
    INSTRUCTION(DXBC_DCL_INPUT_PS | 1 << 11 /* constant */, destination(OPERAND_INPUT, 2, 0x3));
    INSTRUCTION(DXBC_DCL_OUTPUT, destination(OPERAND_OUTPUT, 0, 0xF));
    INSTRUCTION(DXBC_DCL_TEMPS, token(5));

    /* fog = saturate((z - FOG_START) / (FOG_END - FOG_START)) */
    INSTRUCTION(DXBC_ADD, destination(OPERAND_TEMP, 0, 0x2); source(OPERAND_INPUT, 1, WWWW); scalar(bits(-FOG_START)));
    INSTRUCTION(DXBC_MUL | SATURATE, destination(OPERAND_TEMP, 0, 0x2); source(OPERAND_TEMP, 0, YYYY); scalar(bits(1.0f / (FOG_END - FOG_START))));
    /* texel index = (kind & 3) * 4096 + (int(v * 64) & 63) * 64 + (int(u * 64) & 63) */
    INSTRUCTION(DXBC_MUL, destination(OPERAND_TEMP, 1, 0x3); source(OPERAND_INPUT, 1, XYXX);
                immediate(bits(TEXTURE_SIZE), bits(TEXTURE_SIZE), 0, 0));
    INSTRUCTION(DXBC_FTOI, destination(OPERAND_TEMP, 1, 0x3); source(OPERAND_TEMP, 1, XYXX));
    INSTRUCTION(DXBC_AND, destination(OPERAND_TEMP, 1, 0x3); source(OPERAND_TEMP, 1, XYXX); immediate(TEXTURE_SIZE - 1, TEXTURE_SIZE - 1, 0, 0));
    INSTRUCTION(DXBC_ISHL, destination(OPERAND_TEMP, 1, 0x2); source(OPERAND_TEMP, 1, YYYY); scalar(TEXTURE_BITS));
    INSTRUCTION(DXBC_AND, destination(OPERAND_TEMP, 1, 0x4); source(OPERAND_INPUT, 2, XXXX); scalar(TEXTURE_COUNT - 1));
    INSTRUCTION(DXBC_ISHL, destination(OPERAND_TEMP, 1, 0x4); source(OPERAND_TEMP, 1, ZZZZ); scalar(2 * TEXTURE_BITS));
    INSTRUCTION(DXBC_IADD, destination(OPERAND_TEMP, 1, 0x1); source(OPERAND_TEMP, 1, XXXX); source(OPERAND_TEMP, 1, YYYY));
    INSTRUCTION(DXBC_IADD, destination(OPERAND_TEMP, 1, 0x1); source(OPERAND_TEMP, 1, XXXX); source(OPERAND_TEMP, 1, ZZZZ));
    INSTRUCTION(DXBC_LD_STRUCTURED, destination(OPERAND_TEMP, 2, 0x1); source(OPERAND_TEMP, 1, XXXX); scalar(0);
                token(2 | 1 << 2 | XXXX << 4 | OPERAND_RESOURCE << 12 | 1 << 20); token(0));
    /* lit = floor(clamp(rgb(texel) * ((1 - fog) * light) + HORIZON * fog, 0, 255)) */
    INSTRUCTION(DXBC_USHR, destination(OPERAND_TEMP, 3, 0x7); source(OPERAND_TEMP, 2, XXXX); immediate(16, 8, 0, 0));
    INSTRUCTION(DXBC_AND, destination(OPERAND_TEMP, 3, 0x7); source(OPERAND_TEMP, 3, XYZX); immediate(255, 255, 255, 0));
    INSTRUCTION(DXBC_UTOF, destination(OPERAND_TEMP, 3, 0x7); source(OPERAND_TEMP, 3, XYZX));
    INSTRUCTION(DXBC_MAD, destination(OPERAND_TEMP, 0, 0x4); source(OPERAND_TEMP, 0, YYYY); scalar(bits(-1.0f)); scalar(bits(1.0f)));
    INSTRUCTION(DXBC_MUL, destination(OPERAND_TEMP, 0, 0x4); source(OPERAND_TEMP, 0, ZZZZ); source(OPERAND_INPUT, 1, ZZZZ));
    INSTRUCTION(DXBC_MUL, destination(OPERAND_TEMP, 3, 0x7); source(OPERAND_TEMP, 3, XYZX); source(OPERAND_TEMP, 0, ZZZZ));
    INSTRUCTION(DXBC_MAD, destination(OPERAND_TEMP, 3, 0x7); immediate(bits(horizon[0]), bits(horizon[1]), bits(horizon[2]), 0);
                source(OPERAND_TEMP, 0, YYYY); source(OPERAND_TEMP, 3, XYZX));
    INSTRUCTION(DXBC_MAX, destination(OPERAND_TEMP, 3, 0x7); source(OPERAND_TEMP, 3, XYZX); immediate(0, 0, 0, 0));
    INSTRUCTION(DXBC_MIN, destination(OPERAND_TEMP, 3, 0x7); source(OPERAND_TEMP, 3, XYZX);
                immediate(bits(255.0f), bits(255.0f), bits(255.0f), 0));
    INSTRUCTION(DXBC_ROUND_NI, destination(OPERAND_TEMP, 3, 0x7); source(OPERAND_TEMP, 3, XYZX));
    /* solid = rgb(flat colour); pick it when kind is SOLID */
    INSTRUCTION(DXBC_USHR, destination(OPERAND_TEMP, 4, 0x7); source(OPERAND_INPUT, 2, YYYY); immediate(16, 8, 0, 0));
    INSTRUCTION(DXBC_AND, destination(OPERAND_TEMP, 4, 0x7); source(OPERAND_TEMP, 4, XYZX); immediate(255, 255, 255, 0));
    INSTRUCTION(DXBC_UTOF, destination(OPERAND_TEMP, 4, 0x7); source(OPERAND_TEMP, 4, XYZX));
    INSTRUCTION(DXBC_IEQ, destination(OPERAND_TEMP, 0, 0x8); source(OPERAND_INPUT, 2, XXXX); scalar(KIND_SOLID));
    INSTRUCTION(DXBC_MOVC, destination(OPERAND_TEMP, 3, 0x7); source(OPERAND_TEMP, 0, WWWW); source(OPERAND_TEMP, 4, XYZX);
                source(OPERAND_TEMP, 3, XYZX));
    INSTRUCTION(DXBC_MUL, destination(OPERAND_OUTPUT, 0, 0x7); source(OPERAND_TEMP, 3, XYZX);
                immediate(bits(1.0f / 255.0f), bits(1.0f / 255.0f), bits(1.0f / 255.0f), 0));
    INSTRUCTION(DXBC_MOV, destination(OPERAND_OUTPUT, 0, 0x8); scalar(bits(1.0f)));
    INSTRUCTION(DXBC_RET, (void)0);
    tokens[1] = token_count;
}

typedef struct { const char *name; u32 index, system_value, component_type, register_number; u8 mask, used; } SignatureElement;

static u8 container[2][4096];
static u32 container_size[2];

static u32 add_signature(u8 *out, const char *fourcc, const SignatureElement *element, u32 count) {
    u32 *words = (u32 *)(out + 8), strings = 8 + count * 24;
    memcpy(out, fourcc, 4);
    words[0] = count;
    words[1] = 8;
    for (u32 i = 0; i < count; i++) {
        u32 *entry = words + 2 + i * 6;
        entry[0] = strings;
        entry[1] = element[i].index;
        entry[2] = element[i].system_value;
        entry[3] = element[i].component_type;
        entry[4] = element[i].register_number;
        entry[5] = (u32)element[i].mask | (u32)element[i].used << 8;
        u64 length = text_length(element[i].name) + 1;
        memcpy(out + 8 + strings, element[i].name, length);
        strings += (u32)length;
    }
    strings = (strings + 3) & ~3u;   /* padding bytes are already zero */
    ((u32 *)out)[1] = strings;
    return 8 + strings;
}

static void md5_block(u32 state[4], const u32 block[16]) {
    static const u32 K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391 };
    static const u32 shift[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };
    u32 a = state[0], b = state[1], c = state[2], d = state[3];
    for (u32 i = 0; i < 64; i++) {
        u32 f, g, round = i / 16;
        if (round == 0) f = (b & c) | (~b & d), g = i;
        else if (round == 1) f = (d & b) | (~d & c), g = (5 * i + 1) % 16;
        else if (round == 2) f = b ^ c ^ d, g = (3 * i + 5) % 16;
        else f = c ^ (b | ~d), g = (7 * i) % 16;
        u32 rotate = shift[round * 4 + i % 4], sum = a + f + K[i] + block[g];
        a = d;
        d = c;
        c = b;
        b += sum << rotate | sum >> (32 - rotate);
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

/* DXBC's checksum is MD5 over everything after the checksum field, with its own final padding:
   the bit count goes in the first word of the last block and (bits >> 2 | 1) in its last word. */
static void dxbc_checksum(const u8 *data, u32 size, u32 out[4]) {
    u32 state[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 }, block[16];
    u32 whole = size & ~63u, left = size - whole, bit_count = size * 8;
    for (u32 offset = 0; offset < whole; offset += 64) {
        memcpy(block, data + offset, 64);
        md5_block(state, block);
    }
    memset(block, 0, sizeof block);
    if (left >= 56) {
        memcpy(block, data + whole, left);
        ((u8 *)block)[left] = 0x80;
        md5_block(state, block);
        memset(block, 0, sizeof block);
        block[0] = bit_count;
    } else {
        block[0] = bit_count;
        memcpy((u8 *)block + 4, data + whole, left);
        ((u8 *)block)[4 + left] = 0x80;
    }
    block[15] = bit_count >> 2 | 1;
    md5_block(state, block);
    memcpy(out, state, 16);
}

static void build_container(int which, const SignatureElement *inputs, u32 input_count,
                            const SignatureElement *outputs, u32 output_count) {
    u8 *out = container[which];
    memset(out, 0, sizeof container[which]);
    u32 *header = (u32 *)out, size = 32 + 3 * 4;   /* magic, checksum, version, size, chunk count, 3 offsets */
    memcpy(out, "DXBC", 4);
    header[5] = 1;
    header[7] = 3;
    header[8] = size;
    size += add_signature(out + size, "ISGN", inputs, input_count);
    header[9] = size;
    size += add_signature(out + size, "OSGN", outputs, output_count);
    header[10] = size;
    memcpy(out + size, "SHEX", 4);
    ((u32 *)(out + size))[1] = token_count * 4;
    memcpy(out + size + 8, tokens, token_count * 4);
    size += 8 + token_count * 4;
    header[6] = size;
    dxbc_checksum(out + 20, size - 20, header + 1);
    container_size[which] = size;
}

static void build_shaders(void) {
    enum { SV_NONE = 0, SV_POSITION = 1, UINT = 1, FLOAT = 3 };
    const SignatureElement vertex_inputs[3] = { { "POSITION", 0, SV_NONE, FLOAT, 0, 0x7, 0x7 },
                                                { "TEXCOORD", 0, SV_NONE, FLOAT, 1, 0x7, 0x7 },
                                                { "TEXCOORD", 1, SV_NONE, UINT, 2, 0x3, 0x3 } };
    const SignatureElement varyings[3] = { { "SV_Position", 0, SV_POSITION, FLOAT, 0, 0xF, 0x0 },
                                           { "TEXCOORD", 0, SV_NONE, FLOAT, 1, 0xF, 0x0 },
                                           { "TEXCOORD", 1, SV_NONE, UINT, 2, 0x3, 0x0 } };
    const SignatureElement pixel_inputs[3] = { { "SV_Position", 0, SV_POSITION, FLOAT, 0, 0xF, 0x0 },
                                               { "TEXCOORD", 0, SV_NONE, FLOAT, 1, 0xF, 0xF },
                                               { "TEXCOORD", 1, SV_NONE, UINT, 2, 0x3, 0x3 } };
    const SignatureElement target[1] = { { "SV_Target", 0, SV_NONE, FLOAT, 0, 0xF, 0x0 } };
    build_vertex_tokens();
    build_container(0, vertex_inputs, 3, varyings, 3);
    build_pixel_tokens();
    build_container(1, pixel_inputs, 3, target, 1);
}

/* ======================================================================
   Device and resources
   ====================================================================== */

static struct {
    Com device, queue, allocator, list, root_signature, pipeline, fence, info_queue;
    Com rtv_heap, dsv_heap, color, depth, vertices, texels, readback;
    void *event, *vertex_memory;
    u64 fence_value;
} dx;

static void check(i32 result, const char *what) {
    if (result >= 0) return;
    print("D3D12 error 0x");
    char hex[9];
    for (int i = 0; i < 8; i++) hex[i] = "0123456789abcdef"[(u32)result >> (28 - 4 * i) & 15];
    hex[8] = 0;
    print(hex);
    print(" from ");
    fail(what);
}

static Com create_resource(u32 heap_type, const ResourceDescription *description, u32 state, const ClearValue *clear) {
    HeapProperties heap = { heap_type, 0, 0, 1, 1 };
    Com resource;
    check(COM(dx.device, 27, i32, const HeapProperties *, u32, const ResourceDescription *, u32, const ClearValue *, const Guid *, Com *)
              (dx.device, &heap, 0, description, state, clear, &IID_RESOURCE, &resource), "CreateCommittedResource");
    return resource;
}

static Com create_buffer(u32 heap_type, u64 size, u32 state) {
    ResourceDescription description = { 1 /* buffer */, 0, size, 1, 1, 1, 0, 1, 0, 1 /* row major */, 0 };
    return create_resource(heap_type, &description, state, 0);
}

static DescriptorHandle heap_start(Com heap) {   /* this method returns its struct through a hidden pointer */
    DescriptorHandle handle;
    COM(heap, 9, DescriptorHandle *, DescriptorHandle *)(heap, &handle);
    return handle;
}

static void create_targets(void) {
    HeapDescription rtv = { 2 /* RTV */, 1, 0, 0 }, dsv = { 3 /* DSV */, 1, 0, 0 };
    check(COM(dx.device, 14, i32, const HeapDescription *, const Guid *, Com *)(dx.device, &rtv, &IID_DESCRIPTOR_HEAP, &dx.rtv_heap), "CreateDescriptorHeap");
    check(COM(dx.device, 14, i32, const HeapDescription *, const Guid *, Com *)(dx.device, &dsv, &IID_DESCRIPTOR_HEAP, &dx.dsv_heap), "CreateDescriptorHeap");

    ResourceDescription color = { 3 /* 2D */, 0, RENDER_W, RENDER_H, 1, 1, FORMAT_B8G8R8A8_UNORM, 1, 0, 0, 1 /* render target */ };
    ClearValue black = { FORMAT_B8G8R8A8_UNORM, { 0, 0, 0, 1 } };
    dx.color = create_resource(HEAP_DEFAULT, &color, STATE_RENDER_TARGET, &black);
    ResourceDescription depth = { 3, 0, RENDER_W, RENDER_H, 1, 1, FORMAT_D32_FLOAT, 1, 0, 0, 2 /* depth stencil */ };
    ClearValue far = { FORMAT_D32_FLOAT, { 1, 0, 0, 0 } };
    dx.depth = create_resource(HEAP_DEFAULT, &depth, STATE_DEPTH_WRITE, &far);
    COM(dx.device, 20, void, Com, const void *, DescriptorHandle)(dx.device, dx.color, 0, heap_start(dx.rtv_heap));
    COM(dx.device, 21, void, Com, const void *, DescriptorHandle)(dx.device, dx.depth, 0, heap_start(dx.dsv_heap));
}

static void create_pipeline(void) {
    RootParameter parameters[2] = { { 1 /* 32-bit constants */, .constants = { 0, 0, 16 }, 1 /* vertex */ },
                                    { 3 /* shader resource */, .descriptor = { 0, 0 }, 5 /* pixel */ } };
    RootSignatureDescription root = { 2, parameters, 0, 0, 1 /* input layout */ };
    Com blob = 0, error = 0;
    if (D3D12SerializeRootSignature(&root, 1, &blob, &error) < 0) fail("D3D12SerializeRootSignature failed");
    check(COM(dx.device, 16, i32, u32, const void *, u64, const Guid *, Com *)
              (dx.device, 0, COM(blob, 3, void *)(blob), COM(blob, 4, u64)(blob), &IID_ROOT_SIGNATURE, &dx.root_signature),
          "CreateRootSignature");
    RELEASE(blob);

    build_shaders();
    InputElement elements[3] = { { "POSITION", 0, FORMAT_R32G32B32_FLOAT, 0, 0, 0, 0 },
                                 { "TEXCOORD", 0, FORMAT_R32G32B32_FLOAT, 0, 12, 0, 0 },
                                 { "TEXCOORD", 1, FORMAT_R32G32_UINT, 0, 24, 0, 0 } };
    PipelineDescription pipeline = { 0 };
    pipeline.root_signature = dx.root_signature;
    pipeline.vertex = (Bytecode){ container[0], container_size[0] };
    pipeline.pixel = (Bytecode){ container[1], container_size[1] };
    for (int i = 0; i < 8; i++)
        pipeline.blend.targets[i] = (TargetBlend){ 0, 0, 2, 1, 1, 2, 1, 1, 4 /* no-op */, 0xF };   /* the API defaults */
    pipeline.sample_mask = ~0u;
    pipeline.rasterizer.fill = 3;                      /* solid */
    pipeline.rasterizer.cull = 3;                      /* back */
    pipeline.rasterizer.front_counter_clockwise = 1;   /* our front faces wind counter-clockwise on screen */
    pipeline.rasterizer.depth_clip = 1;
    pipeline.depth_stencil.depth_enable = 1;
    pipeline.depth_stencil.depth_write_mask = 1;       /* all */
    pipeline.depth_stencil.depth_function = 4;         /* less or equal */
    pipeline.input_layout.elements = elements;
    pipeline.input_layout.count = 3;
    pipeline.topology_type = 3;                        /* triangles */
    pipeline.target_count = 1;
    pipeline.target_formats[0] = FORMAT_B8G8R8A8_UNORM;
    pipeline.depth_format = FORMAT_D32_FLOAT;
    pipeline.sample_count = 1;
    check(COM(dx.device, 10, i32, const PipelineDescription *, const Guid *, Com *)(dx.device, &pipeline, &IID_PIPELINE_STATE, &dx.pipeline),
          "CreateGraphicsPipelineState");
}

static int d3d12_start(int validate) {
    dx = (__typeof__(dx)){ 0 };
    if (validate) {
        Com debug;
        if (D3D12GetDebugInterface(&IID_DEBUG, &debug) >= 0) {
            COM(debug, 3, void)(debug);   /* EnableDebugLayer */
            RELEASE(debug);
        }
    }
    if (D3D12CreateDevice(0, 0xb000 /* feature level 11_0 */, &IID_DEVICE, &dx.device) < 0) {
        print("D3D12: no device available\n");
        return 0;
    }
    if (validate && COM(dx.device, 0, i32, const Guid *, Com *)(dx.device, &IID_INFO_QUEUE, &dx.info_queue) < 0) dx.info_queue = 0;
    if (validate && !dx.info_queue) print("D3D12: the debug layer is not available on this system\n");

    QueueDescription queue = { 0 /* direct */, 0, 0, 0 };
    check(COM(dx.device, 8, i32, const QueueDescription *, const Guid *, Com *)(dx.device, &queue, &IID_COMMAND_QUEUE, &dx.queue), "CreateCommandQueue");
    check(COM(dx.device, 9, i32, u32, const Guid *, Com *)(dx.device, 0, &IID_COMMAND_ALLOCATOR, &dx.allocator), "CreateCommandAllocator");
    create_targets();
    create_pipeline();
    check(COM(dx.device, 12, i32, u32, u32, Com, Com, const Guid *, Com *)(dx.device, 0, 0, dx.allocator, dx.pipeline, &IID_COMMAND_LIST, &dx.list),
          "CreateCommandList");
    COM(dx.list, 9, i32)(dx.list);   /* lists start open; close until the first frame */
    check(COM(dx.device, 36, i32, u64, u32, const Guid *, Com *)(dx.device, 0, 0, &IID_FENCE, &dx.fence), "CreateFence");
    dx.event = CreateEventA(0, 0, 0, 0);

    dx.texels = create_buffer(HEAP_UPLOAD, sizeof textures, STATE_GENERIC_READ);
    void *memory;
    check(COM(dx.texels, 8, i32, u32, const void *, void **)(dx.texels, 0, 0, &memory), "Map");
    memcpy(memory, textures, sizeof textures);
    COM(dx.texels, 9, void, u32, const void *)(dx.texels, 0, 0);
    dx.vertices = create_buffer(HEAP_UPLOAD, sizeof(Vertex) * MAX_VERTICES, STATE_GENERIC_READ);
    check(COM(dx.vertices, 8, i32, u32, const void *, void **)(dx.vertices, 0, 0, &dx.vertex_memory), "Map");
    dx.readback = create_buffer(HEAP_READBACK, RENDER_W * RENDER_H * 4, STATE_COPY_DEST);
    return 1;
}

static void transition(Com resource, u32 before, u32 after) {
    Barrier barrier = { 0 /* transition */, 0, resource, 0xFFFFFFFF /* all subresources */, before, after };
    COM(dx.list, 26, void, u32, const Barrier *)(dx.list, 1, &barrier);
}

static void d3d12_draw(const Frame *frame, u32 *pixels) {
    u32 total = frame->sky_count + frame->world_count + frame->hud_count;
    memcpy(dx.vertex_memory, frame->vertex, total * sizeof(Vertex));
    float world[16], screen[16];
    frame_matrices(frame, CLIP_DIRECT3D, world, screen);

    Com list = dx.list;
    check(COM(dx.allocator, 8, i32)(dx.allocator), "CommandAllocator::Reset");
    check(COM(list, 10, i32, Com, Com)(list, dx.allocator, dx.pipeline), "CommandList::Reset");
    DescriptorHandle rtv = heap_start(dx.rtv_heap), dsv = heap_start(dx.dsv_heap);
    COM(list, 46, void, u32, const DescriptorHandle *, i32, const DescriptorHandle *)(list, 1, &rtv, 0, &dsv);
    const float black[4] = { 0, 0, 0, 1 };
    COM(list, 48, void, DescriptorHandle, const float *, u32, const Rectangle *)(list, rtv, black, 0, 0);
    COM(list, 47, void, DescriptorHandle, u32, float, u8, u32, const Rectangle *)(list, dsv, 1 /* depth */, 1.0f, 0, 0, 0);
    COM(list, 30, void, Com)(list, dx.root_signature);
    Viewport viewport = { 0, 0, RENDER_W, RENDER_H, 0, 1 };
    Rectangle scissor = { 0, 0, RENDER_W, RENDER_H };
    COM(list, 21, void, u32, const Viewport *)(list, 1, &viewport);
    COM(list, 22, void, u32, const Rectangle *)(list, 1, &scissor);
    COM(list, 20, void, u32)(list, 4 /* triangle list */);
    VertexBufferView view = { COM(dx.vertices, 11, u64)(dx.vertices), sizeof(Vertex) * MAX_VERTICES, sizeof(Vertex) };
    COM(list, 44, void, u32, u32, const VertexBufferView *)(list, 0, 1, &view);
    COM(list, 40, void, u32, u64)(list, 1, COM(dx.texels, 11, u64)(dx.texels));

    const float *matrix[3] = { screen, world, screen };
    u32 counts[3] = { frame->sky_count, frame->world_count, frame->hud_count }, first = 0;
    for (int run = 0; run < 3; run++) {   /* sky, world, HUD */
        COM(list, 36, void, u32, u32, const void *, u32)(list, 0, 16, matrix[run], 0);
        if (counts[run]) COM(list, 12, void, u32, u32, u32, u32)(list, counts[run], 1, first, 0);
        first += counts[run];
    }

    transition(dx.color, STATE_RENDER_TARGET, STATE_COPY_SOURCE);
    CopyLocation destination = { dx.readback, 1 /* placed footprint */, .footprint = { 0, FORMAT_B8G8R8A8_UNORM, RENDER_W, RENDER_H, 1, RENDER_W * 4 } };
    CopyLocation source = { dx.color, 0 /* subresource */, .subresource = 0 };
    COM(list, 16, void, const CopyLocation *, u32, u32, u32, const CopyLocation *, const void *)(list, &destination, 0, 0, 0, &source, 0);
    transition(dx.color, STATE_COPY_SOURCE, STATE_RENDER_TARGET);
    check(COM(list, 9, i32)(list), "CommandList::Close");

    COM(dx.queue, 10, void, u32, const Com *)(dx.queue, 1, &list);
    check(COM(dx.queue, 14, i32, Com, u64)(dx.queue, dx.fence, ++dx.fence_value), "Signal");
    if (COM(dx.fence, 8, u64)(dx.fence) < dx.fence_value) {
        check(COM(dx.fence, 9, i32, u64, void *)(dx.fence, dx.fence_value, dx.event), "SetEventOnCompletion");
        WaitForSingleObject(dx.event, 0xFFFFFFFF);
    }

    const u32 *read;
    check(COM(dx.readback, 8, i32, u32, const void *, void **)(dx.readback, 0, 0, (void **)&read), "Map");
    for (int i = 0; i < RENDER_W * RENDER_H; i++) pixels[i] = read[i] & 0xFFFFFF;
    u64 nothing_written[2] = { 0, 0 };
    COM(dx.readback, 9, void, u32, const void *)(dx.readback, 0, nothing_written);
}

static u32 count_debug_messages(void) {
    if (!dx.info_queue) return VALIDATION_UNAVAILABLE;
    u64 stored = COM(dx.info_queue, 8, u64)(dx.info_queue);
    u32 problems = 0;
    for (u64 i = 0; i < stored; i++) {
        static u64 storage[512];
        u64 length = sizeof storage;
        if (COM(dx.info_queue, 5, i32, u64, DebugMessage *, u64 *)(dx.info_queue, i, (DebugMessage *)storage, &length) < 0) continue;
        DebugMessage *message = (DebugMessage *)storage;
        if (message->severity > 2) continue;   /* info and plain messages are not problems */
        problems++;
        print("[d3d12 debug layer] ");
        print(message->description);
        print("\n");
    }
    return problems;
}

static u32 d3d12_stop(void) {
    u32 messages = count_debug_messages();
    Com objects[] = { dx.readback, dx.vertices, dx.texels, dx.fence, dx.list, dx.pipeline, dx.root_signature,
                      dx.depth, dx.color, dx.dsv_heap, dx.rtv_heap, dx.allocator, dx.queue, dx.info_queue, dx.device };
    for (u32 i = 0; i < sizeof objects / sizeof objects[0]; i++) RELEASE(objects[i]);
    CloseHandle(dx.event);
    return messages;
}

const Backend d3d12_backend = { "DX12", d3d12_start, d3d12_draw, d3d12_stop };
