/* OpenGL without headers or a loader library: the functions this engine calls,
   fetched by name from the driver, and the constants it uses. */
#ifndef GL_H
#define GL_H

#include "engine.h"

typedef void (*DebugCallback)(u32 source, u32 type, u32 id, u32 severity, i32 length, const char *message, const void *user);

#define GL_FUNCTIONS(X) \
    X(const u8 *, GetString, (u32)) \
    X(void, GenQueries, (i32, u32 *)) \
    X(void, QueryCounter, (u32, u32)) \
    X(void, GetQueryObjectui64v, (u32, u32, u64 *)) \
    X(void, DebugMessageCallback, (DebugCallback, const void *)) \
    X(void, Enable, (u32)) \
    X(void, Disable, (u32)) \
    X(void, GenFramebuffers, (i32, u32 *)) \
    X(void, BindFramebuffer, (u32, u32)) \
    X(void, DeleteFramebuffers, (i32, const u32 *)) \
    X(void, FramebufferTexture2D, (u32, u32, u32, u32, i32)) \
    X(void, DrawBuffers, (i32, const u32 *)) \
    X(void, GenRenderbuffers, (i32, u32 *)) \
    X(void, BindRenderbuffer, (u32, u32)) \
    X(void, RenderbufferStorage, (u32, u32, i32, i32)) \
    X(void, DeleteRenderbuffers, (i32, const u32 *)) \
    X(void, FramebufferRenderbuffer, (u32, u32, u32, u32)) \
    X(u32, CheckFramebufferStatus, (u32)) \
    X(u32, CreateShader, (u32)) \
    X(void, ShaderSource, (u32, i32, const char *const *, const i32 *)) \
    X(void, CompileShader, (u32)) \
    X(void, GetShaderiv, (u32, u32, i32 *)) \
    X(void, GetShaderInfoLog, (u32, i32, i32 *, char *)) \
    X(void, DeleteShader, (u32)) \
    X(u32, CreateProgram, (void)) \
    X(void, AttachShader, (u32, u32)) \
    X(void, LinkProgram, (u32)) \
    X(void, GetProgramiv, (u32, u32, i32 *)) \
    X(void, GetProgramInfoLog, (u32, i32, i32 *, char *)) \
    X(void, UseProgram, (u32)) \
    X(void, DeleteProgram, (u32)) \
    X(void, GenVertexArrays, (i32, u32 *)) \
    X(void, BindVertexArray, (u32)) \
    X(void, DeleteVertexArrays, (i32, const u32 *)) \
    X(void, GenBuffers, (i32, u32 *)) \
    X(void, BindBuffer, (u32, u32)) \
    X(void, BufferData, (u32, i64, const void *, u32)) \
    X(void, BufferSubData, (u32, i64, i64, const void *)) \
    X(void, BindBufferBase, (u32, u32, u32)) \
    X(void, DeleteBuffers, (i32, const u32 *)) \
    X(void *, MapBufferRange, (u32, i64, i64, u32)) \
    X(u8, UnmapBuffer, (u32)) \
    X(void, VertexAttribPointer, (u32, i32, u32, u8, i32, const void *)) \
    X(void, VertexAttribIPointer, (u32, i32, u32, i32, const void *)) \
    X(void, EnableVertexAttribArray, (u32)) \
    X(void, Uniform1i, (i32, i32)) \
    X(void, Uniform1ui, (i32, u32)) \
    X(void, Uniform1f, (i32, float)) \
    X(void, Uniform3f, (i32, float, float, float)) \
    X(void, Uniform4f, (i32, float, float, float, float)) \
    X(void, UniformMatrix4fv, (i32, i32, u8, const float *)) \
    X(void, Viewport, (i32, i32, i32, i32)) \
    X(void, DepthFunc, (u32)) \
    X(void, DepthMask, (u8)) \
    X(void, BlendFunc, (u32, u32)) \
    X(void, PolygonOffset, (float, float)) \
    X(void, ClearColor, (float, float, float, float)) \
    X(void, ClearDepthf, (float)) \
    X(void, Clear, (u32)) \
    X(void, DrawArrays, (u32, i32, i32)) \
    X(void, DrawArraysInstanced, (u32, i32, i32, i32)) \
    X(void, DrawElements, (u32, i32, u32, const void *)) \
    X(void, ReadPixels, (i32, i32, i32, i32, u32, u32, void *)) \
    X(void, PixelStorei, (u32, i32)) \
    X(void, GenTextures, (i32, u32 *)) \
    X(void, DeleteTextures, (i32, const u32 *)) \
    X(void, BindTexture, (u32, u32)) \
    X(void, ActiveTexture, (u32)) \
    X(void, TexStorage2D, (u32, i32, u32, i32, i32)) \
    X(void, TexStorage3D, (u32, i32, u32, i32, i32, i32)) \
    X(void, CopyImageSubData, (u32, u32, i32, i32, i32, i32, u32, u32, i32, i32, i32, i32, i32, i32, i32)) \
    X(void, FramebufferTextureLayer, (u32, u32, u32, i32, i32)) \
    X(void, TexSubImage2D, (u32, i32, i32, i32, i32, i32, u32, u32, const void *)) \
    X(void, TexParameteri, (u32, u32, i32)) \
    X(void, TexParameterf, (u32, u32, float)) \
    X(void, GenerateMipmap, (u32)) \
    X(void, BindImageTexture, (u32, u32, i32, u8, i32, u32, u32)) \
    X(void, DispatchCompute, (u32, u32, u32)) \
    X(void, MemoryBarrier, (u32)) \
    X(void *, FenceSync, (u32, u32)) \
    X(u32, ClientWaitSync, (void *, u32, u64)) \
    X(void, DeleteSync, (void *)) \
    X(void, Finish, (void)) \
    X(void, Flush, (void)) \
    X(void, GenSamplers, (i32, u32 *)) \
    X(void, SamplerParameteri, (u32, u32, i32)) \
    X(void, BindSampler, (u32, u32))

#define DECLARE_FUNCTION(result, name, parameters) result (*name) parameters;
typedef struct { GL_FUNCTIONS(DECLARE_FUNCTION) } GlFunctions;
extern GlFunctions gl;

enum {
    GL_TRIANGLES = 4, GL_ONE = 1, GL_ONE_MINUS_SRC_ALPHA = 0x0303, GL_LESS = 0x0201, GL_EQUAL = 0x0202, GL_LEQUAL = 0x0203, GL_ALWAYS = 0x0207,
    GL_CULL_FACE = 0x0B44, GL_DEPTH_TEST = 0x0B71, GL_BLEND = 0x0BE2, GL_UNPACK_ALIGNMENT = 0x0CF5, GL_PACK_ALIGNMENT = 0x0D05,
    GL_TEXTURE_2D = 0x0DE1, GL_RENDERER = 0x1F01, GL_UNSIGNED_BYTE = 0x1401, GL_UNSIGNED_INT = 0x1405, GL_FLOAT = 0x1406,
    GL_RGBA = 0x1908, GL_RED = 0x1903, GL_NEAREST = 0x2600, GL_LINEAR = 0x2601, GL_LINEAR_MIPMAP_LINEAR = 0x2703,
    GL_TEXTURE_MAG_FILTER = 0x2800, GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_WRAP_S = 0x2802, GL_TEXTURE_WRAP_T = 0x2803,
    GL_REPEAT = 0x2901, GL_POLYGON_OFFSET_FILL = 0x8037, GL_RGBA8 = 0x8058, GL_TEXTURE_WRAP_R = 0x8072,
    GL_BGRA = 0x80E1, GL_CLAMP_TO_EDGE = 0x812F, GL_TEXTURE_MAX_LEVEL = 0x813D, GL_DEBUG_OUTPUT_SYNCHRONOUS = 0x8242,
    GL_DEBUG_SEVERITY_NOTIFICATION = 0x826B, GL_R8 = 0x8229, GL_R16F = 0x822D, GL_R32F = 0x822E, GL_TEXTURE0 = 0x84C0,
    GL_TEXTURE_MAX_ANISOTROPY = 0x84FE, GL_TEXTURE_LOD_BIAS = 0x8501, GL_TEXTURE_CUBE_MAP = 0x8513, GL_TEXTURE_CUBE_MAP_ARRAY = 0x9009, GL_TEXTURE_CUBE_MAP_POSITIVE_X = 0x8515,
    GL_RGBA32F = 0x8814, GL_RGBA16F = 0x881A, GL_TEXTURE_COMPARE_MODE = 0x884C, GL_TEXTURE_COMPARE_FUNC = 0x884D,
    GL_COMPARE_REF_TO_TEXTURE = 0x884E, GL_TEXTURE_CUBE_MAP_SEAMLESS = 0x884F, GL_ARRAY_BUFFER = 0x8892,
    GL_ELEMENT_ARRAY_BUFFER = 0x8893, GL_READ_ONLY = 0x88B8, GL_WRITE_ONLY = 0x88B9, GL_READ_WRITE = 0x88BA,
    GL_STREAM_DRAW = 0x88E0, GL_STREAM_READ = 0x88E1, GL_STATIC_DRAW = 0x88E4, GL_DYNAMIC_DRAW = 0x88E8,
    GL_PIXEL_PACK_BUFFER = 0x88EB, GL_UNIFORM_BUFFER = 0x8A11, GL_FRAGMENT_SHADER = 0x8B30, GL_VERTEX_SHADER = 0x8B31,
    GL_COMPILE_STATUS = 0x8B81, GL_LINK_STATUS = 0x8B82, GL_R11F_G11F_B10F = 0x8C3A, GL_SRGB8_ALPHA8 = 0x8C43,
    GL_DEPTH_COMPONENT32F = 0x8CAC, GL_FRAMEBUFFER_COMPLETE = 0x8CD5, GL_COLOR_ATTACHMENT0 = 0x8CE0,
    GL_DEPTH_ATTACHMENT = 0x8D00, GL_FRAMEBUFFER = 0x8D40, GL_RENDERBUFFER = 0x8D41, GL_SYNC_GPU_COMMANDS_COMPLETE = 0x9117,
    GL_SHADER_STORAGE_BUFFER = 0x90D2, GL_COMPUTE_SHADER = 0x91B9, GL_DEBUG_OUTPUT = 0x92E0,
    GL_MAP_READ_BIT = 0x0001, GL_DEPTH_BUFFER_BIT = 0x0100, GL_COLOR_BUFFER_BIT = 0x4000,
    GL_SHADER_STORAGE_BARRIER_BIT = 0x2000, GL_SHADER_IMAGE_ACCESS_BARRIER_BIT = 0x20, GL_TEXTURE_FETCH_BARRIER_BIT = 0x08, GL_TIMESTAMP = 0x8E28, GL_QUERY_RESULT = 0x8866,
    GL_RG16F = 0x822F, GL_FRAMEBUFFER_SRGB = 0x8DB9, GL_POINTS = 0, GL_PROGRAM_POINT_SIZE = 0x8642, GL_FRAMEBUFFER_BARRIER_BIT = 0x400, GL_ALL_BARRIER_BITS = (i32)0xFFFFFFFF
};

/* opengl.c: a headless context of the given version, with debug output counted when asked */
int gl_context_start(int major, int minor, int debug);
void gl_context_stop(void);
int gl_export_texture(u32 texture, GpuBuffer *buffer);   /* share a GL_RGBA8 texture with the desktop; 0 if the driver cannot */
extern u32 gl_debug_messages;
u32 gl_shader(u32 kind, u32 part_count, const char *const *parts);
u32 gl_link(u32 first_shader, u32 second_shader);   /* second may be 0, for a compute program */

/* vkgl.c: the functions above done with Vulkan, for the scene viewer on --backend vulkan. Programs
   come from our compiler: a program, then its stages, vertex before fragment, or one compute stage. */
#include "shader.h"
int vkgl_start(int validate);
void vkgl_stop(void);
int vkgl_export_texture(u32 texture, GpuBuffer *buffer);   /* as gl_export_texture */
u32 vkgl_program(void);
void vkgl_stage(u32 program, const Spirv *spirv, ShaderStage stage);

#endif
