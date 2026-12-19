/* Vulkan backend. No SDK headers and no shader compiler: the API types below are
   declared by hand, and both shaders are emitted as SPIR-V words in this file.
   The only outside symbol is vkGetInstanceProcAddr, the entry point of the
   system's Vulkan driver loader. It renders off-screen and reads the frame back,
   so every backend presents through the same hand-written Wayland path. */

#include "engine.h"

typedef void *Handle;   /* dispatchable: instance, physical device, device, queue, command buffer */
typedef u64 Object;     /* non-dispatchable: everything else */

typedef struct { u32 type; const void *next; const char *app_name; u32 app_version; const char *engine_name; u32 engine_version; u32 api_version; } ApplicationInfo;
typedef struct { u32 type; const void *next; u32 flags; const ApplicationInfo *application; u32 layer_count; const char *const *layers; u32 extension_count; const char *const *extensions; } InstanceCreateInfo;
typedef struct { u32 type; const void *next; u32 flags; const char *id_name; i32 id_number; const char *message; } DebugCallbackData;
typedef u32 (*DebugCallback)(u32 severity, u32 types, const DebugCallbackData *data, void *user);
typedef struct { u32 type; const void *next; u32 flags; u32 severities, message_types; DebugCallback callback; void *user; } DebugMessengerCreateInfo;
typedef struct { u32 flags, count, timestamp_bits, granularity[3]; } QueueFamilyProperties;
typedef struct { u32 type_count; struct { u32 flags, heap; } types[32]; u32 heap_count; struct { u64 size; u32 flags; } heaps[16]; } MemoryProperties;
typedef struct { u32 type; const void *next; u32 flags, family, count; const float *priorities; } QueueCreateInfo;
typedef struct { u32 type; const void *next; u32 flags, queue_info_count; const QueueCreateInfo *queue_infos; u32 layer_count; const char *const *layers; u32 extension_count; const char *const *extensions; const void *features; } DeviceCreateInfo;
typedef struct { u32 type; const void *next; u32 flags, image_type, format, width, height, depth, mip_levels, array_layers, samples, tiling, usage, sharing, family_count; const u32 *families; u32 initial_layout; } ImageCreateInfo;
typedef struct { u64 size, alignment; u32 type_bits; } MemoryRequirements;
typedef struct { u32 type; const void *next; u64 size; u32 type_index; } MemoryAllocateInfo;
typedef struct { u32 type; const void *next; u32 flags; Object image; u32 view_type, format, swizzle[4], aspect, base_level, level_count, base_layer, layer_count; } ImageViewCreateInfo;
typedef struct { u32 type; const void *next; u32 flags; u64 size; u32 usage, sharing, family_count; const u32 *families; } BufferCreateInfo;
typedef struct { u32 flags, format, samples, load, store, stencil_load, stencil_store, initial_layout, final_layout; } AttachmentDescription;
typedef struct { u32 attachment, layout; } AttachmentReference;
typedef struct { u32 flags, bind_point, input_count; const AttachmentReference *inputs; u32 color_count; const AttachmentReference *colors, *resolves, *depth; u32 preserve_count; const u32 *preserves; } SubpassDescription;
typedef struct { u32 src_subpass, dst_subpass, src_stages, dst_stages, src_access, dst_access, flags; } SubpassDependency;
typedef struct { u32 type; const void *next; u32 flags, attachment_count; const AttachmentDescription *attachments; u32 subpass_count; const SubpassDescription *subpasses; u32 dependency_count; const SubpassDependency *dependencies; } RenderPassCreateInfo;
typedef struct { u32 type; const void *next; u32 flags; Object render_pass; u32 attachment_count; const Object *attachments; u32 width, height, layers; } FramebufferCreateInfo;
typedef struct { u32 type; const void *next; u32 flags; u64 size; const u32 *code; } ShaderModuleCreateInfo;
typedef struct { u32 binding, descriptor_type, count, stages; const Object *samplers; } DescriptorBinding;
typedef struct { u32 type; const void *next; u32 flags, binding_count; const DescriptorBinding *bindings; } DescriptorSetLayoutCreateInfo;
typedef struct { u32 stages, offset, size; } PushConstantRange;
typedef struct { u32 type; const void *next; u32 flags, set_layout_count; const Object *set_layouts; u32 range_count; const PushConstantRange *ranges; } PipelineLayoutCreateInfo;
typedef struct { u32 descriptor_type, count; } PoolSize;
typedef struct { u32 type; const void *next; u32 flags, max_sets, size_count; const PoolSize *sizes; } DescriptorPoolCreateInfo;
typedef struct { u32 type; const void *next; Object pool; u32 count; const Object *set_layouts; } DescriptorSetAllocateInfo;
typedef struct { Object buffer; u64 offset, range; } DescriptorBufferInfo;
typedef struct { u32 type; const void *next; Object set; u32 binding, element, count, descriptor_type; const void *images; const DescriptorBufferInfo *buffers; const Object *texel_views; } WriteDescriptorSet;
typedef struct { u32 type; const void *next; u32 flags, stage; Object module; const char *entry; const void *specialization; } ShaderStageCreateInfo;
typedef struct { u32 binding, stride, rate; } VertexBinding;
typedef struct { u32 location, binding, format, offset; } VertexAttribute;
typedef struct { u32 type; const void *next; u32 flags, binding_count; const VertexBinding *bindings; u32 attribute_count; const VertexAttribute *attributes; } VertexInputState;
typedef struct { u32 type; const void *next; u32 flags, topology, restart; } InputAssemblyState;
typedef struct { float x, y, width, height, min_depth, max_depth; } Viewport;
typedef struct { i32 x, y; u32 width, height; } Rect;
typedef struct { u32 type; const void *next; u32 flags, viewport_count; const Viewport *viewports; u32 scissor_count; const Rect *scissors; } ViewportState;
typedef struct { u32 type; const void *next; u32 flags, depth_clamp, discard, polygon_mode, cull_mode, front_face, depth_bias; float bias_constant, bias_clamp, bias_slope, line_width; } RasterizationState;
typedef struct { u32 type; const void *next; u32 flags, samples, sample_shading; float min_sample_shading; const u32 *sample_mask; u32 alpha_to_coverage, alpha_to_one; } MultisampleState;
typedef struct { u32 fail, pass, depth_fail, compare, compare_mask, write_mask, reference; } StencilState;
typedef struct { u32 type; const void *next; u32 flags, depth_test, depth_write, depth_compare, bounds_test, stencil_test; StencilState front, back; float min_bounds, max_bounds; } DepthStencilState;
typedef struct { u32 blend, src_color, dst_color, color_op, src_alpha, dst_alpha, alpha_op, write_mask; } BlendAttachment;
typedef struct { u32 type; const void *next; u32 flags, logic_enable, logic_op, attachment_count; const BlendAttachment *attachments; float constants[4]; } ColorBlendState;
typedef struct { u32 type; const void *next; u32 flags, stage_count; const ShaderStageCreateInfo *stages; const VertexInputState *vertex_input; const InputAssemblyState *input_assembly; const void *tessellation; const ViewportState *viewport; const RasterizationState *rasterization; const MultisampleState *multisample; const DepthStencilState *depth_stencil; const ColorBlendState *color_blend; const void *dynamic; Object layout, render_pass; u32 subpass; Object base; i32 base_index; } GraphicsPipelineCreateInfo;
typedef struct { u32 type; const void *next; u32 flags, family; } CommandPoolCreateInfo;
typedef struct { u32 type; const void *next; Object pool; u32 level, count; } CommandBufferAllocateInfo;
typedef struct { u32 type; const void *next; u32 flags; const void *inheritance; } CommandBufferBeginInfo;
typedef union { float color[4]; struct { float depth; u32 stencil; } depth_stencil; } ClearValue;
typedef struct { u32 type; const void *next; Object render_pass, framebuffer; Rect area; u32 clear_count; const ClearValue *clears; } RenderPassBeginInfo;
typedef struct { u64 buffer_offset; u32 row_length, image_height, aspect, mip_level, base_layer, layer_count; i32 x, y, z; u32 width, height, depth; } BufferImageCopy;
typedef struct { u32 type; const void *next; u32 src_access, dst_access, src_family, dst_family; Object buffer; u64 offset, size; } BufferMemoryBarrier;
typedef struct { u32 type; const void *next; u32 flags; } FenceCreateInfo;
typedef struct { u32 type; const void *next; u32 wait_count; const Object *waits; const u32 *wait_stages; u32 command_buffer_count; const Handle *command_buffers; u32 signal_count; const Object *signals; } SubmitInfo;

#define VULKAN_FUNCTIONS(X) \
    X(void, DestroyInstance, (Handle, const void *)) \
    X(i32, CreateDebugUtilsMessengerEXT, (Handle, const DebugMessengerCreateInfo *, const void *, Object *)) \
    X(void, DestroyDebugUtilsMessengerEXT, (Handle, Object, const void *)) \
    X(i32, EnumeratePhysicalDevices, (Handle, u32 *, Handle *)) \
    X(void, GetPhysicalDeviceProperties, (Handle, void *)) \
    X(void, GetPhysicalDeviceQueueFamilyProperties, (Handle, u32 *, QueueFamilyProperties *)) \
    X(void, GetPhysicalDeviceMemoryProperties, (Handle, MemoryProperties *)) \
    X(i32, CreateDevice, (Handle, const DeviceCreateInfo *, const void *, Handle *)) \
    X(void, DestroyDevice, (Handle, const void *)) \
    X(void, GetDeviceQueue, (Handle, u32, u32, Handle *)) \
    X(i32, DeviceWaitIdle, (Handle)) \
    X(i32, CreateImage, (Handle, const ImageCreateInfo *, const void *, Object *)) \
    X(void, DestroyImage, (Handle, Object, const void *)) \
    X(void, GetImageMemoryRequirements, (Handle, Object, MemoryRequirements *)) \
    X(i32, BindImageMemory, (Handle, Object, Object, u64)) \
    X(i32, CreateImageView, (Handle, const ImageViewCreateInfo *, const void *, Object *)) \
    X(void, DestroyImageView, (Handle, Object, const void *)) \
    X(i32, CreateBuffer, (Handle, const BufferCreateInfo *, const void *, Object *)) \
    X(void, DestroyBuffer, (Handle, Object, const void *)) \
    X(void, GetBufferMemoryRequirements, (Handle, Object, MemoryRequirements *)) \
    X(i32, BindBufferMemory, (Handle, Object, Object, u64)) \
    X(i32, AllocateMemory, (Handle, const MemoryAllocateInfo *, const void *, Object *)) \
    X(void, FreeMemory, (Handle, Object, const void *)) \
    X(i32, MapMemory, (Handle, Object, u64, u64, u32, void **)) \
    X(i32, CreateRenderPass, (Handle, const RenderPassCreateInfo *, const void *, Object *)) \
    X(void, DestroyRenderPass, (Handle, Object, const void *)) \
    X(i32, CreateFramebuffer, (Handle, const FramebufferCreateInfo *, const void *, Object *)) \
    X(void, DestroyFramebuffer, (Handle, Object, const void *)) \
    X(i32, CreateShaderModule, (Handle, const ShaderModuleCreateInfo *, const void *, Object *)) \
    X(void, DestroyShaderModule, (Handle, Object, const void *)) \
    X(i32, CreateDescriptorSetLayout, (Handle, const DescriptorSetLayoutCreateInfo *, const void *, Object *)) \
    X(void, DestroyDescriptorSetLayout, (Handle, Object, const void *)) \
    X(i32, CreatePipelineLayout, (Handle, const PipelineLayoutCreateInfo *, const void *, Object *)) \
    X(void, DestroyPipelineLayout, (Handle, Object, const void *)) \
    X(i32, CreateDescriptorPool, (Handle, const DescriptorPoolCreateInfo *, const void *, Object *)) \
    X(void, DestroyDescriptorPool, (Handle, Object, const void *)) \
    X(i32, AllocateDescriptorSets, (Handle, const DescriptorSetAllocateInfo *, Object *)) \
    X(void, UpdateDescriptorSets, (Handle, u32, const WriteDescriptorSet *, u32, const void *)) \
    X(i32, CreateGraphicsPipelines, (Handle, Object, u32, const GraphicsPipelineCreateInfo *, const void *, Object *)) \
    X(void, DestroyPipeline, (Handle, Object, const void *)) \
    X(i32, CreateCommandPool, (Handle, const CommandPoolCreateInfo *, const void *, Object *)) \
    X(void, DestroyCommandPool, (Handle, Object, const void *)) \
    X(i32, AllocateCommandBuffers, (Handle, const CommandBufferAllocateInfo *, Handle *)) \
    X(i32, CreateFence, (Handle, const FenceCreateInfo *, const void *, Object *)) \
    X(void, DestroyFence, (Handle, Object, const void *)) \
    X(i32, WaitForFences, (Handle, u32, const Object *, u32, u64)) \
    X(i32, ResetFences, (Handle, u32, const Object *)) \
    X(i32, QueueSubmit, (Handle, u32, const SubmitInfo *, Object)) \
    X(i32, BeginCommandBuffer, (Handle, const CommandBufferBeginInfo *)) \
    X(i32, EndCommandBuffer, (Handle)) \
    X(void, CmdBeginRenderPass, (Handle, const RenderPassBeginInfo *, u32)) \
    X(void, CmdEndRenderPass, (Handle)) \
    X(void, CmdBindPipeline, (Handle, u32, Object)) \
    X(void, CmdBindDescriptorSets, (Handle, u32, Object, u32, u32, const Object *, u32, const u32 *)) \
    X(void, CmdBindVertexBuffers, (Handle, u32, u32, const Object *, const u64 *)) \
    X(void, CmdPushConstants, (Handle, Object, u32, u32, u32, const void *)) \
    X(void, CmdDraw, (Handle, u32, u32, u32, u32)) \
    X(void, CmdCopyImageToBuffer, (Handle, Object, u32, Object, u32, const BufferImageCopy *)) \
    X(void, CmdPipelineBarrier, (Handle, u32, u32, u32, u32, const void *, u32, const BufferMemoryBarrier *, u32, const void *))

#define DECLARE_FUNCTION(result, name, parameters) result (*name) parameters;
static struct { VULKAN_FUNCTIONS(DECLARE_FUNCTION) } vk;

extern void (*vkGetInstanceProcAddr(Handle instance, const char *name))(void);

enum {   /* the API constants we use */
    FORMAT_B8G8R8A8_UNORM = 44, FORMAT_R32G32_UINT = 101, FORMAT_R32G32B32_SFLOAT = 106, FORMAT_D32_SFLOAT = 126,
    LAYOUT_UNDEFINED = 0, LAYOUT_COLOR_ATTACHMENT = 2, LAYOUT_DEPTH_ATTACHMENT = 3, LAYOUT_TRANSFER_SOURCE = 6,
    STAGE_COLOR_OUTPUT = 0x400, STAGE_EARLY_TESTS = 0x100, STAGE_LATE_TESTS = 0x200, STAGE_TRANSFER = 0x1000, STAGE_HOST = 0x4000,
    ACCESS_COLOR_WRITE = 0x100, ACCESS_DEPTH_WRITE = 0x400, ACCESS_TRANSFER_READ = 0x800, ACCESS_TRANSFER_WRITE = 0x1000, ACCESS_HOST_READ = 0x2000,
    SHADER_VERTEX = 1, SHADER_FRAGMENT = 0x10, DESCRIPTOR_STORAGE_BUFFER = 7,
    MEMORY_DEVICE_LOCAL = 1, MEMORY_HOST_VISIBLE = 2, MEMORY_HOST_COHERENT = 4, MEMORY_HOST_CACHED = 8,
    SEVERITY_WARNING = 0x100, SEVERITY_ERROR = 0x1000
};

/* ======================================================================
   SPIR-V by hand. Each instruction is (word count << 16 | opcode), then operands.
   ====================================================================== */

static u32 spirv[1024];
static u32 spirv_words;

static void emit(u32 opcode, const u32 *operands, u32 count) {
    spirv[spirv_words++] = (count + 1) << 16 | opcode;
    for (u32 i = 0; i < count; i++) spirv[spirv_words++] = operands[i];
}

#define OP(opcode, ...) emit(opcode, (const u32[]){ __VA_ARGS__ }, sizeof((const u32[]){ __VA_ARGS__ }) / sizeof(u32))

static u32 pack_string(const char *text, u32 *out) {   /* nul-terminated, padded to whole words */
    u32 words = (u32)(text_length(text) + 4) / 4;
    for (u32 i = 0; i < words; i++) out[i] = 0;
    for (u32 i = 0; text[i]; i++) out[i / 4] |= (u32)(u8)text[i] << (8 * (i % 4));
    return words;
}

static void begin_module(u32 id_bound) {
    spirv_words = 0;
    spirv[spirv_words++] = 0x07230203;   /* magic */
    spirv[spirv_words++] = 0x00010000;   /* version 1.0 */
    spirv[spirv_words++] = 0;            /* generator */
    spirv[spirv_words++] = id_bound;
    spirv[spirv_words++] = 0;            /* schema */
    OP(17, 1);       /* OpCapability Shader */
}

static void entry_point(u32 model, u32 function, const u32 *interfaces, u32 interface_count) {
    u32 operands[16], count = 0;
    operands[count++] = model;
    operands[count++] = function;
    count += pack_string("main", operands + count);
    for (u32 i = 0; i < interface_count; i++) operands[count++] = interfaces[i];
    emit(15, operands, count);   /* OpEntryPoint */
}

static u32 float_bits(float value) {
    union { float f; u32 u; } bits = { value };
    return bits.u;
}

enum {
    OpExtInstImport = 11, OpExtInst = 12, OpMemoryModel = 14, OpExecutionMode = 16, OpTypeVoid = 19, OpTypeBool = 20,
    OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeMatrix = 24, OpTypeRuntimeArray = 29, OpTypeStruct = 30,
    OpTypePointer = 32, OpTypeFunction = 33, OpConstant = 43, OpConstantComposite = 44, OpFunction = 54,
    OpFunctionEnd = 56, OpVariable = 59, OpLoad = 61, OpStore = 62, OpAccessChain = 65, OpDecorate = 71,
    OpMemberDecorate = 72, OpCompositeConstruct = 80, OpCompositeExtract = 81, OpConvertFToS = 110,
    OpConvertUToF = 112, OpBitcast = 124, OpIAdd = 128, OpFAdd = 129, OpFSub = 131, OpIMul = 132, OpFMul = 133,
    OpFDiv = 136, OpVectorTimesScalar = 142, OpMatrixTimesVector = 145, OpSelect = 169, OpIEqual = 170,
    OpShiftRightLogical = 194, OpBitwiseAnd = 199, OpLabel = 248, OpReturn = 253
};
enum { DecorationBlock = 2, DecorationBufferBlock = 3, DecorationColMajor = 5, DecorationArrayStride = 6,
       DecorationMatrixStride = 7, DecorationBuiltIn = 11, DecorationFlat = 14, DecorationNonWritable = 24,
       DecorationLocation = 30, DecorationBinding = 33, DecorationDescriptorSet = 34, DecorationOffset = 35 };
enum { StorageInput = 1, StorageUniform = 2, StorageOutput = 3, StoragePushConstant = 9 };
enum { GlslFloor = 8, GlslFClamp = 43 };

/* Vertex shader:  gl_Position = transform * vec4(position, 1); pass the rest through. */
static void build_vertex_shader(void) {
    enum {
        VOID = 1, FUNCTION_TYPE, FLOAT, VEC3, VEC4, UINT, UVEC2, MAT4, BLOCK, BLOCK_POINTER, MAT4_POINTER, INT, INT_0,
        FLOAT_1, INPUT_VEC3, INPUT_UVEC2, OUTPUT_VEC3, OUTPUT_UVEC2, OUTPUT_VEC4,
        CONSTANTS, POSITION_IN, SURFACE_IN, KIND_IN, SURFACE_OUT, KIND_OUT, POSITION_OUT,
        MAIN, ENTRY, POSITION3, POSITION4, MATRIX_POINTER, MATRIX, CLIP, SURFACE, KIND, BOUND
    };
    begin_module(BOUND);
    OP(OpMemoryModel, 0, 1);   /* Logical, GLSL450 */
    entry_point(0 /* Vertex */, MAIN, (const u32[]){ POSITION_IN, SURFACE_IN, KIND_IN, SURFACE_OUT, KIND_OUT, POSITION_OUT }, 6);

    OP(OpDecorate, BLOCK, DecorationBlock);
    OP(OpMemberDecorate, BLOCK, 0, DecorationOffset, 0);
    OP(OpMemberDecorate, BLOCK, 0, DecorationColMajor);
    OP(OpMemberDecorate, BLOCK, 0, DecorationMatrixStride, 16);
    OP(OpDecorate, POSITION_IN, DecorationLocation, 0);
    OP(OpDecorate, SURFACE_IN, DecorationLocation, 1);
    OP(OpDecorate, KIND_IN, DecorationLocation, 2);
    OP(OpDecorate, SURFACE_OUT, DecorationLocation, 0);
    OP(OpDecorate, KIND_OUT, DecorationLocation, 1);
    OP(OpDecorate, KIND_OUT, DecorationFlat);
    OP(OpDecorate, POSITION_OUT, DecorationBuiltIn, 0 /* Position */);

    OP(OpTypeVoid, VOID);
    OP(OpTypeFunction, FUNCTION_TYPE, VOID);
    OP(OpTypeFloat, FLOAT, 32);
    OP(OpTypeVector, VEC3, FLOAT, 3);
    OP(OpTypeVector, VEC4, FLOAT, 4);
    OP(OpTypeInt, UINT, 32, 0);
    OP(OpTypeVector, UVEC2, UINT, 2);
    OP(OpTypeMatrix, MAT4, VEC4, 4);
    OP(OpTypeStruct, BLOCK, MAT4);
    OP(OpTypePointer, BLOCK_POINTER, StoragePushConstant, BLOCK);
    OP(OpTypePointer, MAT4_POINTER, StoragePushConstant, MAT4);
    OP(OpTypeInt, INT, 32, 1);
    OP(OpConstant, INT, INT_0, 0);
    OP(OpConstant, FLOAT, FLOAT_1, float_bits(1.0f));
    OP(OpTypePointer, INPUT_VEC3, StorageInput, VEC3);
    OP(OpTypePointer, INPUT_UVEC2, StorageInput, UVEC2);
    OP(OpTypePointer, OUTPUT_VEC3, StorageOutput, VEC3);
    OP(OpTypePointer, OUTPUT_UVEC2, StorageOutput, UVEC2);
    OP(OpTypePointer, OUTPUT_VEC4, StorageOutput, VEC4);
    OP(OpVariable, BLOCK_POINTER, CONSTANTS, StoragePushConstant);
    OP(OpVariable, INPUT_VEC3, POSITION_IN, StorageInput);
    OP(OpVariable, INPUT_VEC3, SURFACE_IN, StorageInput);
    OP(OpVariable, INPUT_UVEC2, KIND_IN, StorageInput);
    OP(OpVariable, OUTPUT_VEC3, SURFACE_OUT, StorageOutput);
    OP(OpVariable, OUTPUT_UVEC2, KIND_OUT, StorageOutput);
    OP(OpVariable, OUTPUT_VEC4, POSITION_OUT, StorageOutput);

    OP(OpFunction, VOID, MAIN, 0, FUNCTION_TYPE);
    OP(OpLabel, ENTRY);
    OP(OpLoad, VEC3, POSITION3, POSITION_IN);
    OP(OpCompositeConstruct, VEC4, POSITION4, POSITION3, FLOAT_1);
    OP(OpAccessChain, MAT4_POINTER, MATRIX_POINTER, CONSTANTS, INT_0);
    OP(OpLoad, MAT4, MATRIX, MATRIX_POINTER);
    OP(OpMatrixTimesVector, VEC4, CLIP, MATRIX, POSITION4);
    OP(OpStore, POSITION_OUT, CLIP);
    OP(OpLoad, VEC3, SURFACE, SURFACE_IN);
    OP(OpStore, SURFACE_OUT, SURFACE);
    OP(OpLoad, UVEC2, KIND, KIND_IN);
    OP(OpStore, KIND_OUT, KIND);
    emit(OpReturn, 0, 0);
    emit(OpFunctionEnd, 0, 0);
}

/* Fragment shader, the same arithmetic as the software rasterizer's shade():
     z = 1 / gl_FragCoord.w;  fog = clamp((z - FOG_START) / (FOG_END - FOG_START), 0, 1)
     texel = texels[(kind & 3) * 4096 + (int(v * 64) & 63) * 64 + (int(u * 64) & 63)]
     lit = floor(clamp(rgb(texel) * ((1 - fog) * light) + HORIZON * fog, 0, 255))
     colour = (kind == SOLID ? rgb(flat colour) : lit) / 255 */
static void build_fragment_shader(void) {
    enum {
        GLSL = 1, VOID, FUNCTION_TYPE, FLOAT, VEC3, VEC4, UINT, UVEC2, INT, BOOL, BVEC3,
        RUNTIME_ARRAY, TEXELS_BLOCK, TEXELS_POINTER, UINT_POINTER,
        INPUT_VEC4, INPUT_VEC3, INPUT_UVEC2, OUTPUT_VEC4,
        INT_0, INT_63, UINT_3, UINT_4, UINT_8, UINT_16, UINT_64, UINT_255, UINT_4096,
        FLOAT_0, FLOAT_1, FLOAT_64, FLOAT_255, FLOAT_INVERSE_255, FLOAT_FOG_START, FLOAT_FOG_SCALE,
        FLOAT_HORIZON_R, FLOAT_HORIZON_G, FLOAT_HORIZON_B, HORIZON, VEC3_0, VEC3_255,
        TEXELS, FRAG_COORD, SURFACE_IN, KIND_IN, COLOR_OUT, MAIN, ENTRY,
        COORD, W, Z, Z_OFFSET, FOG_UNCLAMPED, FOG, SURFACE, U, V, LIGHT, U_SCALED, V_SCALED, U_INT, V_INT,
        TU, TV, TU_UINT, TV_UINT, KIND_COLOR, KIND, COLOR, LAYER, LAYER_START, ROW_START, ROW_INDEX, INDEX,
        TEXEL_POINTER, TEXEL, TEXEL_R_SHIFTED, TEXEL_R, TEXEL_G_SHIFTED, TEXEL_G, TEXEL_B, TEXEL_RF, TEXEL_GF, TEXEL_BF,
        TEXEL_RGB, UNFOGGED, KEEP, LIT, HAZE, SUM, CLAMPED, FLOORED,
        COLOR_R_SHIFTED, COLOR_R, COLOR_G_SHIFTED, COLOR_G, COLOR_B, COLOR_RF, COLOR_GF, COLOR_BF, COLOR_RGB,
        IS_SOLID, IS_SOLID3, CHOSEN, SCALED, RESULT, BOUND
    };
    begin_module(BOUND);
    u32 import[5];
    import[0] = GLSL;
    emit(OpExtInstImport, import, 1 + pack_string("GLSL.std.450", import + 1));
    OP(OpMemoryModel, 0, 1);
    entry_point(4 /* Fragment */, MAIN, (const u32[]){ FRAG_COORD, SURFACE_IN, KIND_IN, COLOR_OUT }, 4);
    OP(OpExecutionMode, MAIN, 7 /* OriginUpperLeft */);

    OP(OpDecorate, RUNTIME_ARRAY, DecorationArrayStride, 4);
    OP(OpDecorate, TEXELS_BLOCK, DecorationBufferBlock);
    OP(OpMemberDecorate, TEXELS_BLOCK, 0, DecorationOffset, 0);
    OP(OpMemberDecorate, TEXELS_BLOCK, 0, DecorationNonWritable);
    OP(OpDecorate, TEXELS, DecorationDescriptorSet, 0);
    OP(OpDecorate, TEXELS, DecorationBinding, 0);
    OP(OpDecorate, FRAG_COORD, DecorationBuiltIn, 15 /* FragCoord */);
    OP(OpDecorate, SURFACE_IN, DecorationLocation, 0);
    OP(OpDecorate, KIND_IN, DecorationLocation, 1);
    OP(OpDecorate, KIND_IN, DecorationFlat);
    OP(OpDecorate, COLOR_OUT, DecorationLocation, 0);

    OP(OpTypeVoid, VOID);
    OP(OpTypeFunction, FUNCTION_TYPE, VOID);
    OP(OpTypeFloat, FLOAT, 32);
    OP(OpTypeVector, VEC3, FLOAT, 3);
    OP(OpTypeVector, VEC4, FLOAT, 4);
    OP(OpTypeInt, UINT, 32, 0);
    OP(OpTypeVector, UVEC2, UINT, 2);
    OP(OpTypeInt, INT, 32, 1);
    OP(OpTypeBool, BOOL);
    OP(OpTypeVector, BVEC3, BOOL, 3);
    OP(OpTypeRuntimeArray, RUNTIME_ARRAY, UINT);
    OP(OpTypeStruct, TEXELS_BLOCK, RUNTIME_ARRAY);
    OP(OpTypePointer, TEXELS_POINTER, StorageUniform, TEXELS_BLOCK);
    OP(OpTypePointer, UINT_POINTER, StorageUniform, UINT);
    OP(OpTypePointer, INPUT_VEC4, StorageInput, VEC4);
    OP(OpTypePointer, INPUT_VEC3, StorageInput, VEC3);
    OP(OpTypePointer, INPUT_UVEC2, StorageInput, UVEC2);
    OP(OpTypePointer, OUTPUT_VEC4, StorageOutput, VEC4);
    OP(OpConstant, INT, INT_0, 0);
    OP(OpConstant, INT, INT_63, TEXTURE_SIZE - 1);
    OP(OpConstant, UINT, UINT_3, TEXTURE_COUNT - 1);
    OP(OpConstant, UINT, UINT_4, KIND_SOLID);
    OP(OpConstant, UINT, UINT_8, 8);
    OP(OpConstant, UINT, UINT_16, 16);
    OP(OpConstant, UINT, UINT_64, TEXTURE_SIZE);
    OP(OpConstant, UINT, UINT_255, 255);
    OP(OpConstant, UINT, UINT_4096, TEXTURE_TEXELS);
    OP(OpConstant, FLOAT, FLOAT_0, float_bits(0.0f));
    OP(OpConstant, FLOAT, FLOAT_1, float_bits(1.0f));
    OP(OpConstant, FLOAT, FLOAT_64, float_bits((float)TEXTURE_SIZE));
    OP(OpConstant, FLOAT, FLOAT_255, float_bits(255.0f));
    OP(OpConstant, FLOAT, FLOAT_INVERSE_255, float_bits(1.0f / 255.0f));
    OP(OpConstant, FLOAT, FLOAT_FOG_START, float_bits(FOG_START));
    OP(OpConstant, FLOAT, FLOAT_FOG_SCALE, float_bits(1.0f / (FOG_END - FOG_START)));
    static const float horizon[3] = { HORIZON_RGB };
    OP(OpConstant, FLOAT, FLOAT_HORIZON_R, float_bits(horizon[0]));
    OP(OpConstant, FLOAT, FLOAT_HORIZON_G, float_bits(horizon[1]));
    OP(OpConstant, FLOAT, FLOAT_HORIZON_B, float_bits(horizon[2]));
    OP(OpConstantComposite, VEC3, HORIZON, FLOAT_HORIZON_R, FLOAT_HORIZON_G, FLOAT_HORIZON_B);
    OP(OpConstantComposite, VEC3, VEC3_0, FLOAT_0, FLOAT_0, FLOAT_0);
    OP(OpConstantComposite, VEC3, VEC3_255, FLOAT_255, FLOAT_255, FLOAT_255);
    OP(OpVariable, TEXELS_POINTER, TEXELS, StorageUniform);
    OP(OpVariable, INPUT_VEC4, FRAG_COORD, StorageInput);
    OP(OpVariable, INPUT_VEC3, SURFACE_IN, StorageInput);
    OP(OpVariable, INPUT_UVEC2, KIND_IN, StorageInput);
    OP(OpVariable, OUTPUT_VEC4, COLOR_OUT, StorageOutput);

    OP(OpFunction, VOID, MAIN, 0, FUNCTION_TYPE);
    OP(OpLabel, ENTRY);
    OP(OpLoad, VEC4, COORD, FRAG_COORD);
    OP(OpCompositeExtract, FLOAT, W, COORD, 3);
    OP(OpFDiv, FLOAT, Z, FLOAT_1, W);
    OP(OpFSub, FLOAT, Z_OFFSET, Z, FLOAT_FOG_START);
    OP(OpFMul, FLOAT, FOG_UNCLAMPED, Z_OFFSET, FLOAT_FOG_SCALE);
    OP(OpExtInst, FLOAT, FOG, GLSL, GlslFClamp, FOG_UNCLAMPED, FLOAT_0, FLOAT_1);

    OP(OpLoad, VEC3, SURFACE, SURFACE_IN);
    OP(OpCompositeExtract, FLOAT, U, SURFACE, 0);
    OP(OpCompositeExtract, FLOAT, V, SURFACE, 1);
    OP(OpCompositeExtract, FLOAT, LIGHT, SURFACE, 2);
    OP(OpFMul, FLOAT, U_SCALED, U, FLOAT_64);
    OP(OpFMul, FLOAT, V_SCALED, V, FLOAT_64);
    OP(OpConvertFToS, INT, U_INT, U_SCALED);
    OP(OpConvertFToS, INT, V_INT, V_SCALED);
    OP(OpBitwiseAnd, INT, TU, U_INT, INT_63);
    OP(OpBitwiseAnd, INT, TV, V_INT, INT_63);
    OP(OpBitcast, UINT, TU_UINT, TU);
    OP(OpBitcast, UINT, TV_UINT, TV);

    OP(OpLoad, UVEC2, KIND_COLOR, KIND_IN);
    OP(OpCompositeExtract, UINT, KIND, KIND_COLOR, 0);
    OP(OpCompositeExtract, UINT, COLOR, KIND_COLOR, 1);
    OP(OpBitwiseAnd, UINT, LAYER, KIND, UINT_3);
    OP(OpIMul, UINT, LAYER_START, LAYER, UINT_4096);
    OP(OpIMul, UINT, ROW_START, TV_UINT, UINT_64);
    OP(OpIAdd, UINT, ROW_INDEX, LAYER_START, ROW_START);
    OP(OpIAdd, UINT, INDEX, ROW_INDEX, TU_UINT);
    OP(OpAccessChain, UINT_POINTER, TEXEL_POINTER, TEXELS, INT_0, INDEX);
    OP(OpLoad, UINT, TEXEL, TEXEL_POINTER);

    OP(OpShiftRightLogical, UINT, TEXEL_R_SHIFTED, TEXEL, UINT_16);
    OP(OpBitwiseAnd, UINT, TEXEL_R, TEXEL_R_SHIFTED, UINT_255);
    OP(OpShiftRightLogical, UINT, TEXEL_G_SHIFTED, TEXEL, UINT_8);
    OP(OpBitwiseAnd, UINT, TEXEL_G, TEXEL_G_SHIFTED, UINT_255);
    OP(OpBitwiseAnd, UINT, TEXEL_B, TEXEL, UINT_255);
    OP(OpConvertUToF, FLOAT, TEXEL_RF, TEXEL_R);
    OP(OpConvertUToF, FLOAT, TEXEL_GF, TEXEL_G);
    OP(OpConvertUToF, FLOAT, TEXEL_BF, TEXEL_B);
    OP(OpCompositeConstruct, VEC3, TEXEL_RGB, TEXEL_RF, TEXEL_GF, TEXEL_BF);

    OP(OpFSub, FLOAT, UNFOGGED, FLOAT_1, FOG);
    OP(OpFMul, FLOAT, KEEP, UNFOGGED, LIGHT);
    OP(OpVectorTimesScalar, VEC3, LIT, TEXEL_RGB, KEEP);
    OP(OpVectorTimesScalar, VEC3, HAZE, HORIZON, FOG);
    OP(OpFAdd, VEC3, SUM, LIT, HAZE);
    OP(OpExtInst, VEC3, CLAMPED, GLSL, GlslFClamp, SUM, VEC3_0, VEC3_255);
    OP(OpExtInst, VEC3, FLOORED, GLSL, GlslFloor, CLAMPED);

    OP(OpShiftRightLogical, UINT, COLOR_R_SHIFTED, COLOR, UINT_16);
    OP(OpBitwiseAnd, UINT, COLOR_R, COLOR_R_SHIFTED, UINT_255);
    OP(OpShiftRightLogical, UINT, COLOR_G_SHIFTED, COLOR, UINT_8);
    OP(OpBitwiseAnd, UINT, COLOR_G, COLOR_G_SHIFTED, UINT_255);
    OP(OpBitwiseAnd, UINT, COLOR_B, COLOR, UINT_255);
    OP(OpConvertUToF, FLOAT, COLOR_RF, COLOR_R);
    OP(OpConvertUToF, FLOAT, COLOR_GF, COLOR_G);
    OP(OpConvertUToF, FLOAT, COLOR_BF, COLOR_B);
    OP(OpCompositeConstruct, VEC3, COLOR_RGB, COLOR_RF, COLOR_GF, COLOR_BF);

    OP(OpIEqual, BOOL, IS_SOLID, KIND, UINT_4);
    OP(OpCompositeConstruct, BVEC3, IS_SOLID3, IS_SOLID, IS_SOLID, IS_SOLID);
    OP(OpSelect, VEC3, CHOSEN, IS_SOLID3, COLOR_RGB, FLOORED);
    OP(OpVectorTimesScalar, VEC3, SCALED, CHOSEN, FLOAT_INVERSE_255);
    OP(OpCompositeConstruct, VEC4, RESULT, SCALED, FLOAT_1);
    OP(OpStore, COLOR_OUT, RESULT);
    emit(OpReturn, 0, 0);
    emit(OpFunctionEnd, 0, 0);
}

/* ======================================================================
   Device and resources
   ====================================================================== */

static struct {
    Handle instance, physical_device, device, queue, command_buffer;
    Object messenger, render_pass, framebuffer, pipeline_layout, pipeline, set_layout, descriptor_pool, descriptor_set;
    Object command_pool, fence, shaders[2];
    Object color_image, color_memory, color_view, depth_image, depth_memory, depth_view;
    Object vertex_buffer, vertex_memory, texel_buffer, texel_memory, readback_buffer, readback_memory;
    void *vertices, *readback;
    MemoryProperties memory;
    u32 family, messages;
} gpu;

static void check(i32 result, const char *what) {
    if (result == 0) return;
    print("Vulkan error ");
    print_number((u64)-result);
    print(" from ");
    fail(what);
}

static u32 report_message(u32 severity, u32 types, const DebugCallbackData *data, void *user) {
    (void)types, (void)user;
    gpu.messages++;
    print(severity >= SEVERITY_ERROR ? "[vulkan validation error] " : "[vulkan validation warning] ");
    print(data->message);
    print("\n");
    return 0;
}

static u32 memory_type(u32 allowed, u32 wanted, u32 preferred) {
    for (int pass = 0; pass < 2; pass++)   /* first with the preferred flags, then without */
        for (u32 i = 0; i < gpu.memory.type_count; i++) {
            u32 needed = pass ? wanted : wanted | preferred;
            if ((allowed >> i & 1) && (gpu.memory.types[i].flags & needed) == needed) return i;
        }
    fail("no suitable GPU memory type");
}

static Object allocate(MemoryRequirements needs, u32 wanted, u32 preferred) {
    MemoryAllocateInfo info = { 5, 0, needs.size, memory_type(needs.type_bits, wanted, preferred) };
    Object memory;
    check(vk.AllocateMemory(gpu.device, &info, 0, &memory), "vkAllocateMemory");
    return memory;
}

static void create_buffer(u64 size, u32 usage, u32 preferred, Object *buffer, Object *memory, void **mapped) {
    BufferCreateInfo info = { 12, 0, 0, size, usage, 0, 0, 0 };
    check(vk.CreateBuffer(gpu.device, &info, 0, buffer), "vkCreateBuffer");
    MemoryRequirements needs;
    vk.GetBufferMemoryRequirements(gpu.device, *buffer, &needs);
    *memory = allocate(needs, MEMORY_HOST_VISIBLE | MEMORY_HOST_COHERENT, preferred);
    check(vk.BindBufferMemory(gpu.device, *buffer, *memory, 0), "vkBindBufferMemory");
    check(vk.MapMemory(gpu.device, *memory, 0, size, 0, mapped), "vkMapMemory");
}

static void create_image(u32 format, u32 usage, u32 aspect, Object *image, Object *memory, Object *view) {
    ImageCreateInfo info = { 14, 0, 0, 1 /* 2D */, format, RENDER_W, RENDER_H, 1, 1, 1, 1 /* 1 sample */,
                             0 /* optimal tiling */, usage, 0, 0, 0, LAYOUT_UNDEFINED };
    check(vk.CreateImage(gpu.device, &info, 0, image), "vkCreateImage");
    MemoryRequirements needs;
    vk.GetImageMemoryRequirements(gpu.device, *image, &needs);
    *memory = allocate(needs, MEMORY_DEVICE_LOCAL, 0);
    check(vk.BindImageMemory(gpu.device, *image, *memory, 0), "vkBindImageMemory");
    ImageViewCreateInfo view_info = { 15, 0, 0, *image, 1 /* 2D */, format, { 0, 0, 0, 0 }, aspect, 0, 1, 0, 1 };
    check(vk.CreateImageView(gpu.device, &view_info, 0, view), "vkCreateImageView");
}

static Object create_shader(void) {
    ShaderModuleCreateInfo info = { 16, 0, 0, spirv_words * 4, spirv };
    Object module;
    check(vk.CreateShaderModule(gpu.device, &info, 0, &module), "vkCreateShaderModule");
    return module;
}

static int create_instance(int validate) {
    ApplicationInfo application = { 0, 0, "Scratch Engine", 1, "Scratch Engine", 1, 1u << 22 | 1u << 12 /* 1.1 */ };
    DebugMessengerCreateInfo messenger = { 1000128004, 0, 0, SEVERITY_WARNING | SEVERITY_ERROR, 1 | 2 | 4, report_message, 0 };
    const char *layer = "VK_LAYER_KHRONOS_validation", *extension = "VK_EXT_debug_utils";
    InstanceCreateInfo info = { 1, validate ? &messenger : 0, 0, &application,
                                (u32)validate, &layer, (u32)validate, &extension };
    i32 (*create)(const InstanceCreateInfo *, const void *, Handle *) =
        (i32 (*)(const InstanceCreateInfo *, const void *, Handle *))vkGetInstanceProcAddr(0, "vkCreateInstance");
    i32 result = create(&info, 0, &gpu.instance);
    if (result == -6 || result == -7) {
        print("Vulkan: validation layer is not installed\n");
        return 0;
    }
    if (result != 0) {
        print("Vulkan: no driver available\n");
        return 0;
    }

#define LOAD_FUNCTION(result, name, parameters) \
    vk.name = (result (*) parameters)vkGetInstanceProcAddr(gpu.instance, "vk" #name);
    VULKAN_FUNCTIONS(LOAD_FUNCTION)
    if (validate) check(vk.CreateDebugUtilsMessengerEXT(gpu.instance, &messenger, 0, &gpu.messenger), "vkCreateDebugUtilsMessengerEXT");
    return 1;
}

static int pick_device(void) {
    Handle devices[8];
    u32 count = 8;
    vk.EnumeratePhysicalDevices(gpu.instance, &count, devices);
    for (u32 d = 0; d < count; d++) {
        QueueFamilyProperties families[16];
        u32 family_count = 16;
        vk.GetPhysicalDeviceQueueFamilyProperties(devices[d], &family_count, families);
        for (u32 f = 0; f < family_count; f++) {
            if (!(families[f].flags & 1 /* graphics */)) continue;
            gpu.physical_device = devices[d];
            gpu.family = f;
            u64 properties[128];
            vk.GetPhysicalDeviceProperties(devices[d], properties);
            print("Vulkan device: ");
            print((const char *)properties + 20);
            print("\n");
            return 1;
        }
    }
    print("Vulkan: no GPU with graphics support\n");
    return 0;
}

static void create_pipeline(void) {
    build_vertex_shader();
    gpu.shaders[0] = create_shader();
    build_fragment_shader();
    gpu.shaders[1] = create_shader();

    DescriptorBinding binding = { 0, DESCRIPTOR_STORAGE_BUFFER, 1, SHADER_FRAGMENT, 0 };
    DescriptorSetLayoutCreateInfo set_info = { 32, 0, 0, 1, &binding };
    check(vk.CreateDescriptorSetLayout(gpu.device, &set_info, 0, &gpu.set_layout), "vkCreateDescriptorSetLayout");
    PushConstantRange range = { SHADER_VERTEX, 0, 64 };
    PipelineLayoutCreateInfo layout_info = { 30, 0, 0, 1, &gpu.set_layout, 1, &range };
    check(vk.CreatePipelineLayout(gpu.device, &layout_info, 0, &gpu.pipeline_layout), "vkCreatePipelineLayout");

    ShaderStageCreateInfo stages[2] = { { 18, 0, 0, SHADER_VERTEX, gpu.shaders[0], "main", 0 },
                                        { 18, 0, 0, SHADER_FRAGMENT, gpu.shaders[1], "main", 0 } };
    VertexBinding vertex_binding = { 0, sizeof(Vertex), 0 };
    VertexAttribute attributes[3] = { { 0, 0, FORMAT_R32G32B32_SFLOAT, 0 },    /* x, y, z */
                                      { 1, 0, FORMAT_R32G32B32_SFLOAT, 12 },   /* u, v, light */
                                      { 2, 0, FORMAT_R32G32_UINT, 24 } };      /* kind, colour */
    VertexInputState vertex_input = { 19, 0, 0, 1, &vertex_binding, 3, attributes };
    InputAssemblyState assembly = { 20, 0, 0, 3 /* triangle list */, 0 };
    Viewport viewport = { 0, 0, RENDER_W, RENDER_H, 0, 1 };
    Rect scissor = { 0, 0, RENDER_W, RENDER_H };
    ViewportState viewport_state = { 22, 0, 0, 1, &viewport, 1, &scissor };
    RasterizationState raster = { 23, 0, 0, 0, 0, 0 /* fill */, 2 /* cull back */, 0 /* counter-clockwise front */, 0, 0, 0, 0, 1 };
    MultisampleState multisample = { 24, 0, 0, 1, 0, 0, 0, 0, 0 };
    DepthStencilState depth = { 25, 0, 0, 1, 1, 3 /* less or equal */, 0, 0, { 0 }, { 0 }, 0, 1 };
    BlendAttachment blend = { 0, 0, 0, 0, 0, 0, 0, 0xF };
    ColorBlendState color_blend = { 26, 0, 0, 0, 0, 1, &blend, { 0, 0, 0, 0 } };
    GraphicsPipelineCreateInfo info = { 28, 0, 0, 2, stages, &vertex_input, &assembly, 0, &viewport_state, &raster,
                                        &multisample, &depth, &color_blend, 0, gpu.pipeline_layout, gpu.render_pass, 0, 0, -1 };
    check(vk.CreateGraphicsPipelines(gpu.device, 0, 1, &info, 0, &gpu.pipeline), "vkCreateGraphicsPipelines");
}

static void create_render_pass(void) {
    AttachmentDescription attachments[2] = {
        { 0, FORMAT_B8G8R8A8_UNORM, 1, 1 /* clear */, 0 /* store */, 2, 1, LAYOUT_UNDEFINED, LAYOUT_TRANSFER_SOURCE },
        { 0, FORMAT_D32_SFLOAT, 1, 1 /* clear */, 1 /* don't store */, 2, 1, LAYOUT_UNDEFINED, LAYOUT_DEPTH_ATTACHMENT } };
    AttachmentReference color = { 0, LAYOUT_COLOR_ATTACHMENT }, depth = { 1, LAYOUT_DEPTH_ATTACHMENT };
    SubpassDescription subpass = { 0, 0, 0, 0, 1, &color, 0, &depth, 0, 0 };
    SubpassDependency dependencies[2] = {
        { ~0u, 0, STAGE_TRANSFER | STAGE_LATE_TESTS, STAGE_COLOR_OUTPUT | STAGE_EARLY_TESTS,
          ACCESS_DEPTH_WRITE, ACCESS_COLOR_WRITE | ACCESS_DEPTH_WRITE, 0 },   /* after last frame's readback */
        { 0, ~0u, STAGE_COLOR_OUTPUT, STAGE_TRANSFER, ACCESS_COLOR_WRITE, ACCESS_TRANSFER_READ, 0 } };   /* before this frame's */
    RenderPassCreateInfo info = { 38, 0, 0, 2, attachments, 1, &subpass, 2, dependencies };
    check(vk.CreateRenderPass(gpu.device, &info, 0, &gpu.render_pass), "vkCreateRenderPass");

    create_image(FORMAT_B8G8R8A8_UNORM, 0x10 | 1 /* colour attachment, transfer source */, 1, &gpu.color_image, &gpu.color_memory, &gpu.color_view);
    create_image(FORMAT_D32_SFLOAT, 0x20 /* depth attachment */, 2, &gpu.depth_image, &gpu.depth_memory, &gpu.depth_view);
    Object views[2] = { gpu.color_view, gpu.depth_view };
    FramebufferCreateInfo framebuffer = { 37, 0, 0, gpu.render_pass, 2, views, RENDER_W, RENDER_H, 1 };
    check(vk.CreateFramebuffer(gpu.device, &framebuffer, 0, &gpu.framebuffer), "vkCreateFramebuffer");
}

static int vulkan_start(int validate) {
    gpu = (__typeof__(gpu)){ 0 };
    if (!create_instance(validate) || !pick_device()) return 0;
    vk.GetPhysicalDeviceMemoryProperties(gpu.physical_device, &gpu.memory);

    float priority = 1;
    QueueCreateInfo queue = { 2, 0, 0, gpu.family, 1, &priority };
    DeviceCreateInfo device = { 3, 0, 0, 1, &queue, 0, 0, 0, 0, 0 };
    check(vk.CreateDevice(gpu.physical_device, &device, 0, &gpu.device), "vkCreateDevice");
    vk.GetDeviceQueue(gpu.device, gpu.family, 0, &gpu.queue);

    create_render_pass();
    create_pipeline();

    void *texels;
    create_buffer(sizeof textures, 0x20 /* storage */, 0, &gpu.texel_buffer, &gpu.texel_memory, &texels);
    memcpy(texels, textures, sizeof textures);
    create_buffer(sizeof(Vertex) * MAX_VERTICES, 0x80 /* vertex */, 0, &gpu.vertex_buffer, &gpu.vertex_memory, &gpu.vertices);
    create_buffer(RENDER_W * RENDER_H * 4, 2 /* transfer destination */,
                  MEMORY_HOST_CACHED /* the CPU reads it: uncached reads are very slow */, &gpu.readback_buffer, &gpu.readback_memory, &gpu.readback);

    PoolSize pool_size = { DESCRIPTOR_STORAGE_BUFFER, 1 };
    DescriptorPoolCreateInfo pool = { 33, 0, 0, 1, 1, &pool_size };
    check(vk.CreateDescriptorPool(gpu.device, &pool, 0, &gpu.descriptor_pool), "vkCreateDescriptorPool");
    DescriptorSetAllocateInfo set = { 34, 0, gpu.descriptor_pool, 1, &gpu.set_layout };
    check(vk.AllocateDescriptorSets(gpu.device, &set, &gpu.descriptor_set), "vkAllocateDescriptorSets");
    DescriptorBufferInfo buffer = { gpu.texel_buffer, 0, sizeof textures };
    WriteDescriptorSet write = { 35, 0, gpu.descriptor_set, 0, 0, 1, DESCRIPTOR_STORAGE_BUFFER, 0, &buffer, 0 };
    vk.UpdateDescriptorSets(gpu.device, 1, &write, 0, 0);

    CommandPoolCreateInfo command_pool = { 39, 0, 2 /* resettable buffers */, gpu.family };
    check(vk.CreateCommandPool(gpu.device, &command_pool, 0, &gpu.command_pool), "vkCreateCommandPool");
    CommandBufferAllocateInfo command_buffer = { 40, 0, gpu.command_pool, 0 /* primary */, 1 };
    check(vk.AllocateCommandBuffers(gpu.device, &command_buffer, &gpu.command_buffer), "vkAllocateCommandBuffers");
    FenceCreateInfo fence = { 8, 0, 0 };
    check(vk.CreateFence(gpu.device, &fence, 0, &gpu.fence), "vkCreateFence");
    return 1;
}

static void vulkan_draw(const Frame *frame, u32 *pixels) {
    u32 total = frame->sky_count + frame->world_count + frame->hud_count;
    memcpy(gpu.vertices, frame->vertex, total * sizeof(Vertex));
    float world[16], screen[16];
    frame_matrices(frame, CLIP_VULKAN, world, screen);

    Handle commands = gpu.command_buffer;
    CommandBufferBeginInfo begin = { 42, 0, 1 /* one-time submit */, 0 };
    check(vk.BeginCommandBuffer(commands, &begin), "vkBeginCommandBuffer");
    ClearValue clears[2] = { { { 0, 0, 0, 1 } }, { .depth_stencil = { 1, 0 } } };
    RenderPassBeginInfo pass = { 43, 0, gpu.render_pass, gpu.framebuffer, { 0, 0, RENDER_W, RENDER_H }, 2, clears };
    vk.CmdBeginRenderPass(commands, &pass, 0 /* inline */);
    vk.CmdBindPipeline(commands, 0 /* graphics */, gpu.pipeline);
    vk.CmdBindDescriptorSets(commands, 0, gpu.pipeline_layout, 0, 1, &gpu.descriptor_set, 0, 0);
    u64 offset = 0;
    vk.CmdBindVertexBuffers(commands, 0, 1, &gpu.vertex_buffer, &offset);

    const float *matrix[3] = { screen, world, screen };
    u32 counts[3] = { frame->sky_count, frame->world_count, frame->hud_count }, first = 0;
    for (int run = 0; run < 3; run++) {   /* sky, world, HUD */
        vk.CmdPushConstants(commands, gpu.pipeline_layout, SHADER_VERTEX, 0, 64, matrix[run]);
        if (counts[run]) vk.CmdDraw(commands, counts[run], 1, first, 0);
        first += counts[run];
    }
    vk.CmdEndRenderPass(commands);

    BufferImageCopy copy = { 0, 0, 0, 1 /* colour */, 0, 0, 1, 0, 0, 0, RENDER_W, RENDER_H, 1 };
    vk.CmdCopyImageToBuffer(commands, gpu.color_image, LAYOUT_TRANSFER_SOURCE, gpu.readback_buffer, 1, &copy);
    BufferMemoryBarrier to_host = { 44, 0, ACCESS_TRANSFER_WRITE, ACCESS_HOST_READ, ~0u, ~0u, gpu.readback_buffer, 0, ~0ull };
    vk.CmdPipelineBarrier(commands, STAGE_TRANSFER, STAGE_HOST, 0, 0, 0, 1, &to_host, 0, 0);
    check(vk.EndCommandBuffer(commands), "vkEndCommandBuffer");

    SubmitInfo submit = { 4, 0, 0, 0, 0, 1, &commands, 0, 0 };
    check(vk.QueueSubmit(gpu.queue, 1, &submit, gpu.fence), "vkQueueSubmit");
    check(vk.WaitForFences(gpu.device, 1, &gpu.fence, 1, ~0ull), "vkWaitForFences");
    check(vk.ResetFences(gpu.device, 1, &gpu.fence), "vkResetFences");

    const u32 *read = gpu.readback;   /* B, G, R, A bytes = 0xAARRGGBB */
    for (int i = 0; i < RENDER_W * RENDER_H; i++) pixels[i] = read[i] & 0xFFFFFF;
}

static u32 vulkan_stop(void) {
    Handle device = gpu.device;
    vk.DeviceWaitIdle(device);
    vk.DestroyFence(device, gpu.fence, 0);
    vk.DestroyCommandPool(device, gpu.command_pool, 0);
    vk.DestroyDescriptorPool(device, gpu.descriptor_pool, 0);
    vk.DestroyPipeline(device, gpu.pipeline, 0);
    vk.DestroyPipelineLayout(device, gpu.pipeline_layout, 0);
    vk.DestroyDescriptorSetLayout(device, gpu.set_layout, 0);
    for (int i = 0; i < 2; i++) vk.DestroyShaderModule(device, gpu.shaders[i], 0);
    vk.DestroyFramebuffer(device, gpu.framebuffer, 0);
    vk.DestroyRenderPass(device, gpu.render_pass, 0);
    vk.DestroyImageView(device, gpu.color_view, 0);
    vk.DestroyImageView(device, gpu.depth_view, 0);
    vk.DestroyImage(device, gpu.color_image, 0);
    vk.DestroyImage(device, gpu.depth_image, 0);
    Object buffers[3] = { gpu.vertex_buffer, gpu.texel_buffer, gpu.readback_buffer };
    for (int i = 0; i < 3; i++) vk.DestroyBuffer(device, buffers[i], 0);
    Object memories[5] = { gpu.color_memory, gpu.depth_memory, gpu.vertex_memory, gpu.texel_memory, gpu.readback_memory };
    for (int i = 0; i < 5; i++) vk.FreeMemory(device, memories[i], 0);
    vk.DestroyDevice(device, 0);
    if (gpu.messenger) vk.DestroyDebugUtilsMessengerEXT(gpu.instance, gpu.messenger, 0);
    vk.DestroyInstance(gpu.instance, 0);
    return gpu.messages;
}

const Backend vulkan_backend = { "Vulkan", vulkan_start, vulkan_draw, vulkan_stop };

/* --check-shaders: SPIR-V from our own compiler handed to the driver with the validation layer
   watching, on a device with the features the scene viewer's shaders need. */
int vulkan_check_begin(void) {
    gpu = (__typeof__(gpu)){ 0 };
    if (!create_instance(1) || !pick_device()) return 0;
    u32 features[55] = { 0 };
    features[2] = features[25] = features[26] = features[29] = 1;   /* cube arrays, stores from any stage, extended image formats */
    float priority = 1;
    QueueCreateInfo queue = { 2, 0, 0, gpu.family, 1, &priority };
    DeviceCreateInfo device = { 3, 0, 0, 1, &queue, 0, 0, 0, 0, features };
    check(vk.CreateDevice(gpu.physical_device, &device, 0, &gpu.device), "vkCreateDevice");
    return 1;
}

void vulkan_check_module(const u32 *words, u32 count) {
    ShaderModuleCreateInfo info = { 16, 0, 0, (u64)count * 4, words };
    Object module;
    check(vk.CreateShaderModule(gpu.device, &info, 0, &module), "vkCreateShaderModule");
    vk.DestroyShaderModule(gpu.device, module, 0);
}

int vulkan_check_end(void) {
    vk.DestroyDevice(gpu.device, 0);
    vk.DestroyDebugUtilsMessengerEXT(gpu.instance, gpu.messenger, 0);
    vk.DestroyInstance(gpu.instance, 0);
    return (int)gpu.messages;
}
