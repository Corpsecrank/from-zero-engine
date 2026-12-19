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

typedef enum { CLIP_VULKAN, CLIP_OPENGL } ClipConvention;

typedef struct {
    const char *name;
    int (*start)(int validate);                  /* 0 when this API or GPU is unavailable */
    void (*draw)(const Frame *frame, u32 *pixels);   /* RENDER_W x RENDER_H, 0xRRGGBB */
    u32 (*stop)(void);                           /* returns how many validation messages were reported */
} Backend;

extern u32 textures[TEXTURE_COUNT][TEXTURE_TEXELS];

void *memcpy(void *destination, const void *source, u64 count);

void print(const char *text);
void print_number(u64 value);
void __attribute__((noreturn)) fail(const char *reason);
u64 text_length(const char *text);
int text_equal(const char *a, const char *b);
/* Column-major 4x4 matrices taking world or screen-space vertices to clip space. */
void frame_matrices(const Frame *frame, ClipConvention convention, float world[16], float screen[16]);

#endif
