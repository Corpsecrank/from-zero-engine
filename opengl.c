/* OpenGL 4.3 backend. No GL headers or loader library: the few EGL entry points
   come from the system's EGL driver library, and every GL function is fetched
   by name through eglGetProcAddress. It uses a headless (surfaceless) context,
   renders into its own framebuffer and reads the frame back. The shaders are
   GLSL source text, compiled by the driver as OpenGL requires. */

#include "engine.h"

typedef void *EGLDisplay, *EGLContext;
extern EGLDisplay eglGetPlatformDisplay(u32 platform, void *native_display, const i64 *attributes);
extern u32 eglInitialize(EGLDisplay display, i32 *major, i32 *minor);
extern u32 eglBindAPI(u32 api);
extern EGLContext eglCreateContext(EGLDisplay display, void *config, EGLContext share, const i32 *attributes);
extern u32 eglMakeCurrent(EGLDisplay display, void *draw, void *read, EGLContext context);
extern u32 eglDestroyContext(EGLDisplay display, EGLContext context);
extern u32 eglTerminate(EGLDisplay display);
extern void (*eglGetProcAddress(const char *name))(void);

typedef void (*DebugCallback)(u32 source, u32 type, u32 id, u32 severity, i32 length, const char *message, const void *user);

#define GL_FUNCTIONS(X) \
    X(const u8 *, GetString, (u32)) \
    X(void, DebugMessageCallback, (DebugCallback, const void *)) \
    X(void, Enable, (u32)) \
    X(void, GenFramebuffers, (i32, u32 *)) \
    X(void, BindFramebuffer, (u32, u32)) \
    X(void, DeleteFramebuffers, (i32, const u32 *)) \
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
    X(void, VertexAttribPointer, (u32, i32, u32, u8, i32, const void *)) \
    X(void, VertexAttribIPointer, (u32, i32, u32, i32, const void *)) \
    X(void, EnableVertexAttribArray, (u32)) \
    X(void, UniformMatrix4fv, (i32, i32, u8, const float *)) \
    X(void, Viewport, (i32, i32, i32, i32)) \
    X(void, DepthFunc, (u32)) \
    X(void, ClearColor, (float, float, float, float)) \
    X(void, ClearDepthf, (float)) \
    X(void, Clear, (u32)) \
    X(void, DrawArrays, (u32, i32, i32)) \
    X(void, ReadPixels, (i32, i32, i32, i32, u32, u32, void *))

#define DECLARE_FUNCTION(result, name, parameters) result (*name) parameters;
static struct { GL_FUNCTIONS(DECLARE_FUNCTION) } gl;

enum {
    GL_TRIANGLES = 4, GL_LEQUAL = 0x0203, GL_CULL_FACE = 0x0B44, GL_DEPTH_TEST = 0x0B71, GL_RENDERER = 0x1F01,
    GL_UNSIGNED_BYTE = 0x1401, GL_UNSIGNED_INT = 0x1405, GL_FLOAT = 0x1406, GL_RGBA8 = 0x8058, GL_BGRA = 0x80E1,
    GL_DEBUG_OUTPUT_SYNCHRONOUS = 0x8242, GL_DEBUG_SEVERITY_NOTIFICATION = 0x826B, GL_ARRAY_BUFFER = 0x8892,
    GL_STREAM_DRAW = 0x88E0, GL_STATIC_DRAW = 0x88E4, GL_FRAGMENT_SHADER = 0x8B30, GL_VERTEX_SHADER = 0x8B31,
    GL_COMPILE_STATUS = 0x8B81, GL_LINK_STATUS = 0x8B82, GL_DEPTH_COMPONENT32F = 0x8CAC,
    GL_FRAMEBUFFER_COMPLETE = 0x8CD5, GL_COLOR_ATTACHMENT0 = 0x8CE0, GL_DEPTH_ATTACHMENT = 0x8D00,
    GL_FRAMEBUFFER = 0x8D40, GL_RENDERBUFFER = 0x8D41, GL_SHADER_STORAGE_BUFFER = 0x90D2, GL_DEBUG_OUTPUT = 0x92E0,
    GL_COLOR_BUFFER_BIT = 0x4000, GL_DEPTH_BUFFER_BIT = 0x100
};

#define TEXT(...) #__VA_ARGS__
#define EXPAND(...) TEXT(__VA_ARGS__)

static const char *const vertex_source =
    "#version 430 core\n"
    "layout(location = 0) uniform mat4 transform;\n"
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 1) in vec3 surface;\n"
    "layout(location = 2) in uvec2 kind_color;\n"
    "layout(location = 0) out vec3 out_surface;\n"
    "layout(location = 1) flat out uvec2 out_kind_color;\n"
    "void main() {\n"
    "    gl_Position = transform * vec4(position, 1.0);\n"
    "    out_surface = surface;\n"
    "    out_kind_color = kind_color;\n"
    "}\n";

/* The same arithmetic as the software rasterizer's shade() and the SPIR-V shader. */
static const char *const fragment_source =
    "#version 430 core\n"
    "layout(std430, binding = 0) readonly buffer Texels { uint texels[]; };\n"
    "layout(location = 0) in vec3 surface;\n"
    "layout(location = 1) flat in uvec2 kind_color;\n"
    "layout(location = 0) out vec4 color;\n"
    "vec3 rgb(uint c) { return vec3((c >> 16) & 255u, (c >> 8) & 255u, c & 255u); }\n"
    "void main() {\n"
    "    float z = 1.0 / gl_FragCoord.w;\n"
    "    float fog = clamp((z - " EXPAND(FOG_START) ") * (1.0 / (" EXPAND(FOG_END) " - " EXPAND(FOG_START) ")), 0.0, 1.0);\n"
    "    ivec2 t = ivec2(surface.xy * float(" EXPAND(TEXTURE_SIZE) ")) & (" EXPAND(TEXTURE_SIZE) " - 1);\n"
    "    uint index = (kind_color.x & 3u) * uint(" EXPAND(TEXTURE_TEXELS) ") + uint(t.y * " EXPAND(TEXTURE_SIZE) " + t.x);\n"
    "    vec3 lit = floor(clamp(rgb(texels[index]) * ((1.0 - fog) * surface.z) + vec3(" EXPAND(HORIZON_RGB) ") * fog, 0.0, 255.0));\n"
    "    color = vec4((kind_color.x == " EXPAND(KIND_SOLID) "u ? rgb(kind_color.y) : lit) * (1.0 / 255.0), 1.0);\n"
    "}\n";

static struct {
    EGLDisplay display;
    EGLContext context;
    u32 framebuffer, renderbuffers[2], program, vertex_array, buffers[2], messages;
} state;

static u32 readback[RENDER_W * RENDER_H];

static void report_message(u32 source, u32 type, u32 id, u32 severity, i32 length, const char *message, const void *user) {
    (void)source, (void)type, (void)id, (void)length, (void)user;
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION) return;   /* informational, not a problem */
    state.messages++;
    print("[opengl debug] ");
    print(message);
    print("\n");
}

static u32 compile(u32 kind, const char *source) {
    u32 shader = gl.CreateShader(kind);
    gl.ShaderSource(shader, 1, &source, 0);
    gl.CompileShader(shader);
    i32 compiled;
    gl.GetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (!compiled) {
        char log[2048];
        gl.GetShaderInfoLog(shader, sizeof log, 0, log);
        print(log);
        fail("OpenGL shader did not compile");
    }
    return shader;
}

static void create_program(void) {
    u32 vertex = compile(GL_VERTEX_SHADER, vertex_source), fragment = compile(GL_FRAGMENT_SHADER, fragment_source);
    state.program = gl.CreateProgram();
    gl.AttachShader(state.program, vertex);
    gl.AttachShader(state.program, fragment);
    gl.LinkProgram(state.program);
    gl.DeleteShader(vertex);
    gl.DeleteShader(fragment);
    i32 linked;
    gl.GetProgramiv(state.program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[2048];
        gl.GetProgramInfoLog(state.program, sizeof log, 0, log);
        print(log);
        fail("OpenGL program did not link");
    }
    gl.UseProgram(state.program);
}

static void create_framebuffer(void) {
    gl.GenFramebuffers(1, &state.framebuffer);
    gl.BindFramebuffer(GL_FRAMEBUFFER, state.framebuffer);
    gl.GenRenderbuffers(2, state.renderbuffers);
    u32 formats[2] = { GL_RGBA8, GL_DEPTH_COMPONENT32F }, attachments[2] = { GL_COLOR_ATTACHMENT0, GL_DEPTH_ATTACHMENT };
    for (int i = 0; i < 2; i++) {
        gl.BindRenderbuffer(GL_RENDERBUFFER, state.renderbuffers[i]);
        gl.RenderbufferStorage(GL_RENDERBUFFER, formats[i], RENDER_W, RENDER_H);
        gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, attachments[i], GL_RENDERBUFFER, state.renderbuffers[i]);
    }
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) fail("OpenGL framebuffer is incomplete");
}

static void create_buffers(void) {
    gl.GenVertexArrays(1, &state.vertex_array);
    gl.BindVertexArray(state.vertex_array);
    gl.GenBuffers(2, state.buffers);
    gl.BindBuffer(GL_ARRAY_BUFFER, state.buffers[0]);
    gl.BufferData(GL_ARRAY_BUFFER, sizeof(Vertex) * MAX_VERTICES, 0, GL_STREAM_DRAW);
    gl.VertexAttribPointer(0, 3, GL_FLOAT, 0, sizeof(Vertex), (const void *)0);      /* x, y, z */
    gl.VertexAttribPointer(1, 3, GL_FLOAT, 0, sizeof(Vertex), (const void *)12);     /* u, v, light */
    gl.VertexAttribIPointer(2, 2, GL_UNSIGNED_INT, sizeof(Vertex), (const void *)24);  /* kind, colour */
    for (u32 i = 0; i < 3; i++) gl.EnableVertexAttribArray(i);

    gl.BindBuffer(GL_SHADER_STORAGE_BUFFER, state.buffers[1]);
    gl.BufferData(GL_SHADER_STORAGE_BUFFER, sizeof textures, textures, GL_STATIC_DRAW);
    gl.BindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, state.buffers[1]);
}

static int opengl_start(int validate) {
    state = (__typeof__(state)){ 0 };
    state.display = eglGetPlatformDisplay(0x31DD /* EGL_PLATFORM_SURFACELESS_MESA */, 0, 0);
    if (!state.display || !eglInitialize(state.display, 0, 0) || !eglBindAPI(0x30A2 /* EGL_OPENGL_API */)) {
        print("OpenGL: no headless EGL display available\n");
        return 0;
    }
    const i32 attributes[] = { 0x3098, 4, 0x30FB, 3,      /* version 4.3 */
                               0x30FD, 1,                 /* core profile */
                               0x31B0, validate ? 1 : 0,  /* debug context */
                               0x3038 };
    state.context = eglCreateContext(state.display, 0 /* no config */, 0, attributes);
    if (!state.context || !eglMakeCurrent(state.display, 0, 0, state.context)) {
        print("OpenGL: could not create a 4.3 core context\n");
        eglTerminate(state.display);
        return 0;
    }

#define LOAD_FUNCTION(result, name, parameters) \
    if (!(gl.name = (result (*) parameters)eglGetProcAddress("gl" #name))) fail("OpenGL function missing: gl" #name);
    GL_FUNCTIONS(LOAD_FUNCTION)

    print("OpenGL device: ");
    print((const char *)gl.GetString(GL_RENDERER));
    print("\n");
    if (validate) {
        gl.Enable(GL_DEBUG_OUTPUT);
        gl.Enable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        gl.DebugMessageCallback(report_message, 0);
    }
    create_framebuffer();
    create_program();
    create_buffers();
    gl.Viewport(0, 0, RENDER_W, RENDER_H);
    gl.Enable(GL_DEPTH_TEST);
    gl.DepthFunc(GL_LEQUAL);
    gl.Enable(GL_CULL_FACE);   /* back faces, counter-clockwise in front: GL's defaults */
    return 1;
}

static void opengl_draw(const Frame *frame, u32 *pixels) {
    u32 total = frame->sky_count + frame->world_count + frame->hud_count;
    gl.BufferSubData(GL_ARRAY_BUFFER, 0, (i64)(total * sizeof(Vertex)), frame->vertex);
    float world[16], screen[16];
    frame_matrices(frame, CLIP_OPENGL, world, screen);

    gl.ClearColor(0, 0, 0, 1);
    gl.ClearDepthf(1);
    gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    const float *matrix[3] = { screen, world, screen };
    u32 counts[3] = { frame->sky_count, frame->world_count, frame->hud_count }, first = 0;
    for (int run = 0; run < 3; run++) {   /* sky, world, HUD */
        gl.UniformMatrix4fv(0, 1, 0, matrix[run]);
        if (counts[run]) gl.DrawArrays(GL_TRIANGLES, (i32)first, (i32)counts[run]);
        first += counts[run];
    }

    gl.ReadPixels(0, 0, RENDER_W, RENDER_H, GL_BGRA, GL_UNSIGNED_BYTE, readback);
    for (int y = 0; y < RENDER_H; y++)   /* OpenGL rows run bottom to top */
        for (int x = 0; x < RENDER_W; x++) pixels[y * RENDER_W + x] = readback[(RENDER_H - 1 - y) * RENDER_W + x] & 0xFFFFFF;
}

static u32 opengl_stop(void) {
    gl.DeleteBuffers(2, state.buffers);
    gl.DeleteVertexArrays(1, &state.vertex_array);
    gl.DeleteProgram(state.program);
    gl.DeleteRenderbuffers(2, state.renderbuffers);
    gl.DeleteFramebuffers(1, &state.framebuffer);
    eglMakeCurrent(state.display, 0, 0, 0);
    eglDestroyContext(state.display, state.context);
    eglTerminate(state.display);
    return state.messages;
}

const Backend opengl_backend = { "OpenGL", opengl_start, opengl_draw, opengl_stop };
