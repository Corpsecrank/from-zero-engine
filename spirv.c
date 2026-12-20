/* SPIR-V from the typed tree (SPIR-V 1.3, for Vulkan 1.1). Structured control flow comes straight
   from GLSL's if, for, while and do; && || and ?: become branches joined by OpPhi when a side could
   have an effect or touch memory out of range, and OpLogicalAnd, OpLogicalOr or OpSelect when not.
   Values are always in their plain types: a struct or array loaded from a uniform or buffer block
   (whose types carry offsets and strides) is rebuilt member by member, as SPIR-V types that differ
   only in layout are different types. Numbering follows the SPIR-V 1.3 specification and the
   GLSL.std.450 extended instruction set. */

#include "shader.h"

/* ---------------------------------------------------------------- numbers from the specification */

enum {
    OpName = 5, OpExtInstImport = 11, OpExtInst = 12, OpMemoryModel = 14, OpEntryPoint = 15, OpExecutionMode = 16, OpCapability = 17,
    OpTypeVoid = 19, OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeMatrix = 24, OpTypeImage = 25,
    OpTypeSampledImage = 27, OpTypeArray = 28, OpTypeRuntimeArray = 29, OpTypeStruct = 30, OpTypePointer = 32, OpTypeFunction = 33,
    OpConstantTrue = 41, OpConstantFalse = 42, OpConstant = 43, OpFunction = 54, OpFunctionParameter = 55, OpFunctionEnd = 56,
    OpFunctionCall = 57, OpVariable = 59, OpLoad = 61, OpStore = 62, OpAccessChain = 65, OpDecorate = 71, OpMemberDecorate = 72,
    OpVectorExtractDynamic = 77, OpVectorShuffle = 79, OpCompositeConstruct = 80, OpCompositeExtract = 81, OpCompositeInsert = 82,
    OpImageSampleImplicitLod = 87, OpImageSampleExplicitLod = 88, OpImageSampleDrefImplicitLod = 89, OpImageSampleDrefExplicitLod = 90,
    OpImageFetch = 95, OpImageRead = 98, OpImageWrite = 99, OpImage = 100, OpImageQuerySizeLod = 103, OpImageQuerySize = 104,
    OpImageQueryLod = 105, OpConvertFToU = 109, OpConvertFToS = 110, OpConvertSToF = 111, OpConvertUToF = 112, OpBitcast = 124,
    OpSNegate = 126, OpFNegate = 127, OpIAdd = 128, OpFAdd = 129, OpISub = 130, OpFSub = 131, OpIMul = 132, OpFMul = 133,
    OpUDiv = 134, OpSDiv = 135, OpFDiv = 136, OpUMod = 137, OpSRem = 138, OpFMod = 141, OpVectorTimesScalar = 142,
    OpMatrixTimesScalar = 143, OpVectorTimesMatrix = 144, OpMatrixTimesVector = 145, OpMatrixTimesMatrix = 146, OpDot = 148,
    OpAny = 154, OpAll = 155, OpLogicalEqual = 164, OpLogicalNotEqual = 165, OpLogicalOr = 166, OpLogicalAnd = 167, OpLogicalNot = 168,
    OpSelect = 169, OpIEqual = 170, OpINotEqual = 171, OpUGreaterThan = 172, OpSGreaterThan = 173, OpUGreaterThanEqual = 174,
    OpSGreaterThanEqual = 175, OpULessThan = 176, OpSLessThan = 177, OpULessThanEqual = 178, OpSLessThanEqual = 179,
    OpFOrdEqual = 180, OpFUnordNotEqual = 183, OpFOrdLessThan = 184, OpFOrdGreaterThan = 186, OpFOrdLessThanEqual = 188,
    OpFOrdGreaterThanEqual = 190, OpShiftRightLogical = 194, OpShiftRightArithmetic = 195, OpShiftLeftLogical = 196,
    OpBitwiseOr = 197, OpBitwiseXor = 198, OpBitwiseAnd = 199, OpNot = 200, OpBitReverse = 204, OpDPdx = 207, OpDPdy = 208,
    OpFwidth = 209, OpControlBarrier = 224, OpAtomicIAdd = 234, OpPhi = 245, OpLoopMerge = 246, OpSelectionMerge = 247,
    OpLabel = 248, OpBranch = 249, OpBranchConditional = 250, OpKill = 252, OpReturn = 253, OpReturnValue = 254, OpUnreachable = 255
};
enum { CapabilityShader = 1, CapabilitySampledCubeArray = 45, CapabilityStorageImageExtendedFormats = 49, CapabilityImageQuery = 50 };
enum { DecorationBlock = 2, DecorationColMajor = 5, DecorationArrayStride = 6, DecorationMatrixStride = 7, DecorationBuiltIn = 11,
       DecorationFlat = 14, DecorationNonWritable = 24, DecorationNonReadable = 25, DecorationLocation = 30, DecorationBinding = 33,
       DecorationDescriptorSet = 34, DecorationOffset = 35 };
enum { StorageUniformConstant = 0, StorageInput = 1, StorageUniform = 2, StorageOutput = 3, StorageWorkgroup = 4, StoragePrivate = 6,
       StorageFunction = 7, StoragePushConstant = 9, StorageBuffer = 12 };
enum { GlslFAbs = 4, GlslSAbs = 5, GlslFSign = 6, GlslFloor = 8, GlslCeil = 9, GlslFract = 10, GlslSin = 13, GlslCos = 14, GlslTan = 15,
       GlslAsin = 16, GlslAcos = 17, GlslAtan = 18, GlslAtan2 = 25, GlslPow = 26, GlslExp = 27, GlslLog = 28, GlslExp2 = 29, GlslLog2 = 30,
       GlslSqrt = 31, GlslInverseSqrt = 32, GlslFMin = 37, GlslUMin = 38, GlslSMin = 39, GlslFMax = 40, GlslUMax = 41, GlslSMax = 42,
       GlslFClamp = 43, GlslUClamp = 44, GlslSClamp = 45, GlslFMix = 46, GlslStep = 48, GlslSmoothStep = 49, GlslLength = 66,
       GlslDistance = 67, GlslCross = 68, GlslNormalize = 69, GlslReflect = 71, GlslRefract = 72 };
enum { PLAIN, STD140, STD430 };   /* the layouts a type may be laid out in */

/* ---------------------------------------------------------------- errors and sections */

static void *unwind[5];
static char *error_text;
static u32 error_room;

static void __attribute__((noreturn)) refuse(u32 line, const char *what) {
    char *out = error_text, *end = error_text + error_room - 1, number[16];
    *append_number(number, line) = 0;
    const char *parts[] = { "line ", number, ": ", what };
    for (u32 p = 0; p < 4; p++)
        for (const char *t = parts[p]; *t && out < end; t++) *out++ = *t;
    *out = 0;
    __builtin_longjmp(unwind, 1);
}

/* A module is assembled from sections, as SPIR-V fixes their order. */
typedef struct { u32 *words; u32 count, room; } Section;
static Section capabilities, header, names, decorations, types, functions, variables, body;
static Section *code;   /* where instructions of the function being built go: body, or variables for its OpVariables */

static void word(Section *s, u32 w) {
    if (s->count == s->room) refuse(0, "a SPIR-V section ran out of room");
    s->words[s->count++] = w;
}

static void emit(Section *s, u32 opcode, const u32 *operands, u32 count) {
    word(s, (count + 1) << 16 | opcode);
    for (u32 i = 0; i < count; i++) word(s, operands[i]);
}
#define OP(section, opcode, ...) emit((section), (opcode), (const u32[]){ __VA_ARGS__ }, sizeof((const u32[]){ __VA_ARGS__ }) / sizeof(u32))

static u32 string_words(const char *text, u32 *out) {   /* nul-terminated, padded to whole words */
    u32 count = (u32)(text_length(text) + 4) / 4;
    for (u32 i = 0; i < count; i++) out[i] = 0;
    for (u32 i = 0; text[i]; i++) out[i / 4] |= (u32)(u8)text[i] << (8 * (i % 4));
    return count;
}

static u32 next_id;
static u32 id(void) { return next_id++; }

static void name(u32 target, const char *text) {
    u32 operands[32];
    operands[0] = target;
    if (text_length(text) > 100) return;
    emit(&names, OpName, operands, 1 + string_words(text, operands + 1));
}

/* ---------------------------------------------------------------- types */

static const Shader *shader;
static u64 used_capabilities;   /* bit per capability number below 64 */

static void need(u32 capability) {
    if (used_capabilities >> capability & 1) return;
    used_capabilities |= 1ull << capability;
    OP(&capabilities, OpCapability, capability);
}

typedef struct { const Type *type; u32 layout, id; } TypeId;
static TypeId type_ids[256];
static u32 type_id_count;

static u32 type_id(const Type *t, u32 layout);
static u32 constant_bits(const Type *t, u32 bits);

static void size_of(const Type *t, u32 layout, u32 *size, u32 *align);

static u32 round_up(u32 value, u32 to) { return (value + to - 1) / to * to; }

static u32 column_stride(const Type *matrix, u32 layout) { return layout == STD430 && matrix->rows == 2 ? 8 : 16; }

static u32 array_stride(const Type *array, u32 layout) {
    u32 size, align;
    size_of(array->element, layout, &size, &align);
    return layout == STD140 ? round_up(round_up(size, align), 16) : round_up(size, align);
}

/* std140 and std430 sizes and alignments (OpenGL 4.6 specification, 7.6.2.2). */
static void size_of(const Type *t, u32 layout, u32 *size, u32 *align) {
    switch (t->kind) {
    case KIND_NUMERIC:
        if (t->columns > 1) {
            *align = column_stride(t, layout);
            *size = *align * t->columns;
        } else {
            *size = 4 * t->rows;
            *align = t->rows == 1 ? 4 : t->rows == 2 ? 8 : 16;
        }
        return;
    case KIND_ARRAY: {
        u32 element_size, element_align;
        size_of(t->element, layout, &element_size, &element_align);
        *align = layout == STD140 ? round_up(element_align, 16) : element_align;
        *size = array_stride(t, layout) * (t->length ? t->length : 1);
        return;
    }
    case KIND_STRUCT: {
        u32 offset = 0, most = 4;
        for (u32 f = 0; f < t->field_count; f++) {
            u32 s, a;
            size_of(t->fields[f].type, layout, &s, &a);
            offset = round_up(offset, a) + s;
            if (a > most) most = a;
        }
        *align = layout == STD140 ? round_up(most, 16) : most;
        *size = round_up(offset, *align);
        return;
    }
    default:
        refuse(0, "this type cannot be in a uniform or buffer block");
    }
}

/* The offset, and the matrix decorations it needs, of a member of a laid-out struct. */
static void decorate_member(u32 struct_id, u32 member, const Type *t, u32 offset, u32 layout) {
    OP(&decorations, OpMemberDecorate, struct_id, member, DecorationOffset, offset);
    while (t->kind == KIND_ARRAY) t = t->element;
    if (t->kind == KIND_NUMERIC && t->columns > 1) {
        OP(&decorations, OpMemberDecorate, struct_id, member, DecorationColMajor);
        OP(&decorations, OpMemberDecorate, struct_id, member, DecorationMatrixStride, column_stride(t, layout));
    }
}

static void decorate_members(u32 struct_id, const Type *const *member_types, u32 count, u32 layout) {
    u32 offset = 0;
    for (u32 m = 0; m < count; m++) {
        u32 size, align;
        size_of(member_types[m], layout, &size, &align);
        offset = round_up(offset, align);
        decorate_member(struct_id, m, member_types[m], offset, layout);
        offset += size;
    }
}

static u32 type_id(const Type *t, u32 layout) {
    if (t->kind != KIND_ARRAY && t->kind != KIND_STRUCT) layout = PLAIN;   /* only these carry a layout */
    for (u32 i = 0; i < type_id_count; i++)
        if (type_ids[i].type == t && type_ids[i].layout == layout) return type_ids[i].id;
    u32 result = 0;
    switch (t->kind) {
    case KIND_VOID: result = id(), OP(&types, OpTypeVoid, result); break;
    case KIND_NUMERIC:
        if (t->columns > 1) {
            u32 column = type_id(numeric_type(t->base, t->rows, 1), PLAIN);
            result = id(), OP(&types, OpTypeMatrix, result, column, t->columns);
        } else if (t->rows > 1) {
            u32 component = type_id(numeric_type(t->base, 1, 1), PLAIN);
            result = id(), OP(&types, OpTypeVector, result, component, t->rows);
        } else if (t->base == BASE_BOOL) {
            result = id(), OP(&types, OpTypeBool, result);
        } else if (t->base == BASE_FLOAT) {
            result = id(), OP(&types, OpTypeFloat, result, 32);
        } else {
            result = id(), OP(&types, OpTypeInt, result, 32, t->base == BASE_INT);
        }
        break;
    case KIND_SAMPLER: {
        u32 is_cube = t->sampler == SAMPLER_CUBE || t->sampler == SAMPLER_CUBE_ARRAY_SHADOW;
        u32 depth = t->sampler == SAMPLER_2D_SHADOW || t->sampler == SAMPLER_CUBE_ARRAY_SHADOW;
        u32 arrayed = t->sampler == SAMPLER_CUBE_ARRAY_SHADOW;
        if (arrayed) need(CapabilitySampledCubeArray);
        u32 image = id();
        OP(&types, OpTypeImage, image, type_id(numeric_type(BASE_FLOAT, 1, 1), PLAIN), is_cube ? 3 : 1, depth, arrayed, 0, 1, 0);
        result = id(), OP(&types, OpTypeSampledImage, result, image);
        break;
    }
    case KIND_IMAGE: {
        static const u32 FORMATS[] = { 2 /* Rgba16f */, 7 /* Rg16f */, 1 /* Rgba32f */ };
        if (t->format == FORMAT_RG16F) need(CapabilityStorageImageExtendedFormats);
        result = id(), OP(&types, OpTypeImage, result, type_id(numeric_type(BASE_FLOAT, 1, 1), PLAIN), 1, 0, 0, 0, 2, FORMATS[t->format]);
        break;
    }
    case KIND_ARRAY: {
        u32 element = type_id(t->element, layout);
        result = id();
        if (t->length) OP(&types, OpTypeArray, result, element, constant_bits(numeric_type(BASE_UINT, 1, 1), t->length));
        else OP(&types, OpTypeRuntimeArray, result, element);
        if (layout != PLAIN) OP(&decorations, OpDecorate, result, DecorationArrayStride, array_stride(t, layout));
        break;
    }
    case KIND_STRUCT: {
        u32 operands[64], count = 0;
        const Type *members[64];
        for (u32 f = 0; f < t->field_count; f++) members[f] = t->fields[f].type, operands[1 + count++] = type_id(t->fields[f].type, layout);
        result = operands[0] = id();
        emit(&types, OpTypeStruct, operands, 1 + count);
        name(result, t->name);
        if (layout != PLAIN) decorate_members(result, members, count, layout);
        break;
    }
    }
    if (type_id_count == sizeof type_ids / sizeof type_ids[0]) refuse(0, "too many SPIR-V types");
    type_ids[type_id_count++] = (TypeId){ t, layout, result };
    return result;
}

static u32 plain(const Type *t) { return type_id(t, PLAIN); }

typedef struct { u32 storage, pointee, id; } PointerId;
static PointerId pointer_ids[256];
static u32 pointer_id_count;

static u32 pointer_type(u32 storage, u32 pointee) {
    for (u32 i = 0; i < pointer_id_count; i++)
        if (pointer_ids[i].storage == storage && pointer_ids[i].pointee == pointee) return pointer_ids[i].id;
    u32 result = id();
    OP(&types, OpTypePointer, result, storage, pointee);
    if (pointer_id_count == sizeof pointer_ids / sizeof pointer_ids[0]) refuse(0, "too many SPIR-V pointer types");
    pointer_ids[pointer_id_count++] = (PointerId){ storage, pointee, result };
    return result;
}

typedef struct { u32 type, bits, id; } ConstantId;
static ConstantId constant_ids[1024];
static u32 constant_id_count;

static u32 constant_bits(const Type *t, u32 bits) {
    u32 type = plain(t);
    for (u32 i = 0; i < constant_id_count; i++)
        if (constant_ids[i].type == type && constant_ids[i].bits == bits) return constant_ids[i].id;
    u32 result = id();
    if (t->base == BASE_BOOL) OP(&types, bits ? OpConstantTrue : OpConstantFalse, type, result);
    else OP(&types, OpConstant, type, result, bits);
    if (constant_id_count == sizeof constant_ids / sizeof constant_ids[0]) refuse(0, "too many SPIR-V constants");
    constant_ids[constant_id_count++] = (ConstantId){ type, bits, result };
    return result;
}

static u32 int_constant(i32 value) { return constant_bits(numeric_type(BASE_INT, 1, 1), (u32)value); }
static u32 uint_constant(u32 value) { return constant_bits(numeric_type(BASE_UINT, 1, 1), value); }

static u32 one_of(Base base) {   /* 1 in the given base */
    return constant_bits(numeric_type(base, 1, 1), base == BASE_FLOAT ? 0x3F800000u : 1);
}

static u32 function_type(u32 return_type, const u32 *parameters, u32 count) {
    for (u32 w = 0; w < types.count; w += types.words[w] >> 16) {   /* the validator refuses two alike */
        if ((types.words[w] & 0xFFFF) != OpTypeFunction || types.words[w] >> 16 != 3 + count || types.words[w + 2] != return_type) continue;
        u32 same = 1;
        for (u32 i = 0; i < count; i++) same &= types.words[w + 3 + i] == parameters[i];
        if (same) return types.words[w + 1];
    }
    u32 operands[32];
    operands[0] = id(), operands[1] = return_type;
    for (u32 i = 0; i < count; i++) operands[2 + i] = parameters[i];
    emit(&types, OpTypeFunction, operands, 2 + count);
    return operands[0];
}

/* ---------------------------------------------------------------- variables */

static u32 glsl_set;
static u32 push_variable;
static u32 interface_ids[64], interface_count;
static u32 builtin_ids[BUILTIN_VARIABLE_COUNT];

static u32 variable(Section *s, u32 storage, const Type *t, u32 layout, const char *label) {
    u32 result = id();
    OP(s, OpVariable, pointer_type(storage, type_id(t, layout)), result, storage);
    if (label) name(result, label);
    return result;
}

static u32 local(const Type *t, const char *label) { return variable(&variables, StorageFunction, t, PLAIN, label); }

/* The locations a value of this type takes in a shader interface. */
static u32 location_count(const Type *t) {
    if (t->kind == KIND_ARRAY) return t->length * location_count(t->element);
    return t->kind == KIND_NUMERIC ? t->columns : 1;
}

static struct { const char *name; u32 location; } varyings[32];
static struct { const Type *type; u32 offset; } placed[32];   /* the push constants of the program being compiled, by location */
static u32 placed_end;   /* the last vertex stage's outputs, for its fragment stage */
static u32 varying_count;

static void interface_variables(Spirv *out) {
    u32 next_location = 0;
    for (u32 i = 0; i < shader->global_count; i++) {
        const Symbol *s = shader->globals[i];
        if ((s->storage == STORAGE_INPUT || s->storage == STORAGE_OUTPUT) && s->location >= 0 &&
            (u32)s->location + location_count(s->type) > next_location)
            next_location = (u32)s->location + location_count(s->type);
    }
    if (shader->stage == STAGE_VERTEX) varying_count = 0;
    /* A program's two stages share one push constant range, as an OpenGL program shares its
       uniform locations: the fragment stage keeps where its vertex stage put each location. */
    if (shader->stage != STAGE_FRAGMENT) {
        for (u32 location = 0; location < 32; location++) placed[location].type = 0;
        placed_end = 0;
    }
    Symbol *members[32];
    u32 member_count = 0;
    for (u32 location = 0; location < 32; location++)
        for (u32 i = 0; i < shader->global_count; i++) {
            Symbol *s = shader->globals[i];
            if (s->storage != STORAGE_UNIFORM || s->location != (i32)location) continue;
            if (!placed[location].type) {
                u32 size, align;
                size_of(s->type, STD430, &size, &align);
                placed[location].offset = round_up(placed_end, align);
                placed[location].type = s->type;
                placed_end = placed[location].offset + size;
            } else if (placed[location].type != s->type) {
                refuse(0, "a uniform location whose type differs between the vertex and fragment stage");
            }
            u32 m = member_count++;   /* members in offset order, as the layout rules want */
            while (m && placed[members[m - 1]->location].offset > placed[location].offset) members[m] = members[m - 1], m--;
            members[m] = s;
        }
    for (u32 i = 0; i < shader->global_count; i++)
        if (shader->globals[i]->storage == STORAGE_UNIFORM && (shader->globals[i]->location < 0 || shader->globals[i]->location >= 32))
            refuse(0, "a loose uniform needs a location below 32");
    for (u32 location = 0; location < 32; location++) out->uniform_offset[location] = placed[location].type ? placed[location].offset : NO_UNIFORM;
    out->push_constant_size = placed_end;
    if (member_count) {
        u32 operands[33], block = id();
        operands[0] = block;
        for (u32 m = 0; m < member_count; m++) members[m]->member = m, operands[1 + m] = type_id(members[m]->type, STD430);
        emit(&types, OpTypeStruct, operands, 1 + member_count);
        OP(&decorations, OpDecorate, block, DecorationBlock);
        for (u32 m = 0; m < member_count; m++) decorate_member(block, m, members[m]->type, placed[members[m]->location].offset, STD430);
        push_variable = id();
        OP(&types, OpVariable, pointer_type(StoragePushConstant, block), push_variable, StoragePushConstant);
        name(push_variable, "loose_uniforms");
    }
    for (u32 i = 0; i < shader->global_count; i++) {
        Symbol *s = shader->globals[i];
        switch (s->storage) {
        case STORAGE_INPUT: case STORAGE_OUTPUT: {
            int input = s->storage == STORAGE_INPUT;
            s->id = variable(&types, input ? StorageInput : StorageOutput, s->type, PLAIN, s->name);
            u32 location = (u32)s->location;
            if (s->location < 0) {
                if (shader->stage == STAGE_VERTEX && !input) {
                    location = next_location;
                    next_location += location_count(s->type);
                } else if (shader->stage == STAGE_FRAGMENT && input) {
                    u32 v = 0;
                    while (v < varying_count && !text_equal(varyings[v].name, s->name)) v++;
                    if (v == varying_count) refuse(0, "a fragment input the vertex stage before it does not write");
                    location = varyings[v].location;
                } else {
                    location = 0;   /* a fragment stage's single output */
                }
            }
            if (shader->stage == STAGE_VERTEX && !input && varying_count < 32) {
                static char copies[32][48];
                u32 n = 0;
                while (s->name[n] && n < 47) copies[varying_count][n] = s->name[n], n++;
                copies[varying_count][n] = 0;
                varyings[varying_count].name = copies[varying_count];
                varyings[varying_count++].location = location;
            }
            OP(&decorations, OpDecorate, s->id, DecorationLocation, location);
            if (s->flat) OP(&decorations, OpDecorate, s->id, DecorationFlat);
            interface_ids[interface_count++] = s->id;
            break;
        }
        case STORAGE_RESOURCE:
            if (!s->used) break;
            s->id = variable(&types, StorageUniformConstant, s->type, PLAIN, s->name);
            OP(&decorations, OpDecorate, s->id, DecorationDescriptorSet, s->type->kind == KIND_IMAGE ? SET_IMAGES : SET_SAMPLERS);
            OP(&decorations, OpDecorate, s->id, DecorationBinding, (u32)s->binding);
            if (s->access == ACCESS_READ_ONLY) OP(&decorations, OpDecorate, s->id, DecorationNonWritable);
            if (s->access == ACCESS_WRITE_ONLY) OP(&decorations, OpDecorate, s->id, DecorationNonReadable);
            break;
        case STORAGE_SHARED:
            if (s->used) s->id = variable(&types, StorageWorkgroup, s->type, PLAIN, s->name);
            break;
        case STORAGE_CONSTANT: case STORAGE_PRIVATE:
            if (s->used) s->id = variable(&types, StoragePrivate, s->type, PLAIN, s->name);
            break;
        default:
            break;
        }
    }
    for (u32 b = 0; b < shader->block_count; b++) {
        Block *block = shader->blocks[b];
        if (!block->used) continue;
        u32 layout = block->kind == BLOCK_UNIFORM ? STD140 : STD430, operands[65];
        const Type *member_types[64];
        if (block->member_count > 64) refuse(0, "a block with more than 64 members");
        u32 struct_id = id();
        operands[0] = struct_id;
        for (u32 m = 0; m < block->member_count; m++) {
            member_types[m] = block->members[m]->type;
            operands[1 + m] = type_id(member_types[m], layout);
            if (block->access == ACCESS_READ_ONLY) OP(&decorations, OpMemberDecorate, struct_id, m, DecorationNonWritable);
        }
        emit(&types, OpTypeStruct, operands, 1 + block->member_count);
        name(struct_id, block->name);
        OP(&decorations, OpDecorate, struct_id, DecorationBlock);
        decorate_members(struct_id, member_types, block->member_count, layout);
        u32 storage = block->kind == BLOCK_UNIFORM ? StorageUniform : StorageBuffer;
        block->id = id();
        OP(&types, OpVariable, pointer_type(storage, struct_id), block->id, storage);
        OP(&decorations, OpDecorate, block->id, DecorationDescriptorSet, block->kind == BLOCK_UNIFORM ? SET_UNIFORM_BLOCKS : SET_BUFFERS);
        OP(&decorations, OpDecorate, block->id, DecorationBinding, (u32)block->binding);
    }
    static const struct { u32 builtin, storage; } BUILTINS[BUILTIN_VARIABLE_COUNT] = {
        [BUILTIN_VERTEX_ID] = { 42, StorageInput }, [BUILTIN_INSTANCE_ID] = { 43, StorageInput },
        [BUILTIN_POSITION] = { 0, StorageOutput }, [BUILTIN_POINT_SIZE] = { 1, StorageOutput },
        [BUILTIN_FRAG_COORD] = { 15, StorageInput }, [BUILTIN_FRONT_FACING] = { 17, StorageInput },
        [BUILTIN_FRAG_DEPTH] = { 22, StorageOutput }, [BUILTIN_POINT_COORD] = { 16, StorageInput },
        [BUILTIN_GLOBAL_INVOCATION_ID] = { 28, StorageInput }, [BUILTIN_LOCAL_INVOCATION_ID] = { 27, StorageInput },
        [BUILTIN_LOCAL_INVOCATION_INDEX] = { 29, StorageInput }, [BUILTIN_WORK_GROUP_ID] = { 26, StorageInput } };
    for (u32 b = 0; b < BUILTIN_VARIABLE_COUNT; b++) {
        Symbol *s = shader->builtins[b];
        if (!s || !s->used) continue;
        builtin_ids[b] = variable(&types, BUILTINS[b].storage, s->type, PLAIN, s->name);
        OP(&decorations, OpDecorate, builtin_ids[b], DecorationBuiltIn, BUILTINS[b].builtin);
        interface_ids[interface_count++] = builtin_ids[b];
    }
}

/* ---------------------------------------------------------------- control flow state */

static u32 current_label;
static int in_main;   /* the statements being written are main's */
static void depth_to_vulkan(void);
static int terminated;
static struct { u32 merge, next; } loops[32];   /* break and continue targets */
static u32 loop_count;

static void label(u32 l) {
    OP(code, OpLabel, l);
    current_label = l;
    terminated = 0;
}

static void branch(u32 target) {
    if (terminated) return;
    OP(code, OpBranch, target);
    terminated = 1;
}

static void live(void) {   /* code after a return or break goes in a block nothing reaches */
    if (terminated) label(id());
}

/* ---------------------------------------------------------------- values */

static u32 value(const Node *n);
static void store(const Node *target, u32 v);

static u32 instruction(u32 opcode, u32 type, const u32 *operands, u32 count) {
    u32 result = id(), all[16];
    all[0] = type, all[1] = result;
    for (u32 i = 0; i < count; i++) all[2 + i] = operands[i];
    emit(code, opcode, all, 2 + count);
    return result;
}
#define INSTRUCTION(opcode, type, ...) instruction((opcode), (type), (const u32[]){ __VA_ARGS__ }, sizeof((const u32[]){ __VA_ARGS__ }) / sizeof(u32))

static u32 ext(u32 operation, const Type *t, const u32 *arguments, u32 count) {
    u32 operands[8];
    operands[0] = glsl_set, operands[1] = operation;
    for (u32 i = 0; i < count; i++) operands[2 + i] = arguments[i];
    return instruction(OpExtInst, plain(t), operands, 2 + count);
}

static u32 splat(u32 scalar_value, Base base, u32 rows) {   /* a vector with every component the scalar */
    u32 components[4] = { scalar_value, scalar_value, scalar_value, scalar_value };
    return instruction(OpCompositeConstruct, plain(numeric_type(base, rows, 1)), components, rows);
}

/* A value of a laid-out type rebuilt in another layout, member by member. */
static u32 relayout(u32 v, const Type *t, u32 from, u32 to) {
    if (t->kind != KIND_ARRAY && t->kind != KIND_STRUCT) return v;
    if (t->kind == KIND_ARRAY && !t->length) refuse(0, "a whole runtime-sized array cannot be copied");
    u32 count = t->kind == KIND_ARRAY ? t->length : t->field_count, parts[64];
    if (count > 64) refuse(0, "a struct or array too large to copy between layouts");
    for (u32 i = 0; i < count; i++) {
        const Type *member = t->kind == KIND_ARRAY ? t->element : t->fields[i].type;
        parts[i] = relayout(INSTRUCTION(OpCompositeExtract, type_id(member, from), v, i), member, from, to);
    }
    return instruction(OpCompositeConstruct, type_id(t, to), parts, count);
}

/* A pointer to what a variable, field or index chain names, with the layout of its storage. */
static int addressable(const Node *n) {
    if (n->kind == NODE_VARIABLE) return 1;
    if (n->kind == NODE_FIELD || n->kind == NODE_INDEX) return addressable(n->a);
    return 0;
}

/* Samplers and images pass to functions as pointers, as SPIR-V will not copy them. */
static int opaque(const Type *t) { return t->kind == KIND_SAMPLER || t->kind == KIND_IMAGE; }

static int is_global(const Symbol *s) {
    for (u32 i = 0; i < shader->global_count; i++)
        if (shader->globals[i] == s) return 1;
    return 0;
}

static u32 chain_root(const Node *n, u32 *storage, u32 *layout, u32 *indices, u32 *count) {
    if (n->kind != NODE_VARIABLE) {
        u32 root = chain_root(n->a, storage, layout, indices, count);
        if (*count == 16) refuse(n->line, "an access chain too long");
        indices[(*count)++] = n->kind == NODE_FIELD ? int_constant((i32)n->index) : value(n->b);
        return root;
    }
    Symbol *s = n->symbol;
    *layout = PLAIN;
    switch (s->storage) {
    case STORAGE_BLOCK_MEMBER:
        *storage = s->block->kind == BLOCK_UNIFORM ? StorageUniform : StorageBuffer;
        *layout = s->block->kind == BLOCK_UNIFORM ? STD140 : STD430;
        indices[(*count)++] = int_constant((i32)s->member);
        return s->block->id;
    case STORAGE_UNIFORM:
        *storage = StoragePushConstant;
        *layout = STD430;
        indices[(*count)++] = int_constant((i32)s->member);
        return push_variable;
    case STORAGE_BUILTIN:
        *storage = s->builtin == BUILTIN_POSITION || s->builtin == BUILTIN_POINT_SIZE || s->builtin == BUILTIN_FRAG_DEPTH ? StorageOutput : StorageInput;
        return builtin_ids[s->builtin];
    case STORAGE_INPUT: *storage = StorageInput; return s->id;
    case STORAGE_OUTPUT: *storage = StorageOutput; return s->id;
    case STORAGE_RESOURCE: *storage = StorageUniformConstant; return s->id;
    case STORAGE_SHARED: *storage = StorageWorkgroup; return s->id;
    case STORAGE_PRIVATE: *storage = StoragePrivate; return s->id;
    case STORAGE_CONSTANT: *storage = is_global(s) ? StoragePrivate : StorageFunction; return s->id;
    case STORAGE_PARAMETER: *storage = opaque(s->type) ? StorageUniformConstant : StorageFunction; return s->id;
    default: *storage = StorageFunction; return s->id;
    }
}

static u32 pointer(const Node *n, u32 *layout) {
    u32 indices[16], count = 0, storage;
    u32 root = chain_root(n, &storage, layout, indices, &count);
    if (!root) refuse(n->line, "a variable with no storage in SPIR-V");
    if (!count) return root;
    u32 operands[18];
    operands[0] = root;
    for (u32 i = 0; i < count; i++) operands[1 + i] = indices[i];
    return instruction(OpAccessChain, pointer_type(storage, type_id(n->type, *layout)), operands, 1 + count);
}

static u32 load(const Node *n) {
    u32 layout, p = pointer(n, &layout);
    u32 v = INSTRUCTION(OpLoad, type_id(n->type, layout), p);
    return layout == PLAIN ? v : relayout(v, n->type, layout, PLAIN);
}

/* Whether evaluating n could have an effect, or touch memory by a computed index: such sides of
   && || ?: are only evaluated when taken. */
static int simple(const Node *n) {
    if (!n) return 1;
    switch (n->kind) {
    case NODE_CALL: case NODE_ASSIGN: case NODE_PRE_INCREMENT: case NODE_PRE_DECREMENT:
    case NODE_POST_INCREMENT: case NODE_POST_DECREMENT: case NODE_COMMA:
        return 0;
    case NODE_INDEX:
        if (n->b->kind != NODE_CONSTANT) return 0;
        break;
    case NODE_BUILTIN_CALL:
        if (n->builtin >= BUILTIN_DFDX) return 0;   /* derivatives, textures, images, atomics, barriers */
        /* fall through */
    case NODE_CONSTRUCT:
        for (const Node *a = n->a; a; a = a->next)
            if (!simple(a)) return 0;
        return 1;
    default:
        break;
    }
    return simple(n->a) && simple(n->b) && simple(n->c);
}

static u32 compare_opcode(NodeKind kind, Base base) {
    static const u32 FLOAT[] = { OpFOrdLessThan, OpFOrdGreaterThan, OpFOrdLessThanEqual, OpFOrdGreaterThanEqual, OpFOrdEqual, OpFUnordNotEqual };
    static const u32 INT[] = { OpSLessThan, OpSGreaterThan, OpSLessThanEqual, OpSGreaterThanEqual, OpIEqual, OpINotEqual };
    static const u32 UINT[] = { OpULessThan, OpUGreaterThan, OpULessThanEqual, OpUGreaterThanEqual, OpIEqual, OpINotEqual };
    u32 i = kind - NODE_LESS;
    if (base == BASE_BOOL) return kind == NODE_EQUAL ? OpLogicalEqual : OpLogicalNotEqual;
    return base == BASE_FLOAT ? FLOAT[i] : base == BASE_INT ? INT[i] : UINT[i];
}

/* a op b for numbers, vectors and matrices, the types already unified by the front end. */
static u32 arithmetic(NodeKind kind, const Type *ta, u32 a, const Type *tb, u32 b, const Type *result, u32 line) {
    Base base = ta->base;
    u32 type = plain(result);
    int float_base = base == BASE_FLOAT, is_signed = base == BASE_INT;
    if (kind == NODE_MULTIPLY && ta->columns > 1 && tb->columns > 1) return INSTRUCTION(OpMatrixTimesMatrix, type, a, b);
    if (kind == NODE_MULTIPLY && ta->columns > 1 && tb->rows > 1) return INSTRUCTION(OpMatrixTimesVector, type, a, b);
    if (kind == NODE_MULTIPLY && ta->rows > 1 && ta->columns == 1 && tb->columns > 1) return INSTRUCTION(OpVectorTimesMatrix, type, a, b);
    if (kind == NODE_MULTIPLY && ta->columns > 1) return INSTRUCTION(OpMatrixTimesScalar, type, a, b);
    if (kind == NODE_MULTIPLY && tb->columns > 1) return INSTRUCTION(OpMatrixTimesScalar, type, b, a);
    if (ta->columns > 1 || tb->columns > 1) {   /* + - / on matrices: column by column */
        const Type *matrix = ta->columns > 1 ? ta : tb, *column = numeric_type(BASE_FLOAT, matrix->rows, 1);
        u32 columns[4];
        for (u32 c = 0; c < matrix->columns; c++) {
            u32 ca = ta->columns > 1 ? INSTRUCTION(OpCompositeExtract, plain(column), a, c) : splat(a, BASE_FLOAT, matrix->rows);
            u32 cb = tb->columns > 1 ? INSTRUCTION(OpCompositeExtract, plain(column), b, c) : splat(b, BASE_FLOAT, matrix->rows);
            columns[c] = arithmetic(kind, column, ca, column, cb, column, line);
        }
        return instruction(OpCompositeConstruct, type, columns, matrix->columns);
    }
    if (kind == NODE_MULTIPLY && float_base && ta->rows != tb->rows)
        return ta->rows > 1 ? INSTRUCTION(OpVectorTimesScalar, type, a, b) : INSTRUCTION(OpVectorTimesScalar, type, b, a);
    if (ta->rows == 1 && result->rows > 1) a = splat(a, ta->base, result->rows);
    if (tb->rows == 1 && result->rows > 1) b = splat(b, tb->base, result->rows);
    u32 opcode;
    switch (kind) {
    case NODE_ADD: opcode = float_base ? OpFAdd : OpIAdd; break;
    case NODE_SUBTRACT: opcode = float_base ? OpFSub : OpISub; break;
    case NODE_MULTIPLY: opcode = float_base ? OpFMul : OpIMul; break;
    case NODE_DIVIDE: opcode = float_base ? OpFDiv : is_signed ? OpSDiv : OpUDiv; break;
    case NODE_MODULO: opcode = is_signed ? OpSRem : OpUMod; break;
    case NODE_SHIFT_LEFT: opcode = OpShiftLeftLogical; break;
    case NODE_SHIFT_RIGHT: opcode = is_signed ? OpShiftRightArithmetic : OpShiftRightLogical; break;
    case NODE_BIT_AND: opcode = OpBitwiseAnd; break;
    case NODE_BIT_OR: opcode = OpBitwiseOr; break;
    case NODE_BIT_XOR: opcode = OpBitwiseXor; break;
    default: refuse(line, "unexpected operator");
    }
    return INSTRUCTION(opcode, type, a, b);
}

static u32 convert(u32 v, const Type *from, const Type *to) {
    if (from->base == to->base) return v;
    u32 type = plain(to), rows = from->rows;
    if (to->base == BASE_BOOL) {
        u32 zero = constant_bits(numeric_type(from->base, 1, 1), 0);
        if (rows > 1) zero = splat(zero, from->base, rows);
        return INSTRUCTION(from->base == BASE_FLOAT ? OpFUnordNotEqual : OpINotEqual, type, v, zero);
    }
    if (from->base == BASE_BOOL) {
        u32 one = one_of(to->base), zero = constant_bits(numeric_type(to->base, 1, 1), 0);
        if (rows > 1) one = splat(one, to->base, rows), zero = splat(zero, to->base, rows);
        return INSTRUCTION(OpSelect, type, v, one, zero);
    }
    if (to->base == BASE_FLOAT) return INSTRUCTION(from->base == BASE_INT ? OpConvertSToF : OpConvertUToF, type, v);
    if (from->base == BASE_FLOAT) return INSTRUCTION(to->base == BASE_INT ? OpConvertFToS : OpConvertFToU, type, v);
    return INSTRUCTION(OpBitcast, type, v);
}

static u32 construct(const Node *n) {
    const Type *t = n->type;
    u32 parts[64], count = 0;
    for (const Node *a = n->a; a; a = a->next) {
        if (count == 64) refuse(n->line, "a constructor with too many arguments");
        parts[count++] = value(a);
    }
    if (count == 1 && n->a->type == t) return parts[0];   /* the front end has already converted it */
    if (t->kind == KIND_NUMERIC && t->columns == 1 && count == 1 && n->a->type->rows == 1) return splat(parts[0], t->base, t->rows);
    if (t->kind == KIND_NUMERIC && t->columns > 1 && count == 1) {
        const Type *from = n->a->type, *column = numeric_type(BASE_FLOAT, t->rows, 1);
        u32 zero = constant_bits(numeric_type(BASE_FLOAT, 1, 1), 0), columns[4];
        for (u32 c = 0; c < t->columns; c++) {
            u32 components[4];
            u32 source = from->columns > 1 && c < from->columns ? INSTRUCTION(OpCompositeExtract, plain(numeric_type(BASE_FLOAT, from->rows, 1)), parts[0], c) : 0;
            for (u32 r = 0; r < t->rows; r++) {
                if (from->columns == 1) components[r] = r == c ? parts[0] : zero;   /* a scalar on the diagonal */
                else if (source && r < from->rows) components[r] = INSTRUCTION(OpCompositeExtract, plain(numeric_type(BASE_FLOAT, 1, 1)), source, r);
                else components[r] = r == c ? one_of(BASE_FLOAT) : zero;   /* a smaller matrix grown with the identity */
            }
            columns[c] = instruction(OpCompositeConstruct, plain(column), components, t->rows);
        }
        return instruction(OpCompositeConstruct, plain(t), columns, t->columns);
    }
    return instruction(OpCompositeConstruct, plain(t), parts, count);
}

/* A value through branches, for && || ?: whose sides must not both run. */
static u32 branched(const Node *condition, const Node *if_true, const Node *if_false, const Type *t, int and_or) {
    u32 c = value(condition), start = current_label, merge = id(), taken = id(), other = and_or ? merge : id();
    OP(code, OpSelectionMerge, merge, 0);
    if (and_or == 1) OP(code, OpBranchConditional, c, taken, merge);        /* &&: on only when true */
    else if (and_or == 2) OP(code, OpBranchConditional, c, merge, taken);   /* ||: on only when false */
    else OP(code, OpBranchConditional, c, taken, other);
    terminated = 1;
    label(taken);
    u32 first = value(if_true), first_end = current_label;
    branch(merge);
    u32 second = c, second_end = start;
    if (!and_or) {
        label(other);
        second = value(if_false), second_end = current_label;
        branch(merge);
    }
    label(merge);
    return INSTRUCTION(OpPhi, plain(t), first, first_end, second, second_end);
}

static u32 builtin_call(const Node *n);

static u32 call(const Node *n) {
    const Function *f = n->function;
    u32 operands[18], count = 0, temporaries[16];
    operands[count++] = f->id;
    const Node *a = n->a;
    for (u32 p = 0; p < f->parameter_count; p++, a = a->next) {
        const Symbol *parameter = f->parameters[p];
        if (opaque(parameter->type)) {
            u32 layout;
            operands[count++] = pointer(a, &layout);
            continue;
        }
        if (parameter->mode == PARAMETER_IN) {
            operands[count++] = value(a);
            continue;
        }
        temporaries[p] = local(parameter->type, 0);   /* out and inout pass a variable of their own, copied back after */
        if (parameter->mode == PARAMETER_INOUT) OP(code, OpStore, temporaries[p], value(a));
        operands[count++] = temporaries[p];
    }
    u32 result = instruction(OpFunctionCall, plain(f->return_type), operands, count);
    a = n->a;
    for (u32 p = 0; p < f->parameter_count; p++, a = a->next)
        if (f->parameters[p]->mode != PARAMETER_IN) store(a, INSTRUCTION(OpLoad, plain(f->parameters[p]->type), temporaries[p]));
    return result;
}

static u32 value(const Node *n) {
    const Type *t = n->type;
    switch (n->kind) {
    case NODE_CONSTANT: return constant_bits(t, n->value);
    case NODE_VARIABLE: return load(n);
    case NODE_FIELD:
        if (addressable(n)) return load(n);
        return INSTRUCTION(OpCompositeExtract, plain(t), value(n->a), n->index);
    case NODE_INDEX: {
        if (addressable(n)) return load(n);
        u32 base = value(n->a);
        if (n->b->kind == NODE_CONSTANT) return INSTRUCTION(OpCompositeExtract, plain(t), base, n->b->value);
        if (n->a->type->kind == KIND_NUMERIC && n->a->type->columns == 1) return INSTRUCTION(OpVectorExtractDynamic, plain(t), base, value(n->b));
        u32 temporary = local(n->a->type, 0);   /* an array or matrix value indexed at run time goes through memory */
        OP(code, OpStore, temporary, base);
        u32 element = INSTRUCTION(OpAccessChain, pointer_type(StorageFunction, plain(t)), temporary, value(n->b));
        return INSTRUCTION(OpLoad, plain(t), element);
    }
    case NODE_SWIZZLE: {
        u32 base = value(n->a);
        if (n->a->type->rows == 1) return n->count == 1 ? base : splat(base, t->base, n->count);
        if (n->count == 1) return INSTRUCTION(OpCompositeExtract, plain(t), base, n->swizzle[0]);
        u32 operands[6] = { base, base };
        for (u32 i = 0; i < n->count; i++) operands[2 + i] = n->swizzle[i];
        return instruction(OpVectorShuffle, plain(t), operands, 2 + n->count);
    }
    case NODE_CALL: return call(n);
    case NODE_BUILTIN_CALL: return builtin_call(n);
    case NODE_CONSTRUCT: return construct(n);
    case NODE_CONVERT: return convert(value(n->a), n->a->type, t);
    case NODE_NEGATE: return INSTRUCTION(t->base == BASE_FLOAT ? OpFNegate : OpSNegate, plain(t), value(n->a));
    case NODE_NOT: return INSTRUCTION(OpLogicalNot, plain(t), value(n->a));
    case NODE_BIT_NOT: return INSTRUCTION(OpNot, plain(t), value(n->a));
    case NODE_PRE_INCREMENT: case NODE_PRE_DECREMENT: case NODE_POST_INCREMENT: case NODE_POST_DECREMENT: {
        u32 before = value(n->a), one = one_of(t->base);
        if (t->rows > 1) one = splat(one, t->base, t->rows);
        int up = n->kind == NODE_PRE_INCREMENT || n->kind == NODE_POST_INCREMENT;
        u32 after = INSTRUCTION(t->base == BASE_FLOAT ? (up ? OpFAdd : OpFSub) : (up ? OpIAdd : OpISub), plain(t), before, one);
        store(n->a, after);
        return n->kind == NODE_PRE_INCREMENT || n->kind == NODE_PRE_DECREMENT ? after : before;
    }
    case NODE_LESS: case NODE_GREATER: case NODE_LESS_EQUAL: case NODE_GREATER_EQUAL: case NODE_EQUAL: case NODE_NOT_EQUAL: {
        const Type *operand = n->a->type;
        u32 a = value(n->a), b = value(n->b);
        if (operand->kind != KIND_NUMERIC || operand->columns > 1) refuse(n->line, "comparing structs, arrays or matrices is not supported");
        if (operand->rows == 1) return INSTRUCTION(compare_opcode(n->kind, operand->base), plain(t), a, b);
        u32 each = INSTRUCTION(compare_opcode(n->kind, operand->base), plain(numeric_type(BASE_BOOL, operand->rows, 1)), a, b);
        return INSTRUCTION(n->kind == NODE_EQUAL ? OpAll : OpAny, plain(t), each);   /* vectors equal when every component is */
    }
    case NODE_LOGICAL_AND: case NODE_LOGICAL_OR:
        if (simple(n->b)) return INSTRUCTION(n->kind == NODE_LOGICAL_AND ? OpLogicalAnd : OpLogicalOr, plain(t), value(n->a), value(n->b));
        return branched(n->a, n->b, 0, t, n->kind == NODE_LOGICAL_AND ? 1 : 2);
    case NODE_SELECT:
        if (simple(n->b) && simple(n->c) && t->kind == KIND_NUMERIC && t->columns == 1) {
            u32 c = value(n->a), b = value(n->b), d = value(n->c);
            if (t->rows > 1) c = splat(c, BASE_BOOL, t->rows);
            return INSTRUCTION(OpSelect, plain(t), c, b, d);
        }
        return branched(n->a, n->b, n->c, t, 0);
    case NODE_ASSIGN: {
        u32 v = value(n->b);
        if (n->operation != NODE_ASSIGN) v = arithmetic(n->operation, n->a->type, value(n->a), n->b->type, v, t, n->line);
        store(n->a, v);
        return v;
    }
    case NODE_COMMA:
        value(n->a);
        return value(n->b);
    default:
        return arithmetic(n->kind, n->a->type, value(n->a), n->b->type, value(n->b), t, n->line);
    }
}

static void store(const Node *target, u32 v) {
    if (target->kind == NODE_SWIZZLE) {
        u32 layout, p = pointer(target->a, &layout);
        /* load the whole vector, put the new components in place, store it back */
        const Type *vector = target->a->type;
        u32 old = INSTRUCTION(OpLoad, plain(vector), p), operands[6], scalar_vector = v;
        if (target->count == 1) scalar_vector = splat(v, vector->base, vector->rows);
        operands[0] = old, operands[1] = scalar_vector;
        for (u32 i = 0; i < vector->rows; i++) operands[2 + i] = i;
        for (u32 i = 0; i < target->count; i++) operands[2 + target->swizzle[i]] = vector->rows + (target->count == 1 ? 0 : i);
        OP(code, OpStore, p, instruction(OpVectorShuffle, plain(vector), operands, 2 + vector->rows));
        return;
    }
    u32 layout, p = pointer(target, &layout);
    OP(code, OpStore, p, layout == PLAIN ? v : relayout(v, target->type, PLAIN, layout));
}

/* ---------------------------------------------------------------- builtin functions */

static u32 builtin_call(const Node *n) {
    const Type *t = n->type;
    u32 args[4] = { 0 }, count = 0;
    const Node *argument_nodes[4] = { 0 };
    for (const Node *a = n->a; a; a = a->next) {
        argument_nodes[count] = a;
        if (n->builtin == BUILTIN_ATOMIC_ADD && count == 0) args[count++] = 0;   /* a pointer, taken below */
        else args[count++] = value(a);
    }
    switch (n->builtin) {   /* scalars given for vector parameters fill the vector */
    case BUILTIN_MOD: case BUILTIN_MIN: case BUILTIN_MAX: case BUILTIN_CLAMP: case BUILTIN_STEP: case BUILTIN_SMOOTHSTEP: case BUILTIN_MIX:
        if (t->rows > 1)
            for (u32 i = 0; i < count; i++)
                if (argument_nodes[i]->type->rows == 1) args[i] = splat(args[i], argument_nodes[i]->type->base, t->rows);
        break;
    default:
        break;
    }
    Base base = count ? argument_nodes[0]->type->base : BASE_FLOAT;
    int fragment = shader->stage == STAGE_FRAGMENT;
    u32 zero = constant_bits(numeric_type(BASE_FLOAT, 1, 1), 0);
    switch (n->builtin) {
    case BUILTIN_ABS: return ext(base == BASE_FLOAT ? GlslFAbs : GlslSAbs, t, args, 1);
    case BUILTIN_SIGN: return ext(GlslFSign, t, args, 1);
    case BUILTIN_FLOOR: return ext(GlslFloor, t, args, 1);
    case BUILTIN_CEIL: return ext(GlslCeil, t, args, 1);
    case BUILTIN_FRACT: return ext(GlslFract, t, args, 1);
    case BUILTIN_MOD: return INSTRUCTION(OpFMod, plain(t), args[0], args[1]);
    case BUILTIN_MIN: return ext(base == BASE_FLOAT ? GlslFMin : base == BASE_INT ? GlslSMin : GlslUMin, t, args, 2);
    case BUILTIN_MAX: return ext(base == BASE_FLOAT ? GlslFMax : base == BASE_INT ? GlslSMax : GlslUMax, t, args, 2);
    case BUILTIN_CLAMP: return ext(base == BASE_FLOAT ? GlslFClamp : base == BASE_INT ? GlslSClamp : GlslUClamp, t, args, 3);
    case BUILTIN_MIX:
        if (argument_nodes[2]->type->base == BASE_BOOL) return INSTRUCTION(OpSelect, plain(t), args[2], args[1], args[0]);
        return ext(GlslFMix, t, args, 3);
    case BUILTIN_STEP: return ext(GlslStep, t, args, 2);
    case BUILTIN_SMOOTHSTEP: return ext(GlslSmoothStep, t, args, 3);
    case BUILTIN_SQRT: return ext(GlslSqrt, t, args, 1);
    case BUILTIN_INVERSE_SQRT: return ext(GlslInverseSqrt, t, args, 1);
    case BUILTIN_POW: return ext(GlslPow, t, args, 2);
    case BUILTIN_EXP: return ext(GlslExp, t, args, 1);
    case BUILTIN_EXP2: return ext(GlslExp2, t, args, 1);
    case BUILTIN_LOG: return ext(GlslLog, t, args, 1);
    case BUILTIN_LOG2: return ext(GlslLog2, t, args, 1);
    case BUILTIN_SIN: return ext(GlslSin, t, args, 1);
    case BUILTIN_COS: return ext(GlslCos, t, args, 1);
    case BUILTIN_TAN: return ext(GlslTan, t, args, 1);
    case BUILTIN_ASIN: return ext(GlslAsin, t, args, 1);
    case BUILTIN_ACOS: return ext(GlslAcos, t, args, 1);
    case BUILTIN_ATAN: return count == 2 ? ext(GlslAtan2, t, args, 2) : ext(GlslAtan, t, args, 1);
    case BUILTIN_LENGTH: return ext(GlslLength, t, args, 1);
    case BUILTIN_DISTANCE: return ext(GlslDistance, t, args, 2);
    case BUILTIN_DOT:
        if (argument_nodes[0]->type->rows == 1) return INSTRUCTION(OpFMul, plain(t), args[0], args[1]);
        return INSTRUCTION(OpDot, plain(t), args[0], args[1]);
    case BUILTIN_CROSS: return ext(GlslCross, t, args, 2);
    case BUILTIN_NORMALIZE: return ext(GlslNormalize, t, args, 1);
    case BUILTIN_REFLECT: return ext(GlslReflect, t, args, 2);
    case BUILTIN_REFRACT: return ext(GlslRefract, t, args, 3);
    case BUILTIN_ANY: return INSTRUCTION(OpAny, plain(t), args[0]);
    case BUILTIN_ALL: return INSTRUCTION(OpAll, plain(t), args[0]);
    case BUILTIN_LESS_THAN: return INSTRUCTION(compare_opcode(NODE_LESS, base), plain(t), args[0], args[1]);
    case BUILTIN_LESS_THAN_EQUAL: return INSTRUCTION(compare_opcode(NODE_LESS_EQUAL, base), plain(t), args[0], args[1]);
    case BUILTIN_GREATER_THAN: return INSTRUCTION(compare_opcode(NODE_GREATER, base), plain(t), args[0], args[1]);
    case BUILTIN_GREATER_THAN_EQUAL: return INSTRUCTION(compare_opcode(NODE_GREATER_EQUAL, base), plain(t), args[0], args[1]);
    case BUILTIN_FLOAT_BITS_TO_UINT: case BUILTIN_UINT_BITS_TO_FLOAT: return INSTRUCTION(OpBitcast, plain(t), args[0]);
    case BUILTIN_BITFIELD_REVERSE: return INSTRUCTION(OpBitReverse, plain(t), args[0]);
    case BUILTIN_DFDX: return INSTRUCTION(OpDPdx, plain(t), args[0]);
    case BUILTIN_DFDY: return INSTRUCTION(OpDPdy, plain(t), args[0]);
    case BUILTIN_FWIDTH: return INSTRUCTION(OpFwidth, plain(t), args[0]);
    case BUILTIN_TEXTURE: {
        /* ImplicitLod exists only in fragment shaders; elsewhere GLSL's texture() reads the base level */
        SamplerKind kind = argument_nodes[0]->type->sampler;
        if (kind == SAMPLER_2D_SHADOW || kind == SAMPLER_CUBE_ARRAY_SHADOW) {
            u32 reference = kind == SAMPLER_2D_SHADOW ? INSTRUCTION(OpCompositeExtract, plain(t), args[1], 2) : args[2];
            if (fragment) return INSTRUCTION(OpImageSampleDrefImplicitLod, plain(t), args[0], args[1], reference);
            return INSTRUCTION(OpImageSampleDrefExplicitLod, plain(t), args[0], args[1], reference, 0x2, zero);
        }
        if (!fragment) return INSTRUCTION(OpImageSampleExplicitLod, plain(t), args[0], args[1], 0x2, zero);
        if (count == 3) return INSTRUCTION(OpImageSampleImplicitLod, plain(t), args[0], args[1], 0x1, args[2]);
        return INSTRUCTION(OpImageSampleImplicitLod, plain(t), args[0], args[1]);
    }
    case BUILTIN_TEXTURE_LOD: return INSTRUCTION(OpImageSampleExplicitLod, plain(t), args[0], args[1], 0x2, args[2]);
    case BUILTIN_TEXEL_FETCH: case BUILTIN_TEXTURE_SIZE: {
        /* the image inside the sampled image: its type is the operand of the OpTypeSampledImage */
        u32 sampled = plain(argument_nodes[0]->type), image_type = 0;
        for (u32 w = 0; w < types.count; w += types.words[w] >> 16)
            if ((types.words[w] & 0xFFFF) == OpTypeSampledImage && types.words[w + 1] == sampled) image_type = types.words[w + 2];
        u32 image = INSTRUCTION(OpImage, image_type, args[0]);
        if (n->builtin == BUILTIN_TEXEL_FETCH) return INSTRUCTION(OpImageFetch, plain(t), image, args[1], 0x2, args[2]);
        need(CapabilityImageQuery);
        return INSTRUCTION(OpImageQuerySizeLod, plain(t), image, args[1]);
    }
    case BUILTIN_TEXTURE_QUERY_LOD:
        need(CapabilityImageQuery);
        return INSTRUCTION(OpImageQueryLod, plain(t), args[0], args[1]);
    case BUILTIN_IMAGE_LOAD: return INSTRUCTION(OpImageRead, plain(t), args[0], args[1]);
    case BUILTIN_IMAGE_STORE: OP(code, OpImageWrite, args[0], args[1], args[2]); return 0;
    case BUILTIN_IMAGE_SIZE:
        need(CapabilityImageQuery);
        return INSTRUCTION(OpImageQuerySize, plain(t), args[0]);
    case BUILTIN_ATOMIC_ADD: {
        u32 layout, p = pointer(argument_nodes[0], &layout);
        const Node *root = argument_nodes[0];
        while (root->kind != NODE_VARIABLE) root = root->a;
        u32 scope = uint_constant(root->symbol->storage == STORAGE_SHARED ? 2 /* Workgroup */ : 1 /* Device */);
        return INSTRUCTION(OpAtomicIAdd, plain(t), p, scope, uint_constant(0), args[1]);
    }
    case BUILTIN_BARRIER:   /* Workgroup execution and memory scope; AcquireRelease | WorkgroupMemory */
        OP(code, OpControlBarrier, uint_constant(2), uint_constant(2), uint_constant(0x108));
        return 0;
    default:
        refuse(n->line, "a builtin function SPIR-V does not cover yet");
    }
}

/* ---------------------------------------------------------------- statements */

static void statement(const Node *n);

static void statements(const Node *n) {   /* a block's statements, or a single statement */
    for (const Node *s = n && n->kind == NODE_BLOCK ? n->a : n; s; s = s->next) statement(s);
}

static void loop(const Node *before, const Node *condition, const Node *step, const Node *loop_body, int test_first) {
    if (before) statements(before);
    u32 head = id(), check = id(), inside = id(), next = id(), merge = id();
    branch(head);
    label(head);
    OP(code, OpLoopMerge, merge, next, 0);
    branch(test_first ? check : inside);
    if (loop_count == 32) refuse(loop_body ? loop_body->line : 0, "loops nested too deeply");
    loops[loop_count].merge = merge, loops[loop_count++].next = next;
    if (test_first) {
        label(check);
        if (condition) {
            OP(code, OpBranchConditional, value(condition), inside, merge);
            terminated = 1;
        } else {
            branch(inside);
        }
    }
    label(inside);
    statements(loop_body);
    branch(next);
    loop_count--;
    label(next);
    if (step) value(step);
    if (!test_first) {
        OP(code, OpBranchConditional, value(condition), head, merge);
        terminated = 1;
    } else {
        branch(head);
    }
    label(merge);
}

static void statement(const Node *n) {
    live();
    switch (n->kind) {
    case NODE_BLOCK: statements(n); break;
    case NODE_DECLARE: {
        Symbol *s = n->symbol;
        s->id = local(s->type, s->name);
        if (s->initializer) OP(code, OpStore, s->id, value(s->initializer));
        break;
    }
    case NODE_EXPRESSION: value(n->a); break;
    case NODE_IF: {
        u32 c = value(n->a), then = id(), otherwise = id(), merge = id();
        OP(code, OpSelectionMerge, merge, 0);
        OP(code, OpBranchConditional, c, then, n->c ? otherwise : merge);
        terminated = 1;
        label(then);
        statements(n->b);
        branch(merge);
        if (n->c) {
            label(otherwise);
            statements(n->c);
            branch(merge);
        }
        label(merge);
        break;
    }
    case NODE_FOR: loop(n->a, n->b, n->c, n->d, 1); break;
    case NODE_WHILE: loop(0, n->a, 0, n->b, 1); break;
    case NODE_DO: loop(0, n->b, 0, n->a, 0); break;
    case NODE_BREAK: branch(loops[loop_count - 1].merge); break;
    case NODE_CONTINUE: branch(loops[loop_count - 1].next); break;
    case NODE_RETURN:
        if (in_main) depth_to_vulkan();
        if (n->a) OP(code, OpReturnValue, value(n->a));
        else OP(code, OpReturn);
        terminated = 1;
        break;
    case NODE_DISCARD:
        OP(code, OpKill);
        terminated = 1;
        break;
    default:
        refuse(n->line, "unexpected statement");
    }
}

/* ---------------------------------------------------------------- functions */

/* OpenGL clips depth to -w..w and Vulkan to 0..w: a vertex stage leaving main moves z there, so
   the depth buffer holds the same values as on OpenGL and the shaders that read it need no change. */
static void depth_to_vulkan(void) {
    u32 position = builtin_ids[BUILTIN_POSITION];
    if (shader->stage != STAGE_VERTEX || !position) return;
    const Type *scalar = numeric_type(BASE_FLOAT, 1, 1), *vector = numeric_type(BASE_FLOAT, 4, 1);
    u32 p = INSTRUCTION(OpLoad, plain(vector), position);
    u32 z = INSTRUCTION(OpCompositeExtract, plain(scalar), p, 2), w = INSTRUCTION(OpCompositeExtract, plain(scalar), p, 3);
    u32 depth = INSTRUCTION(OpFMul, plain(scalar), INSTRUCTION(OpFAdd, plain(scalar), z, w), constant_bits(scalar, 0x3F000000u /* 0.5 */));
    OP(code, OpStore, position, INSTRUCTION(OpCompositeInsert, plain(vector), depth, p, 2));
}

static void function_body(const Function *f) {
    variables.count = body.count = 0;
    code = &body;
    u32 parameter_types[16], parameter_ids[16];
    for (u32 p = 0; p < f->parameter_count; p++) {
        const Symbol *s = f->parameters[p];
        parameter_types[p] = opaque(s->type) ? pointer_type(StorageUniformConstant, plain(s->type))
                           : s->mode == PARAMETER_IN ? plain(s->type) : pointer_type(StorageFunction, plain(s->type));
    }
    u32 type = function_type(plain(f->return_type), parameter_types, f->parameter_count);
    OP(&functions, OpFunction, plain(f->return_type), f->id, 0, type);
    name(f->id, f->name);
    for (u32 p = 0; p < f->parameter_count; p++) {
        parameter_ids[p] = id();
        OP(&functions, OpFunctionParameter, parameter_types[p], parameter_ids[p]);
    }
    label(id());
    for (u32 p = 0; p < f->parameter_count; p++) {   /* in parameters are copied into variables, as GLSL lets a function write them */
        Symbol *s = f->parameters[p];
        if (s->mode == PARAMETER_IN && !opaque(s->type)) {
            s->id = local(s->type, s->name);
            OP(code, OpStore, s->id, parameter_ids[p]);
        } else {
            s->id = parameter_ids[p];
        }
    }
    if (f == shader->main)   /* globals with initial values get them before anything reads them */
        for (u32 i = 0; i < shader->global_count; i++) {
            const Symbol *s = shader->globals[i];
            if (s->used && s->initializer && (s->storage == STORAGE_CONSTANT || s->storage == STORAGE_PRIVATE))
                OP(code, OpStore, s->id, value(s->initializer));
        }
    in_main = f == shader->main;
    statements(f->body);
    if (!terminated) {
        if (in_main) depth_to_vulkan();
        if (f->return_type->kind == KIND_VOID) OP(code, OpReturn);
        else OP(code, OpUnreachable);
    }
    /* the first block's label, then every OpVariable, then the rest of the body */
    word(&functions, body.words[0]);
    word(&functions, body.words[1]);
    for (u32 w = 0; w < variables.count; w++) word(&functions, variables.words[w]);
    for (u32 w = 2; w < body.count; w++) word(&functions, body.words[w]);
    OP(&functions, OpFunctionEnd);
}

/* ---------------------------------------------------------------- the module */

#define SECTION_ROOM (1u << 18)

int shader_spirv(const Shader *compiled, Spirv *out, char *error, u32 error_size) {
    static u32 *memory, *module;
    Section *sections[] = { &capabilities, &header, &names, &decorations, &types, &functions, &variables, &body };
    if (!memory) {
        memory = allocate_memory((u64)SECTION_ROOM * 4 * 8);
        module = allocate_memory((u64)SECTION_ROOM * 4 * 8);
        for (u32 s = 0; s < 8; s++) sections[s]->words = memory + (u64)SECTION_ROOM * s, sections[s]->room = SECTION_ROOM;
    }
    for (u32 s = 0; s < 8; s++) sections[s]->count = 0;
    error_text = error, error_room = error_size;
    *error = 0;
    if (__builtin_setjmp(unwind)) return 0;
    shader = compiled;
    next_id = 1, used_capabilities = 0, type_id_count = pointer_id_count = constant_id_count = 0;
    interface_count = 0, push_variable = 0, loop_count = 0;
    for (u32 b = 0; b < BUILTIN_VARIABLE_COUNT; b++) builtin_ids[b] = 0;
    code = &body;

    need(CapabilityShader);
    glsl_set = id();
    u32 import[8];
    import[0] = glsl_set;
    emit(&header, OpExtInstImport, import, 1 + string_words("GLSL.std.450", import + 1));
    interface_variables(out);
    for (u32 f = 0; f < shader->function_count; f++)
        if (shader->functions[f]->used) shader->functions[f]->id = id();
    for (u32 f = 0; f < shader->function_count; f++)
        if (shader->functions[f]->used) function_body(shader->functions[f]);

    /* the entry point names every input and output it uses */
    u32 model = shader->stage == STAGE_VERTEX ? 0 : shader->stage == STAGE_FRAGMENT ? 4 : 5, entry[80], count = 0;
    Section top = { module, 0, SECTION_ROOM * 8 };
    word(&top, 0x07230203), word(&top, 0x00010300), word(&top, 0), word(&top, 0), word(&top, 0);   /* magic, 1.3, generator, bound, schema */
    for (u32 w = 0; w < capabilities.count; w++) word(&top, capabilities.words[w]);
    for (u32 w = 0; w < header.count; w++) word(&top, header.words[w]);
    OP(&top, OpMemoryModel, 0 /* Logical */, 1 /* GLSL450 */);
    entry[count++] = model, entry[count++] = shader->main->id;
    count += string_words("main", entry + count);
    for (u32 i = 0; i < interface_count; i++) entry[count++] = interface_ids[i];
    emit(&top, OpEntryPoint, entry, count);
    if (shader->stage == STAGE_FRAGMENT) OP(&top, OpExecutionMode, shader->main->id, 7 /* OriginUpperLeft */);
    if (shader->stage == STAGE_FRAGMENT && shader->builtins[BUILTIN_FRAG_DEPTH] && shader->builtins[BUILTIN_FRAG_DEPTH]->used)
        OP(&top, OpExecutionMode, shader->main->id, 12 /* DepthReplacing */);
    if (shader->stage == STAGE_COMPUTE)
        OP(&top, OpExecutionMode, shader->main->id, 17 /* LocalSize */, shader->local_size[0], shader->local_size[1], shader->local_size[2]);
    Section *rest[] = { &names, &decorations, &types, &functions };
    for (u32 s = 0; s < 4; s++)
        for (u32 w = 0; w < rest[s]->count; w++) word(&top, rest[s]->words[w]);
    module[3] = next_id;
    out->words = module;
    out->word_count = top.count;
    return 1;
}
