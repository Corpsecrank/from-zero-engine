/* Shared between the engine core and its rendering backends. No system headers. */
#ifndef ENGINE_H
#define ENGINE_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int i32;
typedef short i16;
typedef unsigned long long u64;
typedef long long i64;

#define RENDER_W 640
#define RENDER_H 360
#define FOCAL (RENDER_W * 0.6f)
#define NEAR_PLANE 0.05f
#define FOG_START 18.0f
#define FOG_END 75.0f
#define TEXTURE_BITS 6
#define TEXTURE_SIZE (1 << TEXTURE_BITS)
#define TEXTURE_TEXELS (TEXTURE_SIZE * TEXTURE_SIZE)
#define TEXTURE_COUNT 4
#define HORIZON_RGB 200, 214, 230   /* fog and lower sky colour */
#define KIND_SOLID 4   /* vertex kinds 0..3 pick a texture; this one is a flat colour */
#define MAX_VERTICES 65536

/* Every backend receives exactly this. 32 bytes, read directly as GPU vertex data. */
typedef struct {
    float x, y, z;   /* world space, or pixel x, y and depth (0 near, 1 far) for screen-space vertices */
    float u, v, light;
    u32 kind, color;
} Vertex;

/* Vertices come in three runs drawn in order: sky (screen space), world, HUD (screen space). */
typedef struct {
    Vertex vertex[MAX_VERTICES];
    u32 sky_count, world_count, hud_count;
    float camera_x, camera_y, camera_z, cos_yaw, sin_yaw, cos_pitch, sin_pitch;
} Frame;

/* Vulkan: y down, depth 0..1.  OpenGL: y up, depth -1..1.  Direct3D and Metal: y up, depth 0..1. */
typedef enum { CLIP_VULKAN, CLIP_OPENGL, CLIP_DIRECT3D } ClipConvention;

typedef struct {
    const char *name;
    int (*start)(int validate);                  /* 0 when this API or GPU is unavailable */
    void (*draw)(const Frame *frame, u32 *pixels);   /* RENDER_W x RENDER_H, 0xRRGGBB */
    u32 (*stop)(void);                           /* validation messages reported, or VALIDATION_UNAVAILABLE */
} Backend;

#define VALIDATION_UNAVAILABLE 0xFFFFFFFFu   /* this machine has no validation layer for the API */

/* Key codes follow Linux evdev numbering; other platforms translate to them. */
enum { KEY_ESC = 1, KEY_1 = 2 /* to KEY_9 = 10 */, KEY_Q = 16, KEY_W = 17, KEY_E = 18, KEY_A = 30, KEY_S = 31, KEY_D = 32, KEY_F = 33, KEY_G = 34, KEY_H = 35, KEY_SHIFT = 42,
       KEY_TAB = 15, KEY_SPACE = 57, KEY_F1 = 59, KEY_F12 = 88, KEY_UP = 103, KEY_LEFT = 105, KEY_RIGHT = 106, KEY_DOWN = 108 };

typedef struct {
    u8 down[256];
    int screenshot_requested, quit_requested;
    float look_x, look_y;   /* pointer movement while dragging, in window pixels */
    float pointer_x, pointer_y;   /* where the pointer is, in window pixels */
    u8 buttons[3];                /* left, right, middle */
} Input;

extern Input input;
extern u32 textures[TEXTURE_COUNT][TEXTURE_TEXELS];

/* Supplied by the platform layer (linux.c, windows.c, macos.c). */
void write_output(int to_error, const char *text, u64 length);
int write_file(const char *path, const u8 *bytes, u64 count);
double now_seconds(void);
void __attribute__((noreturn)) exit_program(int code);
void window_open(const char *title, u32 width, u32 height);
int window_wait(void);                 /* 0 once the player has quit */
void window_present(const u32 *pixels, u32 width, u32 height);   /* window size must be a whole multiple */

/* Linux only: show GPU images directly, with no copy through the CPU (linux-dmabuf). */
typedef struct { int fd; u32 fourcc, stride, offset; u64 modifier; } GpuBuffer;
void window_fullscreen(void);                         /* call right after window_open */
int window_add_gpu_buffer(const GpuBuffer *buffer);   /* its index, or -1 if the desktop cannot take GPU buffers */
int window_free_buffer(void);                         /* one the desktop is not showing; there is one after window_wait */
void window_present_gpu(int index);

/* Sound out, as interleaved left and right floats (linux.c). */
int sound_device_open(u32 rate);                           /* 0 when there is no sound server */
u32 sound_device_wanted(void);                             /* frames it can take now */
void sound_device_write(const float *frames, u32 count);
void *read_file(const char *path, u64 *size);   /* Linux only so far, like the scene viewer that needs it */
void *allocate_memory(u64 size);                /* zeroed */
void release_memory(void *memory, u64 size);

/* Supplied by the core (engine.c). */
int engine_main(int argument_count, char **arguments);
void *memcpy(void *destination, const void *source, u64 count);
void *memset(void *destination, int value, u64 count);
void *memmove(void *destination, const void *source, u64 count);
char *append_text(char *out, const char *text);
char *append_number(char *out, u64 value);

void print(const char *text);
void print_number(u64 value);
void __attribute__((noreturn)) fail(const char *reason);
u64 text_length(const char *text);
int text_equal(const char *a, const char *b);
float sine(float angle);
float cosine(float angle);
float square_root(float value);
void save_png(const char *path, const u32 *pixels, u32 width, u32 height);   /* 0xRRGGBB pixels, top row first */
/* Column-major 4x4 matrices taking world or screen-space vertices to clip space. */
void frame_matrices(const Frame *frame, ClipConvention convention, float world[16], float screen[16]);

#endif
