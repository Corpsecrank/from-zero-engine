/* OpenGL 4.3 backend. No GL headers or loader library: the few EGL entry points
   come from the system's EGL driver library, and every GL function is fetched
   by name through eglGetProcAddress. It uses a headless (surfaceless) context,
   renders into its own framebuffer and reads the frame back. The shaders are
   GLSL source text, compiled by the driver as OpenGL requires. */

#include "gl.h"

typedef void *EGLDisplay, *EGLContext;
extern EGLDisplay eglGetPlatformDisplay(u32 platform, void *native_display, const i64 *attributes);
extern u32 eglInitialize(EGLDisplay display, i32 *major, i32 *minor);
extern u32 eglBindAPI(u32 api);
extern EGLContext eglCreateContext(EGLDisplay display, void *config, EGLContext share, const i32 *attributes);
extern u32 eglMakeCurrent(EGLDisplay display, void *draw, void *read, EGLContext context);
extern u32 eglDestroyContext(EGLDisplay display, EGLContext context);
extern u32 eglTerminate(EGLDisplay display);
extern void (*eglGetProcAddress(const char *name))(void);

GlFunctions gl;
u32 gl_debug_messages;
static EGLDisplay display;
static EGLContext context;

static void report_message(u32 source, u32 type, u32 id, u32 severity, i32 length, const char *message, const void *user) {
    (void)source, (void)type, (void)id, (void)length, (void)user;
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION) return;   /* informational, not a problem */
    gl_debug_messages++;
    print("[opengl debug] ");
    print(message);
    print("\n");
}

int gl_context_start(int major, int minor, int debug) {
    gl_debug_messages = 0;
    display = eglGetPlatformDisplay(0x31DD /* EGL_PLATFORM_SURFACELESS_MESA */, 0, 0);
    if (!display || !eglInitialize(display, 0, 0) || !eglBindAPI(0x30A2 /* EGL_OPENGL_API */)) {
        print("OpenGL: no headless EGL display available\n");
        return 0;
    }
    const i32 attributes[] = { 0x3098, major, 0x30FB, minor,   /* version */
                               0x30FD, 1,                      /* core profile */
                               0x31B0, debug ? 1 : 0,          /* debug context */
                               0x3038 };
    context = eglCreateContext(display, 0 /* no config */, 0, attributes);
    if (!context || !eglMakeCurrent(display, 0, 0, context)) {
        print("OpenGL: could not create the context\n");
        eglTerminate(display);
        return 0;
    }

#define LOAD_FUNCTION(result, name, parameters) \
    if (!(gl.name = (result (*) parameters)eglGetProcAddress("gl" #name))) fail("OpenGL function missing: gl" #name);
    GL_FUNCTIONS(LOAD_FUNCTION)

    print("OpenGL device: ");
    print((const char *)gl.GetString(GL_RENDERER));
    print("\n");
    if (debug) {
        gl.Enable(GL_DEBUG_OUTPUT);
        gl.Enable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        gl.DebugMessageCallback(report_message, 0);
    }
    return 1;
}

typedef void *(*CreateImage)(EGLDisplay, EGLContext, u32 target, void *buffer, const i32 *attributes);
typedef u32 (*QueryDmabuf)(EGLDisplay, void *image, i32 *fourcc, i32 *planes, u64 *modifiers);
typedef u32 (*ExportDmabuf)(EGLDisplay, void *image, i32 *fds, i32 *strides, i32 *offsets);

int gl_export_texture(u32 texture, GpuBuffer *buffer) {
    CreateImage create_image = (CreateImage)eglGetProcAddress("eglCreateImageKHR");
    QueryDmabuf query = (QueryDmabuf)eglGetProcAddress("eglExportDMABUFImageQueryMESA");
    ExportDmabuf export_image = (ExportDmabuf)eglGetProcAddress("eglExportDMABUFImageMESA");
    if (!create_image || !query || !export_image) return 0;
    void *image = create_image(display, context, 0x30B1 /* EGL_GL_TEXTURE_2D_KHR */, (void *)(u64)texture, 0);
    i32 fourcc, planes, fd, stride, offset;
    if (!image || !query(display, image, &fourcc, &planes, &buffer->modifier) || planes != 1 ||
        !export_image(display, image, &fd, &stride, &offset)) return 0;
    /* ponytail: the EGL image lives as long as the program */
    buffer->fd = fd;
    buffer->stride = (u32)stride;
    buffer->offset = (u32)offset;
    buffer->fourcc = (u32)fourcc;
    if ((buffer->fourcc & 0xFF) == 'A') buffer->fourcc = (buffer->fourcc & ~0xFFu) | 'X';   /* alpha is not see-through */
    return 1;
}

void gl_context_stop(void) {
    eglMakeCurrent(display, 0, 0, 0);
    eglDestroyContext(display, context);
    eglTerminate(display);
}

u32 gl_shader(u32 kind, u32 part_count, const char *const *parts) {
    u32 shader = gl.CreateShader(kind);
    gl.ShaderSource(shader, (i32)part_count, parts, 0);
    gl.CompileShader(shader);
    i32 compiled;
    gl.GetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (!compiled) {
        static char log[8192];
        gl.GetShaderInfoLog(shader, sizeof log, 0, log);
        for (u32 i = 0; i + 1 < part_count; i++) print(parts[i]);   /* the stage being built */
        print("\n");
        print(log);
        fail("OpenGL shader did not compile");
    }
    return shader;
}

u32 gl_link(u32 first_shader, u32 second_shader) {
    u32 program = gl.CreateProgram();
    gl.AttachShader(program, first_shader);
    if (second_shader) gl.AttachShader(program, second_shader);
    gl.LinkProgram(program);
    gl.DeleteShader(first_shader);
    if (second_shader) gl.DeleteShader(second_shader);
    i32 linked;
    gl.GetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        static char log[8192];
        gl.GetProgramInfoLog(program, sizeof log, 0, log);
        print(log);
        fail("OpenGL program did not link");
    }
    return program;
}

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

static struct { u32 framebuffer, renderbuffers[2], program, vertex_array, buffers[2]; } state;

static u32 readback[RENDER_W * RENDER_H];

static void create_program(void) {
    state.program = gl_link(gl_shader(GL_VERTEX_SHADER, 1, &vertex_source), gl_shader(GL_FRAGMENT_SHADER, 1, &fragment_source));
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
    if (!gl_context_start(4, 3, validate)) return 0;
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
    gl_context_stop();
    return gl_debug_messages;
}

const Backend opengl_backend = { "OpenGL", opengl_start, opengl_draw, opengl_stop };
