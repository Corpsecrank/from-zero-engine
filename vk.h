/* Vulkan API types, declared by hand from the specification: there are no SDK headers.
   Shared by the test-frame backend (vulkan.c) and the scene viewer's Vulkan layer (vkgl.c). */
#ifndef VK_H
#define VK_H

#include "engine.h"

typedef void *Handle;   /* dispatchable: instance, physical device, device, queue, command buffer */
typedef u64 Object;     /* non-dispatchable: everything else */

typedef struct { u32 type; const void *next; const char *app_name; u32 app_version; const char *engine_name; u32 engine_version; u32 api_version; } ApplicationInfo;
typedef struct { u32 type; const void *next; u32 flags; const ApplicationInfo *application; u32 layer_count; const char *const *layers; u32 extension_count; const char *const *extensions; } InstanceCreateInfo;
typedef struct { u32 type; const void *next; u32 flags; const char *id_name; i32 id_number; const char *message; } DebugCallbackData;
typedef u32 (*MessengerCallback)(u32 severity, u32 types, const DebugCallbackData *data, void *user);
typedef struct { u32 type; const void *next; u32 flags; u32 severities, message_types; MessengerCallback callback; void *user; } DebugMessengerCreateInfo;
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

#endif
