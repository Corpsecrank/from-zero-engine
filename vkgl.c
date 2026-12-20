/* The OpenGL calls the scene viewer makes, done with Vulkan, so viewer.c runs unchanged on
   either (--scene ... --backend vulkan). The viewer calls OpenGL through the `gl` table of
   function pointers; vkgl_start fills it with the functions below. Programs come from our own
   compiler as SPIR-V (vkgl_program, vkgl_stage).

   OpenGL hides what Vulkan makes explicit, and this file fills it in:
   - a render pass starts when a draw's framebuffer differs from the one being drawn into
   - each program's descriptor sets and push constants are read from its SPIR-V
   - pipelines are made the first time a program meets a combination of state, then kept
   - an OpenGL texture's sampling parameters become a Vulkan sampler, also kept

   ponytail: correctness first. Every image stays in the GENERAL layout, a full memory barrier
   comes before every pass, dispatch and copy, and each submission is waited for. Upgrade path:
   barriers only where a pass reads what an earlier one wrote, and two frames in flight. */

#include "vk.h"
#include "gl.h"

/* the API types vk.h does not have yet */
typedef struct { u32 type; const void *next; u32 src_access, dst_access; } MemoryBarrierInfo;
typedef struct { u32 type; const void *next; u32 src_access, dst_access, old_layout, new_layout, src_family, dst_family; Object image; u32 aspect, base_level, level_count, base_layer, layer_count; } ImageMemoryBarrier;
typedef struct { u32 type; const void *next; u32 flags, mag, min, mipmap, wrap[3]; float bias; u32 anisotropy_on; float anisotropy; u32 compare_on, compare; float min_lod, max_lod; u32 border, unnormalized; } SamplerCreateInfo;
typedef struct { u32 type; const void *next; u32 flags; ShaderStageCreateInfo stage; Object layout, base; i32 base_index; } ComputePipelineCreateInfo;
typedef struct { u32 type; const void *next; u32 flags, count; const u32 *states; } DynamicState;
typedef struct { Object sampler, view; u32 layout; } DescriptorImageInfo;
typedef struct { u32 aspect, level, base_layer, layer_count; } Subresource;
typedef struct { Subresource source; i32 source_offset[3]; Subresource destination; i32 destination_offset[3]; u32 extent[3]; } ImageCopy;
typedef struct { Subresource source; i32 source_corners[2][3]; Subresource destination; i32 destination_corners[2][3]; } ImageBlit;
typedef struct { u32 aspect, color_attachment; ClearValue value; } ClearAttachment;
typedef struct { Rect rect; u32 base_layer, layer_count; } ClearRect;
typedef struct { u64 source, destination, size; } BufferCopy;
typedef struct { u32 type; const void *next; u32 flags, query_type, count, statistics; } QueryPoolCreateInfo;
typedef struct { u32 type; const void *next; u32 handle_types; } ExternalMemoryInfo;   /* for the image, and for its memory */
typedef struct { u32 type; const void *next; Object image, buffer; } DedicatedAllocateInfo;
typedef struct { u32 type; const void *next; Object memory; u32 handle_type; } MemoryGetFdInfo;
typedef struct { u64 offset, size, row_pitch, array_pitch, depth_pitch; } SubresourceLayout;

#define VKGL_FUNCTIONS(X) \
    X(i32, EnumeratePhysicalDevices, (Handle, u32 *, Handle *)) \
    X(void, GetPhysicalDeviceProperties, (Handle, void *)) \
    X(void, GetPhysicalDeviceQueueFamilyProperties, (Handle, u32 *, QueueFamilyProperties *)) \
    X(void, GetPhysicalDeviceMemoryProperties, (Handle, MemoryProperties *)) \
    X(i32, CreateDevice, (Handle, const DeviceCreateInfo *, const void *, Handle *)) \
    X(void, GetDeviceQueue, (Handle, u32, u32, Handle *)) \
    X(i32, DeviceWaitIdle, (Handle)) \
    X(i32, CreateImage, (Handle, const ImageCreateInfo *, const void *, Object *)) \
    X(void, GetImageMemoryRequirements, (Handle, Object, MemoryRequirements *)) \
    X(void, GetImageSubresourceLayout, (Handle, Object, const u32 *, SubresourceLayout *)) \
    X(i32, GetMemoryFdKHR, (Handle, const MemoryGetFdInfo *, int *)) \
    X(i32, BindImageMemory, (Handle, Object, Object, u64)) \
    X(i32, CreateImageView, (Handle, const ImageViewCreateInfo *, const void *, Object *)) \
    X(i32, CreateBuffer, (Handle, const BufferCreateInfo *, const void *, Object *)) \
    X(void, DestroyBuffer, (Handle, Object, const void *)) \
    X(void, GetBufferMemoryRequirements, (Handle, Object, MemoryRequirements *)) \
    X(i32, BindBufferMemory, (Handle, Object, Object, u64)) \
    X(i32, AllocateMemory, (Handle, const MemoryAllocateInfo *, const void *, Object *)) \
    X(void, FreeMemory, (Handle, Object, const void *)) \
    X(i32, MapMemory, (Handle, Object, u64, u64, u32, void **)) \
    X(i32, CreateRenderPass, (Handle, const RenderPassCreateInfo *, const void *, Object *)) \
    X(i32, CreateFramebuffer, (Handle, const FramebufferCreateInfo *, const void *, Object *)) \
    X(i32, CreateShaderModule, (Handle, const ShaderModuleCreateInfo *, const void *, Object *)) \
    X(i32, CreateDescriptorSetLayout, (Handle, const DescriptorSetLayoutCreateInfo *, const void *, Object *)) \
    X(i32, CreatePipelineLayout, (Handle, const PipelineLayoutCreateInfo *, const void *, Object *)) \
    X(i32, CreateDescriptorPool, (Handle, const DescriptorPoolCreateInfo *, const void *, Object *)) \
    X(i32, ResetDescriptorPool, (Handle, Object, u32)) \
    X(i32, AllocateDescriptorSets, (Handle, const DescriptorSetAllocateInfo *, Object *)) \
    X(void, UpdateDescriptorSets, (Handle, u32, const WriteDescriptorSet *, u32, const void *)) \
    X(i32, CreateGraphicsPipelines, (Handle, Object, u32, const GraphicsPipelineCreateInfo *, const void *, Object *)) \
    X(i32, CreateComputePipelines, (Handle, Object, u32, const ComputePipelineCreateInfo *, const void *, Object *)) \
    X(i32, CreateSampler, (Handle, const SamplerCreateInfo *, const void *, Object *)) \
    X(i32, CreateQueryPool, (Handle, const QueryPoolCreateInfo *, const void *, Object *)) \
    X(i32, GetQueryPoolResults, (Handle, Object, u32, u32, u64, void *, u64, u32)) \
    X(void, CmdResetQueryPool, (Handle, Object, u32, u32)) \
    X(void, CmdWriteTimestamp, (Handle, u32, Object, u32)) \
    X(i32, CreateCommandPool, (Handle, const CommandPoolCreateInfo *, const void *, Object *)) \
    X(i32, AllocateCommandBuffers, (Handle, const CommandBufferAllocateInfo *, Handle *)) \
    X(i32, CreateFence, (Handle, const FenceCreateInfo *, const void *, Object *)) \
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
    X(void, CmdBindIndexBuffer, (Handle, Object, u64, u32)) \
    X(void, CmdPushConstants, (Handle, Object, u32, u32, u32, const void *)) \
    X(void, CmdDraw, (Handle, u32, u32, u32, u32)) \
    X(void, CmdDrawIndexed, (Handle, u32, u32, u32, i32, u32)) \
    X(void, CmdDispatch, (Handle, u32, u32, u32)) \
    X(void, CmdSetViewport, (Handle, u32, u32, const Viewport *)) \
    X(void, CmdSetScissor, (Handle, u32, u32, const Rect *)) \
    X(void, CmdSetDepthBias, (Handle, float, float, float)) \
    X(void, CmdClearAttachments, (Handle, u32, const ClearAttachment *, u32, const ClearRect *)) \
    X(void, CmdCopyImage, (Handle, Object, u32, Object, u32, u32, const ImageCopy *)) \
    X(void, CmdBlitImage, (Handle, Object, u32, Object, u32, u32, const ImageBlit *, u32)) \
    X(void, CmdCopyBuffer, (Handle, Object, Object, u32, const BufferCopy *)) \
    X(void, CmdCopyBufferToImage, (Handle, Object, Object, u32, u32, const BufferImageCopy *)) \
    X(void, CmdCopyImageToBuffer, (Handle, Object, u32, Object, u32, const BufferImageCopy *)) \
    X(void, CmdUpdateBuffer, (Handle, Object, u64, u64, const void *)) \
    X(void, CmdPipelineBarrier, (Handle, u32, u32, u32, u32, const MemoryBarrierInfo *, u32, const void *, u32, const ImageMemoryBarrier *))

#define DECLARE_VK(result, name, parameters) result (*name) parameters;
static struct { VKGL_FUNCTIONS(DECLARE_VK) } vk;

extern void (*vkGetInstanceProcAddr(Handle instance, const char *name))(void);

enum {
    GENERAL = 1, ALL_COMMANDS = 0x10000, STAGE_HOST = 0x4000, MEMORY_READ = 0x8000, MEMORY_WRITE = 0x10000, HOST_READ = 0x2000,
    ASPECT_COLOR = 1, ASPECT_DEPTH = 2, ALL_STAGES = 0x7FFFFFFF, VERTEX_AND_FRAGMENT = 0x11, COMPUTE = 0x20,
    MEMORY_DEVICE_LOCAL = 1, MEMORY_HOST_VISIBLE = 2, MEMORY_HOST_COHERENT = 4, MEMORY_HOST_CACHED = 8,
    MAX_TEXTURES = 512, MAX_BUFFERS = 64, MAX_FRAMEBUFFERS = 64, MAX_PROGRAMS = 64, MAX_BINDINGS = 16, MAX_UNITS = 16
};

/* ---------------------------------------------------------------- OpenGL objects */

typedef struct {
    u32 min_filter, mag_filter, wrap[3], compare;
    float anisotropy, bias;
} SamplerState;

typedef struct {
    Object image, view;
    u32 target, format, aspect, width, height, levels, layers;
    SamplerState sampling;
    Object sampler;   /* made from sampling when first needed; 0 again once a parameter changes */
} Texture;

typedef struct {
    Object buffer;
    u64 size;
    u8 *mapped;   /* pixel-pack buffers only: the CPU reads them */
    int swap_red_blue;   /* ReadPixels asked for BGRA from an RGBA image */
} Buffer;

typedef struct { u32 texture, level, layer; } Attachment;
typedef struct { Attachment colors[4], depth; } Framebuffer;

typedef struct {
    u32 compute, has_vertex_input;
    Object modules[2];
    u32 bindings[4][MAX_BINDINGS], binding_count[4];   /* by descriptor set: the binding numbers its stages use */
    u32 push_size, push_offset[32];
    u8 push[256];   /* its loose uniforms, as OpenGL keeps them per program */
    Object set_layouts[4], layout, compute_pipeline;
} Program;

typedef struct {   /* what a graphics pipeline is made from, besides the program */
    u32 program, color_formats[4], color_count, depth_format, topology;
    u32 depth_test, depth_write, depth_func, blend, blend_source, blend_destination, polygon_offset;
} PipelineKey;

static struct {
    Handle instance, physical, device, queue, commands;
    Object messenger, command_pool, fence, descriptor_pool, queries;
    MemoryProperties memory;
    u32 family, queries_need_reset;
    float timestamp_period;   /* nanoseconds per tick */

    Texture textures[MAX_TEXTURES];
    Buffer buffers[MAX_BUFFERS];
    Framebuffer framebuffers[MAX_FRAMEBUFFERS];
    Program programs[MAX_PROGRAMS];
    SamplerState sampler_objects[8];
    u32 texture_count, buffer_count, framebuffer_count, program_count, sampler_object_count, query_count;

    /* what OpenGL has bound */
    u32 program, framebuffer, active_unit, last_texture;
    u32 units[MAX_UNITS], unit_samplers[MAX_UNITS], images[8], uniform_blocks[4], storage_blocks[8];
    u32 array_buffer, element_buffer, uniform_buffer, storage_buffer, pack_buffer;
    u32 vertex_buffer, vertex_stride, attribute_count, attribute_sizes[4], attribute_offsets[4];
    u32 depth_test, depth_write, depth_func, blend, blend_source, blend_destination, polygon_offset;
    float polygon_factor, polygon_units, clear_color[4], clear_depth;
    Viewport viewport;

    /* what is being recorded */
    int in_pass;
    Framebuffer pass;
    Object staging[64], staging_memory[64];
    u32 staging_count;
    u64 staging_bytes;

    /* made once and kept */
    struct { PipelineKey key; Object pipeline; } pipelines[256];
    struct { u32 formats[5]; Object render_pass; } render_passes[32];
    struct { Framebuffer attachments; Object framebuffer; } vk_framebuffers[128];
    struct { u32 texture, level, layer; Object view; } attachment_views[256];
    struct { SamplerState state; Object sampler; } samplers[32];
    u32 pipeline_count, render_pass_count, vk_framebuffer_count, attachment_view_count, sampler_count;
} s;

static void check(i32 result, const char *what) {
    if (result == 0) return;
    print("Vulkan error ");
    print_number((u64)-result);
    print(" from ");
    fail(what);
}

static u32 report_message(u32 severity, u32 types, const DebugCallbackData *data, void *user) {
    (void)severity, (void)types, (void)user;
    /* The ball and crate shadow programs share a vertex stage that passes on a ball number the
       shadow fragment stage never reads. The layer itself calls this "not invalid"; OpenGL drops
       such an output silently, so it is not counted here either. */
    if (data->id_name && text_equal(data->id_name, "WARNING-Shader-OutputNotConsumed")) return 0;
    gl_debug_messages++;
    print("[vulkan validation] ");
    if (data->id_name) print(data->id_name), print(": ");
    print(data->message);
    print("\n");
    return 0;
}

/* ---------------------------------------------------------------- memory */

static Object allocate(MemoryRequirements needs, u32 wanted, u32 preferred) {
    for (int pass = 0; pass < 2; pass++)   /* first with the preferred flags, then without */
        for (u32 i = 0; i < s.memory.type_count; i++) {
            u32 needed = pass ? wanted : wanted | preferred;
            if ((needs.type_bits >> i & 1) && (s.memory.types[i].flags & needed) == needed) {
                MemoryAllocateInfo info = { 5, 0, needs.size, i };
                Object memory;
                check(vk.AllocateMemory(s.device, &info, 0, &memory), "vkAllocateMemory");
                return memory;
            }
        }
    fail("no suitable GPU memory type");
}

static Object create_buffer(u64 size, u32 usage, u32 wanted, u32 preferred, Object *memory, void **mapped) {
    BufferCreateInfo info = { 12, 0, 0, size, usage, 0, 0, 0 };
    Object buffer;
    check(vk.CreateBuffer(s.device, &info, 0, &buffer), "vkCreateBuffer");
    MemoryRequirements needs;
    vk.GetBufferMemoryRequirements(s.device, buffer, &needs);
    *memory = allocate(needs, wanted, preferred);
    check(vk.BindBufferMemory(s.device, buffer, *memory, 0), "vkBindBufferMemory");
    if (mapped) check(vk.MapMemory(s.device, *memory, 0, size, 0, mapped), "vkMapMemory");
    return buffer;
}

/* ---------------------------------------------------------------- recording */

static void begin_commands(void) {
    CommandBufferBeginInfo begin = { 42, 0, 1 /* one-time submit */, 0 };
    check(vk.BeginCommandBuffer(s.commands, &begin), "vkBeginCommandBuffer");
}

static void end_pass(void) {
    if (s.in_pass) vk.CmdEndRenderPass(s.commands);
    s.in_pass = 0;
}

static void full_barrier(void) {   /* everything recorded so far happens before anything after */
    MemoryBarrierInfo barrier = { 46, 0, MEMORY_READ | MEMORY_WRITE, MEMORY_READ | MEMORY_WRITE };
    vk.CmdPipelineBarrier(s.commands, ALL_COMMANDS, ALL_COMMANDS, 0, 1, &barrier, 0, 0, 0, 0);
}

static void outside_pass(void) {
    end_pass();
    full_barrier();
}

/* Runs what has been recorded and waits for it, then starts recording again. */
static void submit(void) {
    end_pass();
    MemoryBarrierInfo to_host = { 46, 0, MEMORY_WRITE, HOST_READ };
    vk.CmdPipelineBarrier(s.commands, ALL_COMMANDS, STAGE_HOST, 0, 1, &to_host, 0, 0, 0, 0);
    check(vk.EndCommandBuffer(s.commands), "vkEndCommandBuffer");
    SubmitInfo info = { 4, 0, 0, 0, 0, 1, &s.commands, 0, 0 };
    check(vk.QueueSubmit(s.queue, 1, &info, s.fence), "vkQueueSubmit");
    check(vk.WaitForFences(s.device, 1, &s.fence, 1, ~0ull), "vkWaitForFences");
    check(vk.ResetFences(s.device, 1, &s.fence), "vkResetFences");
    check(vk.ResetDescriptorPool(s.device, s.descriptor_pool, 0), "vkResetDescriptorPool");
    for (u32 i = 0; i < s.staging_count; i++) {
        vk.DestroyBuffer(s.device, s.staging[i], 0);
        vk.FreeMemory(s.device, s.staging_memory[i], 0);
    }
    s.staging_count = 0, s.staging_bytes = 0;
    begin_commands();
}

/* A CPU copy of data the GPU will read when it gets there. */
static Object staged(const void *data, u64 size) {
    if (s.staging_count == 64 || s.staging_bytes > (256u << 20)) submit();
    void *mapped;
    Object buffer = create_buffer(size, 1 /* transfer source */, MEMORY_HOST_VISIBLE | MEMORY_HOST_COHERENT, 0, &s.staging_memory[s.staging_count], &mapped);
    memcpy(mapped, data, size);
    s.staging[s.staging_count++] = buffer;
    s.staging_bytes += size;
    return buffer;
}

static void upload(Object destination, u64 offset, const void *data, u64 size) {
    outside_pass();
    if (size <= 65536 && size % 4 == 0) {   /* small enough to go inside the command buffer */
        vk.CmdUpdateBuffer(s.commands, destination, offset, size, data);
        return;
    }
    BufferCopy copy = { 0, offset, size };
    vk.CmdCopyBuffer(s.commands, staged(data, size), destination, 1, &copy);
}

/* ---------------------------------------------------------------- textures */

static u32 vk_format(u32 format) {
    switch (format) {
    case GL_RGBA8: return 37;
    case GL_SRGB8_ALPHA8: return 43;
    case GL_R8: return 9;
    case GL_R16F: return 76;
    case GL_R32F: return 100;
    case GL_RG16F: return 83;
    case GL_RGBA16F: return 97;
    case GL_RGBA32F: return 109;
    case GL_R11F_G11F_B10F: return 122;
    case GL_DEPTH_COMPONENT32F: return 126;
    }
    fail("vkgl: texture format not supported");
}

/* A texture's image. An exported one is laid out in plain rows, in memory the desktop can be handed. */
static void create_texture(Texture *t, u32 target, u32 levels, u32 format, u32 width, u32 height, u32 layers, GpuBuffer *exported) {
    int depth = format == GL_DEPTH_COMPONENT32F, storable = format == GL_RGBA16F || format == GL_RGBA32F || format == GL_RG16F;
    t->target = target, t->format = vk_format(format), t->aspect = depth ? ASPECT_DEPTH : ASPECT_COLOR;
    t->width = width, t->height = height, t->levels = levels, t->layers = layers;
    u32 usage = 1 | 2 | 4 /* transfer source and destination, sampled */ | (depth ? 0x20 : 0x10) | (storable ? 8 : 0);
    u32 flags = (target == GL_TEXTURE_2D ? 0 : 0x10 /* cube compatible */) | (format == GL_SRGB8_ALPHA8 ? 8 /* mutable format */ : 0);
    ExternalMemoryInfo external_image = { 1000072001, 0, 0x200 /* dma-buf */ };
    ImageCreateInfo info = { 14, exported ? &external_image : 0, flags, 1 /* 2D */, t->format, width, height, 1,
                             levels, layers, 1, exported ? 1 /* linear */ : 0 /* optimal tiling */, usage, 0, 0, 0, 0 /* undefined */ };
    check(vk.CreateImage(s.device, &info, 0, &t->image), "vkCreateImage");
    MemoryRequirements needs;
    vk.GetImageMemoryRequirements(s.device, t->image, &needs);
    Object memory;
    if (exported) {
        DedicatedAllocateInfo dedicated = { 1000127001, 0, t->image, 0 };
        ExternalMemoryInfo external_memory = { 1000072002, &dedicated, 0x200 };
        u32 type = 0;
        while (!(needs.type_bits >> type & 1)) type++;
        MemoryAllocateInfo allocation = { 5, &external_memory, needs.size, type };
        check(vk.AllocateMemory(s.device, &allocation, 0, &memory), "vkAllocateMemory");
        MemoryGetFdInfo fd_info = { 1000074002, 0, memory, 0x200 };
        check(vk.GetMemoryFdKHR(s.device, &fd_info, &exported->fd), "vkGetMemoryFdKHR");
        u32 subresource[3] = { ASPECT_COLOR, 0, 0 };
        SubresourceLayout layout;
        vk.GetImageSubresourceLayout(s.device, t->image, subresource, &layout);
        exported->stride = (u32)layout.row_pitch, exported->offset = (u32)layout.offset;
        exported->fourcc = 0x34324258;   /* XB24: R, G, B bytes then one ignored, which is how RGBA8 sits in memory */
        exported->modifier = 0;   /* linear */
    } else {
        memory = allocate(needs, MEMORY_DEVICE_LOCAL, 0);
    }
    check(vk.BindImageMemory(s.device, t->image, memory, 0), "vkBindImageMemory");
    u32 view_type = target == GL_TEXTURE_2D ? 1 : target == GL_TEXTURE_CUBE_MAP ? 3 : 6 /* cube array */;
    ImageViewCreateInfo view = { 15, 0, 0, t->image, view_type, t->format, { 0, 0, 0, 0 }, t->aspect, 0, levels, 0, layers };
    check(vk.CreateImageView(s.device, &view, 0, &t->view), "vkCreateImageView");
    outside_pass();
    ImageMemoryBarrier to_general = { 45, 0, 0, MEMORY_READ | MEMORY_WRITE, 0, GENERAL, ~0u, ~0u, t->image, t->aspect, 0, levels, 0, layers };
    vk.CmdPipelineBarrier(s.commands, ALL_COMMANDS, ALL_COMMANDS, 0, 0, 0, 0, 0, 1, &to_general);
}

/* OpenGL writes colour into an sRGB texture unconverted unless GL_FRAMEBUFFER_SRGB is on, which the
   viewer never turns on; Vulkan always converts. So sRGB textures are drawn into as plain bytes. */
static u32 drawn_format(u32 format) { return format == 43 /* R8G8B8A8_SRGB */ ? 37 /* R8G8B8A8_UNORM */ : format; }

static Object attachment_view(Attachment a) {
    for (u32 i = 0; i < s.attachment_view_count; i++)
        if (s.attachment_views[i].texture == a.texture && s.attachment_views[i].level == a.level && s.attachment_views[i].layer == a.layer)
            return s.attachment_views[i].view;
    const Texture *t = &s.textures[a.texture];
    ImageViewCreateInfo info = { 15, 0, 0, t->image, 1 /* 2D */, drawn_format(t->format), { 0, 0, 0, 0 }, t->aspect, a.level, 1, a.layer, 1 };
    Object view;
    check(vk.CreateImageView(s.device, &info, 0, &view), "vkCreateImageView");
    if (s.attachment_view_count == 256) fail("vkgl: too many attachment views");
    s.attachment_views[s.attachment_view_count++] = (__typeof__(s.attachment_views[0])){ a.texture, a.level, a.layer, view };
    return view;
}

static Object sampler(const SamplerState *state) {
    for (u32 i = 0; i < s.sampler_count; i++)
        if (!__builtin_memcmp(&s.samplers[i].state, state, sizeof *state)) return s.samplers[i].sampler;
    int mipmapped = state->min_filter == GL_LINEAR_MIPMAP_LINEAR;
    u32 wrap[3];
    for (int i = 0; i < 3; i++) wrap[i] = state->wrap[i] == GL_REPEAT ? 0 : 2 /* clamp to edge */;
    SamplerCreateInfo info = { 31, 0, 0, state->mag_filter == GL_LINEAR, state->min_filter != GL_NEAREST, (u32)mipmapped,
                               { wrap[0], wrap[1], wrap[2] }, state->bias, state->anisotropy > 1, state->anisotropy,
                               state->compare != 0, 3 /* less or equal */, 0, mipmapped ? 1000.0f : 0.0f, 0, 0 };
    Object result;
    check(vk.CreateSampler(s.device, &info, 0, &result), "vkCreateSampler");
    if (s.sampler_count == 32) fail("vkgl: too many samplers");
    s.samplers[s.sampler_count].state = *state;
    s.samplers[s.sampler_count++].sampler = result;
    return result;
}

/* ---------------------------------------------------------------- passes and pipelines */

static Framebuffer *bound_framebuffer(void) { return &s.framebuffers[s.framebuffer]; }

static u32 attachment_formats(const Framebuffer *f, u32 formats[5]) {   /* colours, then depth; returns the colour count */
    u32 count = 0;
    while (count < 4 && f->colors[count].texture) formats[count] = drawn_format(s.textures[f->colors[count].texture].format), count++;
    for (u32 i = count; i < 4; i++) formats[i] = 0;
    formats[4] = f->depth.texture ? s.textures[f->depth.texture].format : 0;
    return count;
}

static Object render_pass(const u32 formats[5]) {
    for (u32 i = 0; i < s.render_pass_count; i++)
        if (!__builtin_memcmp(s.render_passes[i].formats, formats, 5 * 4)) return s.render_passes[i].render_pass;
    AttachmentDescription attachments[5];
    AttachmentReference colors[4], depth = { 0, GENERAL };
    u32 count = 0;
    for (u32 i = 0; i < 5; i++) {
        if (!formats[i]) continue;
        attachments[count] = (AttachmentDescription){ 0, formats[i], 1, 0 /* load */, 0 /* store */, 2, 1, GENERAL, GENERAL };
        if (i < 4) colors[i] = (AttachmentReference){ count, GENERAL };
        else depth.attachment = count;
        count++;
    }
    u32 color_count = count - (formats[4] != 0);
    SubpassDescription subpass = { 0, 0, 0, 0, color_count, colors, 0, formats[4] ? &depth : 0, 0, 0 };
    RenderPassCreateInfo info = { 38, 0, 0, count, attachments, 1, &subpass, 0, 0 };
    Object result;
    check(vk.CreateRenderPass(s.device, &info, 0, &result), "vkCreateRenderPass");
    if (s.render_pass_count == 32) fail("vkgl: too many render passes");
    memcpy(s.render_passes[s.render_pass_count].formats, formats, 5 * 4);
    s.render_passes[s.render_pass_count++].render_pass = result;
    return result;
}

static void attachment_size(const Framebuffer *f, u32 *width, u32 *height) {
    const Attachment *a = f->colors[0].texture ? &f->colors[0] : &f->depth;
    *width = s.textures[a->texture].width >> a->level;
    *height = s.textures[a->texture].height >> a->level;
}

/* Starts a render pass on the bound framebuffer, unless one is already drawing into it. */
static void begin_pass(void) {
    const Framebuffer *f = bound_framebuffer();
    if (s.in_pass && !__builtin_memcmp(&s.pass, f, sizeof *f)) return;
    outside_pass();
    u32 formats[5], width, height;
    attachment_formats(f, formats);
    attachment_size(f, &width, &height);
    Object render = render_pass(formats), framebuffer = 0;
    for (u32 i = 0; i < s.vk_framebuffer_count && !framebuffer; i++)
        if (!__builtin_memcmp(&s.vk_framebuffers[i].attachments, f, sizeof *f)) framebuffer = s.vk_framebuffers[i].framebuffer;
    if (!framebuffer) {
        Object views[5];
        u32 count = 0;
        for (u32 i = 0; i < 4 && f->colors[i].texture; i++) views[count++] = attachment_view(f->colors[i]);
        if (f->depth.texture) views[count++] = attachment_view(f->depth);
        FramebufferCreateInfo info = { 37, 0, 0, render, count, views, width, height, 1 };
        check(vk.CreateFramebuffer(s.device, &info, 0, &framebuffer), "vkCreateFramebuffer");
        if (s.vk_framebuffer_count == 128) fail("vkgl: too many framebuffers");
        s.vk_framebuffers[s.vk_framebuffer_count].attachments = *f;
        s.vk_framebuffers[s.vk_framebuffer_count++].framebuffer = framebuffer;
    }
    RenderPassBeginInfo begin = { 43, 0, render, framebuffer, { 0, 0, width, height }, 0, 0 };
    vk.CmdBeginRenderPass(s.commands, &begin, 0);
    s.in_pass = 1;
    s.pass = *f;
}

static void create_layout(Program *p) {
    static const u32 KINDS[4] = { 6 /* uniform buffer */, 1 /* combined image sampler */, 3 /* storage image */, 7 /* storage buffer */ };
    for (u32 set = 0; set < 4; set++) {
        DescriptorBinding bindings[MAX_BINDINGS];
        for (u32 i = 0; i < p->binding_count[set]; i++) bindings[i] = (DescriptorBinding){ p->bindings[set][i], KINDS[set], 1, ALL_STAGES, 0 };
        DescriptorSetLayoutCreateInfo info = { 32, 0, 0, p->binding_count[set], bindings };
        check(vk.CreateDescriptorSetLayout(s.device, &info, 0, &p->set_layouts[set]), "vkCreateDescriptorSetLayout");
    }
    PushConstantRange range = { p->compute ? COMPUTE : VERTEX_AND_FRAGMENT, 0, p->push_size };
    PipelineLayoutCreateInfo info = { 30, 0, 0, 4, p->set_layouts, p->push_size ? 1 : 0, &range };
    check(vk.CreatePipelineLayout(s.device, &info, 0, &p->layout), "vkCreatePipelineLayout");
}

static u32 blend_factor(u32 factor) { return factor == GL_ONE ? 1 : factor == GL_ONE_MINUS_SRC_ALPHA ? 7 : 0; }
static u32 compare_op(u32 function) { return function == GL_LESS ? 1 : function == GL_EQUAL ? 2 : function == GL_LEQUAL ? 3 : 7; }

/* The pipeline for this program with OpenGL's current state, made the first time it is needed. */
static Object graphics_pipeline(Program *p, u32 topology) {
    PipelineKey key = { 0 };
    key.program = s.program;
    u32 formats[5];
    key.color_count = attachment_formats(bound_framebuffer(), formats);
    memcpy(key.color_formats, formats, 16);
    key.depth_format = formats[4];
    key.topology = topology;
    key.depth_test = s.depth_test, key.depth_write = s.depth_test && s.depth_write, key.depth_func = s.depth_func;
    key.blend = s.blend, key.blend_source = s.blend_source, key.blend_destination = s.blend_destination;
    key.polygon_offset = s.polygon_offset;
    for (u32 i = 0; i < s.pipeline_count; i++)
        if (!__builtin_memcmp(&s.pipelines[i].key, &key, sizeof key)) return s.pipelines[i].pipeline;

    ShaderStageCreateInfo stages[2] = { { 18, 0, 0, 1 /* vertex */, p->modules[0], "main", 0 },
                                        { 18, 0, 0, 0x10 /* fragment */, p->modules[1], "main", 0 } };
    VertexBinding binding = { 0, s.vertex_stride, 0 };
    VertexAttribute attributes[4];
    static const u32 FLOAT_FORMATS[5] = { 0, 100, 103, 106, 109 };   /* 1 to 4 floats */
    for (u32 i = 0; i < s.attribute_count; i++) attributes[i] = (VertexAttribute){ i, 0, FLOAT_FORMATS[s.attribute_sizes[i]], s.attribute_offsets[i] };
    VertexInputState vertex_input = { 19, 0, 0, p->has_vertex_input, &binding, p->has_vertex_input ? s.attribute_count : 0, attributes };
    InputAssemblyState assembly = { 20, 0, 0, topology, 0 };
    ViewportState viewport = { 22, 0, 0, 1, 0, 1, 0 };
    /* No culling. Vulkan sees OpenGL's image upside down (row 0 is OpenGL's bottom), so what
       OpenGL calls counter-clockwise, and front-facing, Vulkan calls clockwise. */
    RasterizationState raster = { 23, 0, 0, 0, 0, 0, 0 /* no culling */, 1 /* clockwise front */, key.polygon_offset, 0, 0, 0, 1 };
    MultisampleState multisample = { 24, 0, 0, 1, 0, 0, 0, 0, 0 };
    DepthStencilState depth = { 25, 0, 0, key.depth_test, key.depth_write, compare_op(key.depth_func), 0, 0, { 0 }, { 0 }, 0, 1 };
    BlendAttachment blends[4];
    for (u32 i = 0; i < 4; i++)
        blends[i] = (BlendAttachment){ key.blend, blend_factor(key.blend_source), blend_factor(key.blend_destination), 0,
                                       blend_factor(key.blend_source), blend_factor(key.blend_destination), 0, 0xF };
    ColorBlendState color_blend = { 26, 0, 0, 0, 0, key.color_count, blends, { 0, 0, 0, 0 } };
    static const u32 DYNAMIC[3] = { 0 /* viewport */, 1 /* scissor */, 3 /* depth bias */ };
    DynamicState dynamic = { 27, 0, 0, 3, DYNAMIC };
    GraphicsPipelineCreateInfo info = { 28, 0, 0, 2, stages, &vertex_input, &assembly, 0, &viewport, &raster, &multisample,
                                        &depth, &color_blend, &dynamic, p->layout, render_pass(formats), 0, 0, -1 };
    Object pipeline;
    check(vk.CreateGraphicsPipelines(s.device, 0, 1, &info, 0, &pipeline), "vkCreateGraphicsPipelines");
    if (s.pipeline_count == 256) fail("vkgl: too many pipelines");
    s.pipelines[s.pipeline_count].key = key;
    s.pipelines[s.pipeline_count++].pipeline = pipeline;
    return pipeline;
}

/* The program's descriptor sets, written from what OpenGL has bound. Done before a render pass
   starts, since running out of sets means submitting. */
static void descriptor_sets(Program *p, Object sets[4]) {
    DescriptorSetAllocateInfo info = { 34, 0, s.descriptor_pool, 4, p->set_layouts };
    i32 result = vk.AllocateDescriptorSets(s.device, &info, sets);
    if (result != 0) {   /* the pool is used up: run what is recorded, which empties it */
        submit();
        check(vk.AllocateDescriptorSets(s.device, &info, sets), "vkAllocateDescriptorSets");
    }
    WriteDescriptorSet writes[4 * MAX_BINDINGS];
    DescriptorImageInfo images[4 * MAX_BINDINGS];
    DescriptorBufferInfo buffers[4 * MAX_BINDINGS];
    u32 count = 0;
    for (u32 set = 0; set < 4; set++)
        for (u32 i = 0; i < p->binding_count[set]; i++, count++) {
            u32 binding = p->bindings[set][i];
            WriteDescriptorSet *w = &writes[count];
            *w = (WriteDescriptorSet){ 35, 0, sets[set], binding, 0, 1, 0, 0, 0, 0 };
            if (set == SET_UNIFORM_BLOCKS || set == SET_BUFFERS) {
                u32 id = set == SET_UNIFORM_BLOCKS ? s.uniform_blocks[binding] : s.storage_blocks[binding];
                if (!id) fail("vkgl: a program reads a buffer binding with nothing bound");
                buffers[count] = (DescriptorBufferInfo){ s.buffers[id].buffer, 0, ~0ull };
                w->descriptor_type = set == SET_UNIFORM_BLOCKS ? 6 : 7;
                w->buffers = &buffers[count];
            } else {
                Texture *t = &s.textures[set == SET_SAMPLERS ? s.units[binding] : s.images[binding]];
                if (!t->image) fail("vkgl: a program reads a texture unit with nothing bound");
                Object chosen = 0;
                if (set == SET_SAMPLERS) {
                    if (s.unit_samplers[binding]) chosen = sampler(&s.sampler_objects[s.unit_samplers[binding]]);
                    else chosen = t->sampler ? t->sampler : (t->sampler = sampler(&t->sampling));
                }
                images[count] = (DescriptorImageInfo){ chosen, t->view, GENERAL };
                w->descriptor_type = set == SET_SAMPLERS ? 1 : 3;
                w->images = &images[count];
            }
        }
    vk.UpdateDescriptorSets(s.device, count, writes, 0, 0);
}

static void bind_program_state(Program *p, u32 bind_point, Object sets[4]) {
    vk.CmdBindDescriptorSets(s.commands, bind_point, p->layout, 0, 4, sets, 0, 0);
    if (p->push_size) vk.CmdPushConstants(s.commands, p->layout, p->compute ? COMPUTE : VERTEX_AND_FRAGMENT, 0, p->push_size, p->push);
}

static void draw(u32 mode, u32 count, u32 instances, u32 first, int indexed) {
    Program *p = &s.programs[s.program];
    Object sets[4];
    descriptor_sets(p, sets);
    begin_pass();
    Object pipeline = graphics_pipeline(p, mode == GL_POINTS ? 0 : 3 /* triangle list */);
    vk.CmdBindPipeline(s.commands, 0, pipeline);
    bind_program_state(p, 0, sets);
    u32 width, height;
    attachment_size(bound_framebuffer(), &width, &height);
    Rect everything = { 0, 0, width, height };
    vk.CmdSetViewport(s.commands, 0, 1, &s.viewport);
    vk.CmdSetScissor(s.commands, 0, 1, &everything);
    vk.CmdSetDepthBias(s.commands, s.polygon_units, 0, s.polygon_factor);
    if (p->has_vertex_input) {
        u64 offset = 0;
        vk.CmdBindVertexBuffers(s.commands, 0, 1, &s.buffers[s.vertex_buffer].buffer, &offset);
    }
    if (indexed) {
        vk.CmdBindIndexBuffer(s.commands, s.buffers[s.element_buffer].buffer, 0, 1 /* 32-bit */);
        vk.CmdDrawIndexed(s.commands, count, instances, first, 0, 0);
    } else {
        vk.CmdDraw(s.commands, count, instances, first, 0);
    }
}

/* ---------------------------------------------------------------- programs */

u32 vkgl_program(void) {
    if (s.program_count + 1 == MAX_PROGRAMS) fail("vkgl: too many programs");
    Program *p = &s.programs[++s.program_count];
    for (u32 i = 0; i < 32; i++) p->push_offset[i] = NO_UNIFORM;
    return s.program_count;
}

/* Adds a stage, read for the descriptor bindings it uses and whether it takes vertex attributes. */
void vkgl_stage(u32 program, const Spirv *spirv, ShaderStage stage) {
    Program *p = &s.programs[program];
    const u32 *words = spirv->words;
    u32 bound = words[3];
    static u32 sets[1 << 16], bindings[1 << 16], locations[1 << 16], inputs[1 << 16];
    if (bound > (1u << 16)) fail("vkgl: SPIR-V module too large");
    for (u32 i = 0; i < bound; i++) sets[i] = ~0u, bindings[i] = 0, locations[i] = 0, inputs[i] = 0;
    for (u32 w = 5; w < spirv->word_count; w += words[w] >> 16) {
        u32 opcode = words[w] & 0xFFFF;
        if (opcode == 71 /* OpDecorate */ && words[w + 2] == 34 /* DescriptorSet */) sets[words[w + 1]] = words[w + 3];
        if (opcode == 71 && words[w + 2] == 33 /* Binding */) bindings[words[w + 1]] = words[w + 3];
        if (opcode == 71 && words[w + 2] == 30 /* Location */) locations[words[w + 1]] = 1;
        if (opcode == 59 /* OpVariable */ && words[w + 3] == 1 /* Input */) inputs[words[w + 2]] = 1;
    }
    for (u32 id = 0; id < bound; id++) {
        if (stage == STAGE_VERTEX && inputs[id] && locations[id]) p->has_vertex_input = 1;
        if (sets[id] == ~0u) continue;
        u32 set = sets[id], found = 0;
        for (u32 i = 0; i < p->binding_count[set]; i++) found |= p->bindings[set][i] == bindings[id];
        if (!found) p->bindings[set][p->binding_count[set]++] = bindings[id];
    }
    for (u32 i = 0; i < 32; i++)
        if (spirv->uniform_offset[i] != NO_UNIFORM) p->push_offset[i] = spirv->uniform_offset[i];
    if (spirv->push_constant_size > p->push_size) p->push_size = spirv->push_constant_size;
    if (p->push_size > sizeof p->push) fail("vkgl: too many loose uniforms");

    ShaderModuleCreateInfo info = { 16, 0, 0, (u64)spirv->word_count * 4, words };
    check(vk.CreateShaderModule(s.device, &info, 0, &p->modules[stage == STAGE_FRAGMENT]), "vkCreateShaderModule");
    if (stage == STAGE_COMPUTE) {
        p->compute = 1;
        create_layout(p);
        ComputePipelineCreateInfo pipeline = { 29, 0, 0, { 18, 0, 0, COMPUTE, p->modules[0], "main", 0 }, p->layout, 0, -1 };
        check(vk.CreateComputePipelines(s.device, 0, 1, &pipeline, 0, &p->compute_pipeline), "vkCreateComputePipelines");
    }
    if (stage == STAGE_FRAGMENT) create_layout(p);
}

/* ---------------------------------------------------------------- the OpenGL calls */

static void generate(i32 count, u32 *ids, u32 *counter, u32 limit) {
    for (i32 i = 0; i < count; i++) {
        if (*counter + 1 >= limit) fail("vkgl: too many objects of one kind");
        ids[i] = ++*counter;
    }
}

static const u8 *get_string(u32 name) { (void)name; return (const u8 *)"Vulkan (our own SPIR-V)"; }
static void gen_queries(i32 count, u32 *ids) { generate(count, ids, &s.query_count, 65); }
static void query_counter(u32 id, u32 target) {
    (void)target;
    if (s.queries_need_reset) {   /* once the last set has been read; a reset cannot go inside a render pass */
        end_pass();
        vk.CmdResetQueryPool(s.commands, s.queries, 0, 64);
        s.queries_need_reset = 0;
    }
    vk.CmdWriteTimestamp(s.commands, 0x2000 /* bottom of pipe */, s.queries, id - 1);
}
static void get_query(u32 id, u32 name, u64 *result) {   /* in nanoseconds, as OpenGL gives them */
    (void)name;
    u64 ticks;
    check(vk.GetQueryPoolResults(s.device, s.queries, id - 1, 1, 8, &ticks, 8, 1 | 2 /* 64-bit, wait */), "vkGetQueryPoolResults");
    *result = (u64)((double)ticks * s.timestamp_period);
    s.queries_need_reset = 1;
}

static u32 *capability(u32 what) {
    switch (what) {
    case GL_DEPTH_TEST: return &s.depth_test;
    case GL_BLEND: return &s.blend;
    case GL_POLYGON_OFFSET_FILL: return &s.polygon_offset;
    }
    return 0;   /* seamless cube maps and program point size are always on in Vulkan */
}
static void enable(u32 what) { u32 *c = capability(what); if (c) *c = 1; }
static void disable(u32 what) { u32 *c = capability(what); if (c) *c = 0; }

static void gen_framebuffers(i32 count, u32 *ids) { generate(count, ids, &s.framebuffer_count, MAX_FRAMEBUFFERS); }
static void bind_framebuffer(u32 target, u32 id) { (void)target, s.framebuffer = id; }
static void framebuffer_attach(u32 attachment, u32 texture, u32 level, u32 layer) {
    Attachment a = { texture, level, layer };
    if (attachment == GL_DEPTH_ATTACHMENT) bound_framebuffer()->depth = a;
    else bound_framebuffer()->colors[attachment - GL_COLOR_ATTACHMENT0] = a;
}
static void framebuffer_texture_2d(u32 target, u32 attachment, u32 texture_target, u32 texture, i32 level) {
    (void)target;
    u32 face = texture_target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && texture_target < GL_TEXTURE_CUBE_MAP_POSITIVE_X + 6 ? texture_target - GL_TEXTURE_CUBE_MAP_POSITIVE_X : 0;
    framebuffer_attach(attachment, texture, (u32)level, face);
}
static void framebuffer_texture_layer(u32 target, u32 attachment, u32 texture, i32 level, i32 layer) { (void)target, framebuffer_attach(attachment, texture, (u32)level, (u32)layer); }
static void draw_buffers(i32 count, const u32 *buffers) { (void)count, (void)buffers; }   /* every attached colour is drawn */
static u32 check_framebuffer(u32 target) { (void)target; return GL_FRAMEBUFFER_COMPLETE; }

static void use_program(u32 id) { s.program = id; }
static void gen_vertex_arrays(i32 count, u32 *ids) { for (i32 i = 0; i < count; i++) ids[i] = 1; }
static void bind_vertex_array(u32 id) { (void)id; }   /* the viewer has one */

static void gen_buffers(i32 count, u32 *ids) { generate(count, ids, &s.buffer_count, MAX_BUFFERS); }
static u32 *buffer_target(u32 target) {
    switch (target) {
    case GL_ARRAY_BUFFER: return &s.array_buffer;
    case GL_ELEMENT_ARRAY_BUFFER: return &s.element_buffer;
    case GL_UNIFORM_BUFFER: return &s.uniform_buffer;
    case GL_SHADER_STORAGE_BUFFER: return &s.storage_buffer;
    case GL_PIXEL_PACK_BUFFER: return &s.pack_buffer;
    }
    fail("vkgl: buffer target not supported");
}
static void bind_buffer(u32 target, u32 id) { *buffer_target(target) = id; }
static void buffer_data(u32 target, i64 size, const void *data, u32 usage) {
    (void)usage;
    Buffer *b = &s.buffers[*buffer_target(target)];
    if (b->buffer && b->size != (u64)size) fail("vkgl: a buffer cannot change size");
    if (!b->buffer) {
        Object memory;
        b->size = (u64)size;
        if (target == GL_PIXEL_PACK_BUFFER)   /* the CPU reads it: uncached reads are very slow */
            b->buffer = create_buffer(b->size, 2 /* transfer destination */, MEMORY_HOST_VISIBLE | MEMORY_HOST_COHERENT, MEMORY_HOST_CACHED, &memory, (void **)&b->mapped);
        else
            b->buffer = create_buffer(b->size, 1 | 2 | 0x10 | 0x20 | 0x40 | 0x80 /* transfers, uniform, storage, index, vertex */, MEMORY_DEVICE_LOCAL, 0, &memory, 0);
    }
    if (data) upload(b->buffer, 0, data, b->size);
}
static void buffer_sub_data(u32 target, i64 offset, i64 size, const void *data) { upload(s.buffers[*buffer_target(target)].buffer, (u64)offset, data, (u64)size); }
static void bind_buffer_base(u32 target, u32 index, u32 id) {
    bind_buffer(target, id);
    if (target == GL_UNIFORM_BUFFER) s.uniform_blocks[index] = id;
    else s.storage_blocks[index] = id;
}
static void *map_buffer_range(u32 target, i64 offset, i64 length, u32 access) {
    (void)access;
    submit();
    Buffer *b = &s.buffers[*buffer_target(target)];
    if (b->swap_red_blue) {
        for (u8 *p = b->mapped + offset; p < b->mapped + offset + length; p += 4) {
            u8 red = p[0];
            p[0] = p[2], p[2] = red;
        }
        b->swap_red_blue = 0;
    }
    return b->mapped + offset;
}
static u8 unmap_buffer(u32 target) { (void)target; return 1; }

static void vertex_attrib_pointer(u32 index, i32 size, u32 type, u8 normalized, i32 stride, const void *offset) {
    (void)type, (void)normalized;
    s.vertex_buffer = s.array_buffer, s.vertex_stride = (u32)stride;
    s.attribute_sizes[index] = (u32)size, s.attribute_offsets[index] = (u32)(u64)offset;
    if (index + 1 > s.attribute_count) s.attribute_count = index + 1;
}
static void enable_vertex_attrib_array(u32 index) { (void)index; }

static void set_uniform(i32 location, const void *value, u32 size) {
    Program *p = &s.programs[s.program];
    if (location < 0 || location >= 32 || p->push_offset[location] == NO_UNIFORM) return;   /* unused, as in OpenGL */
    memcpy(p->push + p->push_offset[location], value, size);
}
static void uniform_1i(i32 location, i32 value) { set_uniform(location, &value, 4); }
static void uniform_1ui(i32 location, u32 value) { set_uniform(location, &value, 4); }
static void uniform_1f(i32 location, float value) { set_uniform(location, &value, 4); }
static void uniform_3f(i32 location, float x, float y, float z) { float v[3] = { x, y, z }; set_uniform(location, v, 12); }
static void uniform_4f(i32 location, float x, float y, float z, float w) { float v[4] = { x, y, z, w }; set_uniform(location, v, 16); }
static void uniform_matrix_4fv(i32 location, i32 count, u8 transpose, const float *value) { (void)transpose, set_uniform(location, value, 64 * (u32)count); }

static void viewport(i32 x, i32 y, i32 width, i32 height) { s.viewport = (Viewport){ (float)x, (float)y, (float)width, (float)height, 0, 1 }; }
static void depth_func(u32 function) { s.depth_func = function; }
static void depth_mask(u8 on) { s.depth_write = on; }
static void blend_func(u32 source, u32 destination) { s.blend_source = source, s.blend_destination = destination; }
static void polygon_offset(float factor, float units) { s.polygon_factor = factor, s.polygon_units = units; }
static void clear_color(float r, float g, float b, float a) { s.clear_color[0] = r, s.clear_color[1] = g, s.clear_color[2] = b, s.clear_color[3] = a; }
static void clear_depth(float depth) { s.clear_depth = depth; }
static void clear(u32 mask) {
    begin_pass();
    const Framebuffer *f = bound_framebuffer();
    ClearAttachment clears[5];
    u32 count = 0, width, height;
    if (mask & GL_COLOR_BUFFER_BIT)
        for (u32 i = 0; i < 4 && f->colors[i].texture; i++) {
            clears[count] = (ClearAttachment){ ASPECT_COLOR, i, { { 0 } } };
            memcpy(clears[count++].value.color, s.clear_color, 16);
        }
    if ((mask & GL_DEPTH_BUFFER_BIT) && f->depth.texture) clears[count++] = (ClearAttachment){ ASPECT_DEPTH, 0, { .depth_stencil = { s.clear_depth, 0 } } };
    attachment_size(f, &width, &height);
    ClearRect rect = { { 0, 0, width, height }, 0, 1 };
    if (count) vk.CmdClearAttachments(s.commands, count, clears, 1, &rect);
}

static void draw_arrays(u32 mode, i32 first, i32 count) { draw(mode, (u32)count, 1, (u32)first, 0); }
static void draw_arrays_instanced(u32 mode, i32 first, i32 count, i32 instances) { draw(mode, (u32)count, (u32)instances, (u32)first, 0); }
static void draw_elements(u32 mode, i32 count, u32 type, const void *offset) { (void)type, draw(mode, (u32)count, 1, (u32)((u64)offset / 4), 1); }

static void read_pixels(i32 x, i32 y, i32 width, i32 height, u32 format, u32 type, void *offset) {
    (void)type;
    outside_pass();
    const Attachment *a = &bound_framebuffer()->colors[0];
    Buffer *b = &s.buffers[s.pack_buffer];
    BufferImageCopy copy = { (u64)offset, 0, 0, ASPECT_COLOR, a->level, a->layer, 1, x, y, 0, (u32)width, (u32)height, 1 };
    vk.CmdCopyImageToBuffer(s.commands, s.textures[a->texture].image, GENERAL, b->buffer, 1, &copy);
    b->swap_red_blue = format == GL_BGRA;
}
static void pixel_store(u32 name, i32 value) { (void)name, (void)value; }   /* rows are always packed */

static void gen_textures(i32 count, u32 *ids) { generate(count, ids, &s.texture_count, MAX_TEXTURES); }
static void active_texture(u32 unit) { s.active_unit = unit - GL_TEXTURE0; }
static void bind_texture(u32 target, u32 id) {
    (void)target;   /* a unit holds one texture: the viewer binds each pass's own */
    s.units[s.active_unit] = id, s.last_texture = id;
}
static void tex_storage_2d(u32 target, i32 levels, u32 format, i32 width, i32 height) {
    create_texture(&s.textures[s.last_texture], target, (u32)levels, format, (u32)width, (u32)height, target == GL_TEXTURE_CUBE_MAP ? 6 : 1, 0);
}
static void tex_storage_3d(u32 target, i32 levels, u32 format, i32 width, i32 height, i32 depth) {
    create_texture(&s.textures[s.last_texture], target, (u32)levels, format, (u32)width, (u32)height, (u32)depth, 0);
}
static void copy_image(u32 source, u32 source_target, i32 source_level, i32 sx, i32 sy, i32 sz,
                       u32 destination, u32 destination_target, i32 destination_level, i32 dx, i32 dy, i32 dz, i32 width, i32 height, i32 depth) {
    (void)source_target, (void)destination_target;
    outside_pass();
    const Texture *from = &s.textures[source], *to = &s.textures[destination];
    ImageCopy copy = { { from->aspect, (u32)source_level, (u32)sz, (u32)depth }, { sx, sy, 0 },
                       { to->aspect, (u32)destination_level, (u32)dz, (u32)depth }, { dx, dy, 0 }, { (u32)width, (u32)height, 1 } };
    vk.CmdCopyImage(s.commands, from->image, GENERAL, to->image, GENERAL, 1, &copy);
}
static void tex_sub_image_2d(u32 target, i32 level, i32 x, i32 y, i32 width, i32 height, u32 format, u32 type, const void *pixels) {
    (void)target, (void)format, (void)type;   /* always RGBA bytes */
    outside_pass();
    const Texture *t = &s.textures[s.last_texture];
    BufferImageCopy copy = { 0, 0, 0, ASPECT_COLOR, (u32)level, 0, 1, x, y, 0, (u32)width, (u32)height, 1 };
    vk.CmdCopyBufferToImage(s.commands, staged(pixels, (u64)width * (u64)height * 4), t->image, GENERAL, 1, &copy);
}
static void texture_parameter(u32 name, float value) {
    Texture *t = &s.textures[s.last_texture];
    SamplerState *state = &t->sampling;
    switch (name) {
    case GL_TEXTURE_MIN_FILTER: state->min_filter = (u32)value; break;
    case GL_TEXTURE_MAG_FILTER: state->mag_filter = (u32)value; break;
    case GL_TEXTURE_WRAP_S: state->wrap[0] = (u32)value; break;
    case GL_TEXTURE_WRAP_T: state->wrap[1] = (u32)value; break;
    case GL_TEXTURE_WRAP_R: state->wrap[2] = (u32)value; break;
    case GL_TEXTURE_COMPARE_MODE: state->compare = value != 0; break;
    case GL_TEXTURE_MAX_ANISOTROPY: state->anisotropy = value; break;
    case GL_TEXTURE_LOD_BIAS: state->bias = value; break;
    }
    t->sampler = 0;
}
static void tex_parameter_i(u32 target, u32 name, i32 value) { (void)target, texture_parameter(name, (float)value); }
static void tex_parameter_f(u32 target, u32 name, float value) { (void)target, texture_parameter(name, value); }
static void generate_mipmap(u32 target) {
    (void)target;
    const Texture *t = &s.textures[s.last_texture];
    for (u32 level = 1; level < t->levels; level++) {
        outside_pass();
        i32 w = (i32)(t->width >> level), h = (i32)(t->height >> level);
        ImageBlit blit = { { t->aspect, level - 1, 0, t->layers }, { { 0, 0, 0 }, { w * 2, h * 2, 1 } },
                           { t->aspect, level, 0, t->layers }, { { 0, 0, 0 }, { w ? w : 1, h ? h : 1, 1 } } };
        if (!w) blit.source_corners[1][0] = 1;
        if (!h) blit.source_corners[1][1] = 1;
        vk.CmdBlitImage(s.commands, t->image, GENERAL, t->image, GENERAL, 1, &blit, 1 /* linear */);
    }
}
static void bind_image_texture(u32 unit, u32 texture, i32 level, u8 layered, i32 layer, u32 access, u32 format) {
    (void)level, (void)layered, (void)layer, (void)access, (void)format;   /* always level 0 of a one-level 2D texture */
    s.images[unit] = texture;
}
static void dispatch_compute(u32 x, u32 y, u32 z) {
    Program *p = &s.programs[s.program];
    Object sets[4];
    descriptor_sets(p, sets);
    outside_pass();
    vk.CmdBindPipeline(s.commands, 1 /* compute */, p->compute_pipeline);
    bind_program_state(p, 1, sets);
    vk.CmdDispatch(s.commands, x, y, z);
}
static void memory_barrier(u32 bits) { (void)bits; }   /* every pass already waits for the last */
static void finish(void) { submit(); }

static void gen_samplers(i32 count, u32 *ids) { generate(count, ids, &s.sampler_object_count, 8); }
static void sampler_parameter(u32 id, u32 name, i32 value) {
    SamplerState *state = &s.sampler_objects[id];
    if (name == GL_TEXTURE_MIN_FILTER) state->min_filter = (u32)value;
    if (name == GL_TEXTURE_MAG_FILTER) state->mag_filter = (u32)value;
    if (name == GL_TEXTURE_WRAP_S) state->wrap[0] = (u32)value;
    if (name == GL_TEXTURE_WRAP_T) state->wrap[1] = (u32)value;
}
static void bind_sampler(u32 unit, u32 id) { s.unit_samplers[unit] = id; }

static void unsupported(void) { fail("vkgl: the viewer called an OpenGL function this layer does not have"); }

/* The viewer's gl_export_texture: the texture made again in memory the desktop can show directly.
   ponytail: the first image is left behind, once per shown buffer. */
int vkgl_export_texture(u32 texture, GpuBuffer *buffer) {
    Texture *t = &s.textures[texture];
    if (t->format != 37 /* R8G8B8A8_UNORM */ || t->levels != 1) fail("vkgl: only one-level RGBA8 textures can be shown");
    create_texture(t, t->target, 1, GL_RGBA8, t->width, t->height, 1, buffer);
    return 1;
}

/* ---------------------------------------------------------------- start and stop */

static void choose_device(int validate) {
    ApplicationInfo application = { 0, 0, "Scratch Engine", 1, "Scratch Engine", 1, 1u << 22 | 1u << 12 /* 1.1 */ };
    DebugMessengerCreateInfo messenger = { 1000128004, 0, 0, 0x100 | 0x1000 /* warnings, errors */, 1 | 2 | 4, report_message, 0 };
    const char *layer = "VK_LAYER_KHRONOS_validation", *extension = "VK_EXT_debug_utils";
    InstanceCreateInfo info = { 1, validate ? &messenger : 0, 0, &application, (u32)validate, &layer, (u32)validate, &extension };
    i32 (*create)(const InstanceCreateInfo *, const void *, Handle *) =
        (i32 (*)(const InstanceCreateInfo *, const void *, Handle *))vkGetInstanceProcAddr(0, "vkCreateInstance");
    check(create(&info, 0, &s.instance), "vkCreateInstance");
#define LOAD_VK(result, name, parameters) \
    if (!(vk.name = (result (*) parameters)vkGetInstanceProcAddr(s.instance, "vk" #name))) fail("Vulkan function missing: vk" #name);
    VKGL_FUNCTIONS(LOAD_VK)
    if (validate) {   /* an extension's function, there only when the extension was asked for */
        i32 (*create_messenger)(Handle, const DebugMessengerCreateInfo *, const void *, Object *) =
            (i32 (*)(Handle, const DebugMessengerCreateInfo *, const void *, Object *))vkGetInstanceProcAddr(s.instance, "vkCreateDebugUtilsMessengerEXT");
        check(create_messenger(s.instance, &messenger, 0, &s.messenger), "vkCreateDebugUtilsMessengerEXT");
    }

    Handle devices[8];
    u32 count = 8;
    vk.EnumeratePhysicalDevices(s.instance, &count, devices);
    for (u32 d = 0; d < count && !s.physical; d++) {
        QueueFamilyProperties families[16];
        u32 family_count = 16;
        vk.GetPhysicalDeviceQueueFamilyProperties(devices[d], &family_count, families);
        for (u32 f = 0; f < family_count && !s.physical; f++)
            if ((families[f].flags & 3) == 3 /* graphics and compute */) s.physical = devices[d], s.family = f;
    }
    if (!s.physical) fail("Vulkan: no GPU with graphics and compute");
    u64 properties[128];
    vk.GetPhysicalDeviceProperties(s.physical, properties);
    print("Vulkan device: ");
    print((const char *)properties + 20);
    print("\n");
    /* VkPhysicalDeviceProperties: the device's limits start at byte 296; timestampPeriod is 424 into them */
    memcpy(&s.timestamp_period, (const u8 *)properties + 296 + 424, 4);
    vk.GetPhysicalDeviceMemoryProperties(s.physical, &s.memory);
}

int vkgl_start(int validate) {
    choose_device(validate);
    u32 features[55] = { 0 };
    /* cube arrays, anisotropic filtering, stores from any stage, extended image formats */
    features[2] = features[19] = features[25] = features[26] = features[29] = 1;
    float priority = 1;
    QueueCreateInfo queue = { 2, 0, 0, s.family, 1, &priority };
    const char *extensions[2] = { "VK_KHR_external_memory_fd", "VK_EXT_external_memory_dma_buf" };   /* to hand frames to the desktop */
    DeviceCreateInfo device = { 3, 0, 0, 1, &queue, 0, 0, 2, extensions, features };
    check(vk.CreateDevice(s.physical, &device, 0, &s.device), "vkCreateDevice");
    vk.GetDeviceQueue(s.device, s.family, 0, &s.queue);

    CommandPoolCreateInfo pool = { 39, 0, 2 /* resettable buffers */, s.family };
    check(vk.CreateCommandPool(s.device, &pool, 0, &s.command_pool), "vkCreateCommandPool");
    CommandBufferAllocateInfo buffer = { 40, 0, s.command_pool, 0 /* primary */, 1 };
    check(vk.AllocateCommandBuffers(s.device, &buffer, &s.commands), "vkAllocateCommandBuffers");
    FenceCreateInfo fence = { 8, 0, 0 };
    check(vk.CreateFence(s.device, &fence, 0, &s.fence), "vkCreateFence");
    PoolSize sizes[4] = { { 6, 4096 }, { 1, 32768 }, { 3, 4096 }, { 7, 16384 } };
    DescriptorPoolCreateInfo descriptors = { 33, 0, 0, 8192, 4, sizes };
    check(vk.CreateDescriptorPool(s.device, &descriptors, 0, &s.descriptor_pool), "vkCreateDescriptorPool");
    QueryPoolCreateInfo queries = { 11, 0, 0, 2 /* timestamps */, 64, 0 };
    check(vk.CreateQueryPool(s.device, &queries, 0, &s.queries), "vkCreateQueryPool");
    s.queries_need_reset = 1;
    begin_commands();

    s.depth_func = GL_LESS, s.depth_write = 1, s.clear_depth = 1;
    s.blend_source = GL_ONE, s.blend_destination = 0;
#define UNSUPPORTED(result, name, parameters) gl.name = (result (*) parameters)(void (*)(void))unsupported;
    GL_FUNCTIONS(UNSUPPORTED)
    gl.GetString = get_string, gl.GenQueries = gen_queries, gl.QueryCounter = query_counter, gl.GetQueryObjectui64v = get_query;
    gl.Enable = enable, gl.Disable = disable;
    gl.GenFramebuffers = gen_framebuffers, gl.BindFramebuffer = bind_framebuffer, gl.FramebufferTexture2D = framebuffer_texture_2d;
    gl.FramebufferTextureLayer = framebuffer_texture_layer, gl.DrawBuffers = draw_buffers, gl.CheckFramebufferStatus = check_framebuffer;
    gl.UseProgram = use_program, gl.GenVertexArrays = gen_vertex_arrays, gl.BindVertexArray = bind_vertex_array;
    gl.GenBuffers = gen_buffers, gl.BindBuffer = bind_buffer, gl.BufferData = buffer_data, gl.BufferSubData = buffer_sub_data;
    gl.BindBufferBase = bind_buffer_base, gl.MapBufferRange = map_buffer_range, gl.UnmapBuffer = unmap_buffer;
    gl.VertexAttribPointer = vertex_attrib_pointer, gl.EnableVertexAttribArray = enable_vertex_attrib_array;
    gl.Uniform1i = uniform_1i, gl.Uniform1ui = uniform_1ui, gl.Uniform1f = uniform_1f, gl.Uniform3f = uniform_3f;
    gl.Uniform4f = uniform_4f, gl.UniformMatrix4fv = uniform_matrix_4fv;
    gl.Viewport = viewport, gl.DepthFunc = depth_func, gl.DepthMask = depth_mask, gl.BlendFunc = blend_func;
    gl.PolygonOffset = polygon_offset, gl.ClearColor = clear_color, gl.ClearDepthf = clear_depth, gl.Clear = clear;
    gl.DrawArrays = draw_arrays, gl.DrawArraysInstanced = draw_arrays_instanced, gl.DrawElements = draw_elements;
    gl.ReadPixels = read_pixels, gl.PixelStorei = pixel_store;
    gl.GenTextures = gen_textures, gl.ActiveTexture = active_texture, gl.BindTexture = bind_texture;
    gl.TexStorage2D = tex_storage_2d, gl.TexStorage3D = tex_storage_3d, gl.CopyImageSubData = copy_image;
    gl.TexSubImage2D = tex_sub_image_2d, gl.TexParameteri = tex_parameter_i, gl.TexParameterf = tex_parameter_f;
    gl.GenerateMipmap = generate_mipmap, gl.BindImageTexture = bind_image_texture, gl.DispatchCompute = dispatch_compute;
    gl.MemoryBarrier = memory_barrier, gl.Finish = finish, gl.Flush = finish;
    gl.GenSamplers = gen_samplers, gl.SamplerParameteri = sampler_parameter, gl.BindSampler = bind_sampler;
    return 1;
}

void vkgl_stop(void) {
    submit();
    vk.DeviceWaitIdle(s.device);   /* ponytail: the process ends next, which frees the rest */
}
