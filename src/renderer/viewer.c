/* The scene viewer: a deferred, physically based OpenGL renderer for glTF
   scenes. Each frame: sun shadow map (only when the sun moves), G-buffer,
   light probe update (rays traced through a BVH on the GPU), ambient
   occlusion, volumetric fog, lighting, temporal anti-aliasing, bloom, auto exposure and tone
   mapping. The shaders are in viewer.glsl, built into the program. */

#include "scene.h"
#include "shader.h"
#include "gl.h"
#include "game.h"

extern const char viewer_glsl[];
__asm__(".section .rodata\n.global viewer_glsl\n.hidden viewer_glsl\nviewer_glsl:\n.incbin \"src/renderer/viewer.glsl\"\n.byte 0\n.previous");
extern const u8 font_sdf[];   /* baked by font_bake.py from Noto Sans (OFL; Noto Sans License.txt) */
__asm__(".section .rodata\n.global font_sdf\n.hidden font_sdf\n.balign 4\nfont_sdf:\n.incbin \"assets/font.sdf\"\n.previous");

#define SHADOW_SIZE 4096
#define SKY_SIZE 128
#define SPECULAR_LEVELS 6
#define BLOOM_LEVELS 6
#define PROBE_SPACING 1.5f
#define PROBE_RAYS 128          /* matches viewer.glsl */
#define PROBE_TILES_PER_ROW 128
#define NEAR 0.05f
#define MAX_LIGHTS 8            /* matches the arrays in viewer.glsl */
#define LIGHT_RANGE 8.0f        /* matches viewer.glsl */
#define LIGHT_SHADOW_SIZE 512
#define FAR 200.0f
#define SPOUT_DROPLETS 3000     /* matches viewer.glsl */
#define SPRAY_DROPLETS 6000     /* the first SPOUT_DROPLETS leave the spout, the rest splash */
#define FOAM_BUBBLES 4000       /* matches viewer.glsl */
#define RENDER_SCALE 0.75f   /* of the display's width and height: the anti-aliasing rebuilds the rest over frames */
#define MIP_BIAS -0.415f      /* log2(RENDER_SCALE) */
#define MAX_BALLS 32
#define PHYSICS_STEP (1.0f / 240.0f)
#define BALL_VERTICES (24 * 16 * 6)   /* BALL_SLICES * BALL_STACKS quads in viewer.glsl */
#define MAX_CRATES 16
#define MAX_MODELS 16
#define MAX_OBJECTS 64
#define MAX_QUADS 4096    /* a frame's 2D layer */
#define MAX_IMAGES 64
#define OBJECT_DENSITY 500.0f   /* a thrown object weighs as light wood, so it floats */
#define WAVE_WIDTH 512          /* the pool's wave grid; matches WAVE_CELLS in viewer.glsl */
#define WAVE_HEIGHT 163
#define WAVE_STEP (1.0f / 240.0f)

typedef struct {   /* matches FrameUniforms in viewer.glsl (std140) */
    float view_projection[16], inverse_view_projection[16], previous_view_projection[16], shadow_matrix[16];
    float camera[4], sun[4], resolution[4];
    u32 options[4];
    float ray_rotation[16], probe_grid[4];
    u32 probe_counts[4];
    float light_position[MAX_LIGHTS][4], light_color[MAX_LIGHTS][4];
} FrameUniforms;

/* Local lights: the lantern on the pool's rim, and fire in the four bowls hanging in the arcade. */
static const struct { float position[3], color[3]; int fire; } LIGHTS[] = {
    { { -0.5f, 1.08f, 0.49f }, { 3.0f, 1.86f, 0.9f }, 0 },   /* the lantern add_pool builds */
    { { 3.9f, 1.16f, -1.76f }, { 4.0f, 2.0f, 0.7f }, 1 },
    { { -4.95f, 1.16f, -1.76f }, { 4.0f, 2.0f, 0.7f }, 1 },
    { { -4.95f, 1.16f, 1.15f }, { 4.0f, 2.0f, 0.7f }, 1 },
    { { 3.9f, 1.16f, 1.15f }, { 4.0f, 2.0f, 0.7f }, 1 },
};
#define LIGHT_COUNT (sizeof LIGHTS / sizeof LIGHTS[0])

typedef struct { u32 first_primitive, primitive_count; float centre[3], half[3]; } Model;   /* centre, half: its bounding box */
typedef struct { u32 magic, atlas_width, atlas_height, glyph_count, first; float size, line_height, ascent, spread; } FontHeader;   /* font_bake.py */
typedef struct { float advance, x, y, width, height; u32 atlas_x, atlas_y; } FontGlyph;
typedef struct { float rect[4], source[4], color[4], kind[4]; } ScreenQuad;   /* matches Quad in viewer.glsl */
enum { QUAD_GLYPH, QUAD_RECT, QUAD_IMAGE };
typedef struct { u32 texture, width, height; u8 *pixels; } ScreenImage;   /* pixels: until it is on the GPU */

typedef struct {
    u32 model, thrown;
    float position[3], orientation[4], scale, previous[16];   /* previous: its matrix last frame, for motion vectors */
    Crate body;   /* while thrown: the box the physics moves */
} Object;

static struct {
    Scene scene;
    u32 scene_primitives, uploaded;   /* the scene's own primitives come first; models' follow */
    Model models[MAX_MODELS];
    Object objects[MAX_OBJECTS];
    u32 model_count, object_count, object_program, object_shadow_program;
    const FontHeader *font;
    const FontGlyph *font_glyphs;
    ScreenQuad quads[MAX_QUADS];
    u32 quad_textures[MAX_QUADS], quad_count, screen_program, screen_buffer, font_atlas, screen_ready;
    ScreenImage images[MAX_IMAGES];
    u32 image_count;
    u8 was_button[3];
    u32 width, height, frame_number, features;
    u32 render_width, render_height;   /* everything before the anti-aliasing, which upscales to width by height */
    u32 vertex_array, vertex_buffer, index_buffer, uniform_buffer, exposure_buffer, readback[2];
    u32 *image_textures, white_texture, flat_normal_texture;
    u32 fog_program, fog, fog_target;
    u32 light_shadow_program, light_shadows, light_shadow_target, reflection_program, reflections;
    u32 depth_of_field_program, motion_blur_program, focused, focused_target, lens_target, flame_program, ball_program, ball_shadow_program, crate_program, crate_shadow_program, wake_program, ball_buffer, motion, shadow_static, shadow_static_target;
    Bvh bvh;   /* kept on the CPU too, for the physics */
    Ball balls[MAX_BALLS];
    float previous_balls[MAX_BALLS][7];   /* position and orientation at the last frame, for motion vectors */
    Crate crates[MAX_CRATES];
    float previous_crates[MAX_CRATES][7], crate_wake[MAX_CRATES][2];
    u32 crate_count, next_crate;
    float wake[MAX_BALLS][2];             /* water pushed aside and air driven in, not yet given to the waves */
    u32 ball_count, next_ball;
    float physics_time, shadow_transform[16];
    int shadow_fresh;
    u32 spray_program, wave_program, impact_program, wave[2], wave_target[2], wave_current;
    float wave_time;
    u32 shadow_program, gbuffer_program, sky_program, specular_program, occlusion_program, lighting_program;
    u32 anti_aliasing_program, bloom_down_program, bloom_up_program, exposure_program, final_program;
    u32 material_color_program, probe_trace_program, probe_irradiance_program, probe_distance_program;
    u32 bvh_buffers[2], material_colors, probe_states, ray_results, irradiance_atlas, distance_atlas;
    u32 probe_total, probe_step, probes_updated, frames_since_sun, random;
    u32 shadow_map, sky_cube, specular_cube, albedo, normal, depth, occlusion, lit, history[2], lens, bloom[BLOOM_LEVELS], output;
    u32 shadow_target, gbuffer_target, occlusion_target, lit_target, history_target[2], bloom_target[BLOOM_LEVELS];
    u32 output_target, scratch_target, spray_target;
    u32 shown[3], shown_target[3], shown_count;
    u32 plain_depth_sampler;   /* images the desktop shows straight from the GPU */
    FrameUniforms uniforms;
    float jitter[2];   /* this frame's sample offset, in pixels */
    float camera[3], yaw, pitch, sun_elevation, sun_azimuth, unjittered[16], exposure_adaptation;
    int sun_changed, history_valid, probes_fresh;
    u8 was_down[256];   /* keys at the last game update */
} v;

/* ---------------------------------------------------------------- matrices */

static void multiply(float out[16], const float a[16], const float b[16]) {   /* column-major: out = a * b */
    float result[16];
    for (int column = 0; column < 4; column++)
        for (int row = 0; row < 4; row++) {
            float sum = 0;
            for (int k = 0; k < 4; k++) sum += a[k * 4 + row] * b[column * 4 + k];
            result[column * 4 + row] = sum;
        }
    memcpy(out, result, sizeof result);
}

static void invert(float out[16], const float m[16]) {   /* cofactors over the determinant */
    float c[16];
    c[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    c[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    c[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    c[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    c[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    c[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    c[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    c[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    c[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    c[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    c[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    c[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    c[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    c[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    c[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    c[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    float determinant = m[0] * c[0] + m[1] * c[4] + m[2] * c[8] + m[3] * c[12];
    for (int i = 0; i < 16; i++) out[i] = c[i] / determinant;
}

/* A view matrix from an eye position and its right, up and forward axes. */
static void view_matrix(float out[16], const float eye[3], const float right[3], const float up[3], const float forward[3]) {
    for (int i = 0; i < 3; i++) {
        out[i * 4 + 0] = right[i];
        out[i * 4 + 1] = up[i];
        out[i * 4 + 2] = -forward[i];
        out[i * 4 + 3] = 0;
    }
    out[12] = -(right[0] * eye[0] + right[1] * eye[1] + right[2] * eye[2]);
    out[13] = -(up[0] * eye[0] + up[1] * eye[1] + up[2] * eye[2]);
    out[14] = forward[0] * eye[0] + forward[1] * eye[1] + forward[2] * eye[2];
    out[15] = 1;
}

static void normalize3(float v[3]) {
    float length = square_root(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; i < 3; i++) v[i] /= length;
}

static void cross3(float out[3], const float a[3], const float b[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

static float halton(u32 index, u32 base) {   /* low-discrepancy sequence for the sub-pixel jitter */
    float result = 0, fraction = 1;
    for (; index; index /= base) result += (fraction /= (float)base) * (float)(index % base);
    return result;
}

void camera_axes(float forward[3], float right[3], float up[3]) {
    float cp = cosine(v.pitch), sp = sine(v.pitch), cy = cosine(v.yaw), sy = sine(v.yaw);
    forward[0] = sy * cp, forward[1] = sp, forward[2] = -cy * cp;
    right[0] = cy, right[1] = 0, right[2] = sy;
    cross3(up, right, forward);
}

static void update_camera_matrices(void) {
    float forward[3], right[3], up[3], view[16], projection[16] = { 0 };
    camera_axes(forward, right, up);
    view_matrix(view, v.camera, right, up, forward);
    const float focal = 1.7320508f;   /* 1 / tan(30 degrees): a 60 degree vertical field of view */
    projection[0] = focal * (float)v.height / (float)v.width;
    projection[5] = focal;
    projection[10] = (FAR + NEAR) / (NEAR - FAR);
    projection[11] = -1;
    projection[14] = 2 * FAR * NEAR / (NEAR - FAR);

    memcpy(v.uniforms.previous_view_projection, v.unjittered, sizeof v.unjittered);
    multiply(v.unjittered, projection, view);
    if (v.features & ANTI_ALIASING) {   /* a different sub-pixel offset each frame, 16 in a cycle */
        u32 sample = v.frame_number % 16 + 1;
        v.jitter[0] = halton(sample, 2) - 0.5f;
        v.jitter[1] = halton(sample, 3) - 0.5f;
        projection[8] = v.jitter[0] * 2.0f / (float)v.render_width;
        projection[9] = v.jitter[1] * 2.0f / (float)v.render_height;
    }
    multiply(v.uniforms.view_projection, projection, view);
    invert(v.uniforms.inverse_view_projection, v.uniforms.view_projection);
    if (!v.history_valid) memcpy(v.uniforms.previous_view_projection, v.unjittered, sizeof v.unjittered);
    for (int i = 0; i < 3; i++) v.uniforms.camera[i] = v.camera[i];
}

static void update_sun(void) {
    float ce = cosine(v.sun_elevation);
    float sun[3] = { ce * sine(v.sun_azimuth), sine(v.sun_elevation), ce * cosine(v.sun_azimuth) };
    for (int i = 0; i < 3; i++) v.uniforms.sun[i] = sun[i];

    /* One orthographic shadow map over the whole scene: crisp for a scene this size, and only redrawn when the sun moves. */
    float centre[3], radius = 0;
    for (int i = 0; i < 3; i++) {
        centre[i] = (v.scene.bounds_min[i] + v.scene.bounds_max[i]) * 0.5f;
        float half = (v.scene.bounds_max[i] - v.scene.bounds_min[i]) * 0.5f;
        radius += half * half;
    }
    radius = square_root(radius);
    float forward[3] = { -sun[0], -sun[1], -sun[2] }, up[3] = { 0, 1, 0 }, right[3], eye[3], view[16];
    if (sun[1] > 0.99f) up[0] = 1, up[1] = 0;
    cross3(right, forward, up);
    normalize3(right);
    cross3(up, right, forward);
    for (int i = 0; i < 3; i++) eye[i] = centre[i] + sun[i] * radius;
    view_matrix(view, eye, right, up, forward);
    float to_texture[16] = { 0.5f / radius, 0, 0, 0, 0, 0.5f / radius, 0, 0, 0, 0, -0.5f / radius, 0, 0.5f, 0.5f, 0, 1 };
    multiply(v.uniforms.shadow_matrix, to_texture, view);   /* texture coordinates and depth, all in 0..1 */
    v.sun_changed = 1;
}

/* ---------------------------------------------------------------- GPU resources */

static void print_milliseconds(const char *label, double seconds) {
    print(label);
    print_number((u64)(seconds * 1000));
    print(".");
    u64 tenths = (u64)(seconds * 10000) % 10;
    print_number(tenths);
    print(" ms\n");
}

/* GPU time per pass, from timestamps written between them: on for the last frame of each screenshot view. */
static struct { int on; u32 count, queries[32]; const char *labels[32]; } profile;

static void mark(const char *label) {   /* the time since the previous mark goes to label */
    if (!profile.on || profile.count == 32) return;
    if (!profile.queries[0]) gl.GenQueries(32, profile.queries);
    gl.QueryCounter(profile.queries[profile.count], GL_TIMESTAMP);
    profile.labels[profile.count++] = label;
}

static void print_profile(void) {
    u64 first = 0, previous = 0;
    for (u32 i = 0; i < profile.count; i++) {
        u64 time;
        gl.GetQueryObjectui64v(profile.queries[i], GL_QUERY_RESULT, &time);
        if (i == 0) first = time;
        else if (time - previous >= 50000) {   /* passes under 0.05 ms are left out */
            print("    "), print(profile.labels[i]), print(" ");
            print_number((time - previous) / 1000000), print("."), print_number((time - previous) / 100000 % 10);
            print_number((time - previous) / 10000 % 10), print(" ms\n");
        }
        previous = time;
    }
    print("    all passes "), print_number((previous - first) / 1000000), print("."), print_number((previous - first) / 100000 % 10), print(" ms\n");
    profile.count = 0;
}

static int own_shaders;   /* --own-shaders: each stage through our compiler and back to GLSL, to check the compiler; 2 for --check-shaders */
static int on_vulkan;     /* --backend vulkan: OpenGL calls done by vkgl.c, shaders as our SPIR-V */
static u32 checked_stages;

int vulkan_check_begin(void);
void vulkan_check_module(const u32 *words, u32 count);
int vulkan_check_end(void);

static Spirv spirv_stage(const char *stage_name, ShaderStage stage) {
    char error[256];
    Spirv spirv;
    const Shader *shader = shader_compile(viewer_glsl, stage_name, stage, error, sizeof error);
    if (!shader || !shader_spirv(shader, &spirv, error, sizeof error)) {
        print(stage_name), print(": "), print(error), print("\n");
        fail("our shader compiler refused viewer.glsl");
    }
    return spirv;
}

static void check_stage(const char *stage_name, ShaderStage stage) {
    Spirv spirv = spirv_stage(stage_name, stage);
    vulkan_check_module(spirv.words, spirv.word_count);
    checked_stages++;
}

static u32 own_shader(u32 kind, const char *stage_name, ShaderStage stage) {
    static char *text;
    if (!text) text = allocate_memory(1 << 20);
    char error[256];
    const Shader *shader = shader_compile(viewer_glsl, stage_name, stage, error, sizeof error);
    if (!shader) {
        print(stage_name), print(": "), print(error), print("\n");
        fail("our shader compiler refused viewer.glsl");
    }
    if (!shader_glsl(shader, text, 1 << 20)) fail("a stage's GLSL did not fit in 1 MB");
    const char *parts[1] = { text };
    return gl_shader(kind, 1, parts);
}

static u32 program(const char *vertex_stage, const char *fragment_stage) {
    if (on_vulkan) {   /* vertex before fragment: the fragment stage takes its input locations from it */
        u32 p = vkgl_program();
        Spirv first = spirv_stage(vertex_stage, fragment_stage ? STAGE_VERTEX : STAGE_COMPUTE);
        vkgl_stage(p, &first, fragment_stage ? STAGE_VERTEX : STAGE_COMPUTE);
        if (fragment_stage) {
            Spirv second = spirv_stage(fragment_stage, STAGE_FRAGMENT);
            vkgl_stage(p, &second, STAGE_FRAGMENT);
        }
        return p;
    }
    if (own_shaders == 2) {   /* vertex before fragment: the fragment stage takes its input locations from it */
        check_stage(vertex_stage, fragment_stage ? STAGE_VERTEX : STAGE_COMPUTE);
        if (fragment_stage) check_stage(fragment_stage, STAGE_FRAGMENT);
        return 0;
    }
    if (own_shaders) {
        u32 first = fragment_stage ? own_shader(GL_VERTEX_SHADER, vertex_stage, STAGE_VERTEX) : own_shader(GL_COMPUTE_SHADER, vertex_stage, STAGE_COMPUTE);
        return gl_link(first, fragment_stage ? own_shader(GL_FRAGMENT_SHADER, fragment_stage, STAGE_FRAGMENT) : 0);
    }
    const char *parts[4] = { "#version 460 core\n#define ", 0, "\n#line 1\n", viewer_glsl };
    parts[1] = vertex_stage;
    u32 first = gl_shader(fragment_stage ? GL_VERTEX_SHADER : GL_COMPUTE_SHADER, 4, parts), second = 0;
    if (fragment_stage) {
        parts[1] = fragment_stage;
        second = gl_shader(GL_FRAGMENT_SHADER, 4, parts);
    }
    return gl_link(first, second);
}

static u32 texture(u32 target, u32 format, u32 width, u32 height, u32 levels, u32 filter) {
    u32 t;
    gl.GenTextures(1, &t);
    gl.BindTexture(target, t);
    gl.TexStorage2D(target, (i32)levels, format, (i32)width, (i32)height);
    gl.TexParameteri(target, GL_TEXTURE_MIN_FILTER, (i32)(levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : filter));
    gl.TexParameteri(target, GL_TEXTURE_MAG_FILTER, (i32)filter);
    gl.TexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    return t;
}

static u32 target(u32 color_count, const u32 *colors, u32 depth) {
    static const u32 attachments[4] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT0 + 1, GL_COLOR_ATTACHMENT0 + 2, GL_COLOR_ATTACHMENT0 + 3 };
    u32 framebuffer;
    gl.GenFramebuffers(1, &framebuffer);
    gl.BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    for (u32 i = 0; i < color_count; i++) gl.FramebufferTexture2D(GL_FRAMEBUFFER, attachments[i], GL_TEXTURE_2D, colors[i], 0);
    if (depth) gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    gl.DrawBuffers((i32)color_count, attachments);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) fail("OpenGL framebuffer is incomplete");
    return framebuffer;
}

static void bind(u32 unit, u32 kind, u32 t) {
    gl.ActiveTexture(GL_TEXTURE0 + unit);
    gl.BindTexture(kind, t);
}

static u32 solid_texture(u8 r, u8 g, u8 b) {
    u8 pixel[4] = { r, g, b, 255 };
    u32 t = texture(GL_TEXTURE_2D, GL_RGBA8, 1, 1, 1, GL_NEAREST);
    gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    return t;
}

static void upload_scene(void) {
    Scene *s = &v.scene;
    v.uploaded = 1;
    gl.GenVertexArrays(1, &v.vertex_array);
    gl.BindVertexArray(v.vertex_array);
    gl.GenBuffers(1, &v.vertex_buffer);
    gl.BindBuffer(GL_ARRAY_BUFFER, v.vertex_buffer);
    gl.BufferData(GL_ARRAY_BUFFER, (i64)s->vertex_count * (i64)sizeof(SceneVertex), s->vertices, GL_STATIC_DRAW);
    gl.VertexAttribPointer(0, 3, GL_FLOAT, 0, sizeof(SceneVertex), (const void *)0);
    gl.VertexAttribPointer(1, 3, GL_FLOAT, 0, sizeof(SceneVertex), (const void *)12);
    gl.VertexAttribPointer(2, 2, GL_FLOAT, 0, sizeof(SceneVertex), (const void *)24);
    for (u32 i = 0; i < 3; i++) gl.EnableVertexAttribArray(i);
    gl.GenBuffers(1, &v.index_buffer);
    gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, v.index_buffer);
    gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, (i64)s->index_count * 4, s->indices, GL_STATIC_DRAW);

    v.image_textures = allocate_memory(s->image_count * 4 + 4);
    for (u32 i = 0; i < s->image_count; i++) {
        Image *image = &s->images[i];
        u32 levels = 1;
        while ((image->width | image->height) >> levels) levels++;
        u32 t = texture(GL_TEXTURE_2D, image->srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, image->width, image->height, levels, GL_LINEAR);
        gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (i32)image->width, (i32)image->height, GL_RGBA, GL_UNSIGNED_BYTE, image->pixels);
        gl.GenerateMipmap(GL_TEXTURE_2D);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        gl.TexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, 16.0f);
        gl.TexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, MIP_BIAS);   /* the detail of the display's resolution, not the render's */
        v.image_textures[i] = t;
        release_memory(image->pixels, (u64)image->width * image->height * 4);
    }
    v.white_texture = solid_texture(255, 255, 255);
    v.flat_normal_texture = solid_texture(128, 128, 255);
}

static void create_targets(void) {
    u32 w = v.render_width, h = v.render_height;
    v.shadow_map = texture(GL_TEXTURE_2D, GL_DEPTH_COMPONENT32F, SHADOW_SIZE, SHADOW_SIZE, 1, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    v.shadow_target = target(0, 0, v.shadow_map);
    v.shadow_static = texture(GL_TEXTURE_2D, GL_DEPTH_COMPONENT32F, SHADOW_SIZE, SHADOW_SIZE, 1, GL_LINEAR);   /* the scene alone; moving things are added each frame */
    v.shadow_static_target = target(0, 0, v.shadow_static);
    gl.GenSamplers(1, &v.plain_depth_sampler);   /* reads the shadow map's depths, not comparisons */
    gl.SamplerParameteri(v.plain_depth_sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.SamplerParameteri(v.plain_depth_sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.SamplerParameteri(v.plain_depth_sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.SamplerParameteri(v.plain_depth_sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    v.sky_cube = texture(GL_TEXTURE_CUBE_MAP, GL_RGBA16F, SKY_SIZE, SKY_SIZE, 8, GL_LINEAR);
    v.specular_cube = texture(GL_TEXTURE_CUBE_MAP, GL_RGBA16F, SKY_SIZE, SKY_SIZE, SPECULAR_LEVELS, GL_LINEAR);
    gl.GenFramebuffers(1, &v.scratch_target);

    v.albedo = texture(GL_TEXTURE_2D, GL_SRGB8_ALPHA8, w, h, 1, GL_NEAREST);
    v.normal = texture(GL_TEXTURE_2D, GL_RGBA16F, w, h, 1, GL_NEAREST);
    v.depth = texture(GL_TEXTURE_2D, GL_DEPTH_COMPONENT32F, w, h, 1, GL_NEAREST);
    v.motion = texture(GL_TEXTURE_2D, GL_RGBA16F, w, h, 1, GL_NEAREST);   /* where moving things were last frame */
    u32 gbuffer[3] = { v.albedo, v.normal, v.motion };
    v.gbuffer_target = target(3, gbuffer, v.depth);
    v.occlusion = texture(GL_TEXTURE_2D, GL_R8, w, h, 1, GL_NEAREST);
    v.occlusion_target = target(1, &v.occlusion, 0);
    v.fog = texture(GL_TEXTURE_2D, GL_RGBA16F, w / 2, h / 2, 1, GL_LINEAR);   /* fog is soft: half resolution is plenty */
    v.fog_target = target(1, &v.fog, 0);
    v.lit = texture(GL_TEXTURE_2D, GL_RGBA16F, w, h, 1, GL_NEAREST);
    v.lit_target = target(1, &v.lit, 0);
    v.spray_target = target(1, &v.lit, v.depth);
    v.focused = texture(GL_TEXTURE_2D, GL_RGBA16F, w, h, 1, GL_NEAREST);   /* the lit render through the lens, blurred where out of focus */
    v.focused_target = target(1, &v.focused, 0);
    v.reflections = texture(GL_TEXTURE_2D, GL_RGBA16F, w / 4, h / 4, 1, GL_LINEAR);
    gl.GenTextures(1, &v.light_shadows);
    gl.BindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, v.light_shadows);
    gl.TexStorage3D(GL_TEXTURE_CUBE_MAP_ARRAY, 1, GL_DEPTH_COMPONENT32F, LIGHT_SHADOW_SIZE, LIGHT_SHADOW_SIZE, MAX_LIGHTS * 6);
    gl.TexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    gl.TexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    gl.GenFramebuffers(1, &v.light_shadow_target);
    gl.BindFramebuffer(GL_FRAMEBUFFER, v.light_shadow_target);
    gl.DrawBuffers(0, 0);
    for (int i = 0; i < 2; i++) {
        v.wave[i] = texture(GL_TEXTURE_2D, GL_RGBA32F, WAVE_WIDTH, WAVE_HEIGHT, 1, GL_LINEAR);
        v.wave_target[i] = target(1, &v.wave[i], 0);
        gl.ClearColor(0, 0, 0, 0);
        gl.Clear(GL_COLOR_BUFFER_BIT);   /* still water */
    }
    for (int i = 0; i < 2; i++) {
        v.history[i] = texture(GL_TEXTURE_2D, GL_RGBA16F, v.width, v.height, 1, GL_LINEAR);
        v.history_target[i] = target(1, &v.history[i], 0);
    }
    w = v.width, h = v.height;   /* the rest at the display's size */
    v.lens = texture(GL_TEXTURE_2D, GL_RGBA16F, w, h, 1, GL_LINEAR);   /* the anti-aliased image through the lens: blurred where moving */
    v.lens_target = target(1, &v.lens, 0);
    for (int i = 0; i < BLOOM_LEVELS; i++) {
        v.bloom[i] = texture(GL_TEXTURE_2D, GL_R11F_G11F_B10F, w >> (i + 1), h >> (i + 1), 1, GL_LINEAR);
        v.bloom_target[i] = target(1, &v.bloom[i], 0);
    }
    v.output = texture(GL_TEXTURE_2D, GL_RGBA8, w, h, 1, GL_NEAREST);
    v.output_target = target(1, &v.output, 0);

    gl.GenBuffers(1, &v.uniform_buffer);
    gl.BindBuffer(GL_UNIFORM_BUFFER, v.uniform_buffer);
    gl.BufferData(GL_UNIFORM_BUFFER, sizeof(FrameUniforms), 0, GL_DYNAMIC_DRAW);
    gl.BindBufferBase(GL_UNIFORM_BUFFER, 0, v.uniform_buffer);
    float exposure = 1;
    gl.GenBuffers(1, &v.exposure_buffer);
    gl.BindBuffer(GL_SHADER_STORAGE_BUFFER, v.exposure_buffer);
    gl.BufferData(GL_SHADER_STORAGE_BUFFER, 4, &exposure, GL_DYNAMIC_DRAW);
    gl.BindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, v.exposure_buffer);
    gl.GenBuffers(2, v.readback);
    for (int i = 0; i < 2; i++) {
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, v.readback[i]);
        gl.BufferData(GL_PIXEL_PACK_BUFFER, (i64)w * h * 4, 0, GL_STREAM_READ);
    }
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
}

static u32 storage_buffer(u32 binding, u64 size, const void *data) {
    u32 buffer;
    gl.GenBuffers(1, &buffer);
    gl.BindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
    gl.BufferData(GL_SHADER_STORAGE_BUFFER, (i64)size, data, GL_STATIC_DRAW);
    gl.BindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, buffer);
    return buffer;
}

/* The BVH for ray tracing, each material's average colour for shading ray hits, and the probe grid. */
static void create_indirect_lighting(void) {
    Scene *s = &v.scene;
    u8 *skip = allocate_memory(s->primitive_count);
    for (u32 i = 0; i < s->primitive_count; i++)   /* leaves and cut-outs let light through; models are drawn only where objects are */
        skip[i] = (u8)(s->materials[s->primitives[i].material].alpha_mask || i >= v.scene_primitives);
    Bvh bvh;
    double start = now_seconds();
    build_bvh(s, skip, &bvh);
    print("BVH: ");
    print_number(bvh.node_count);
    print(" nodes over ");
    print_number(bvh.triangle_count);
    print(" triangles, built in ");
    print_number((u64)((now_seconds() - start) * 1000));
    print(" ms\n");
    v.bvh_buffers[0] = storage_buffer(2, (u64)bvh.node_count * sizeof(BvhNode), bvh.nodes);
    v.bvh_buffers[1] = storage_buffer(3, (u64)bvh.triangle_count * sizeof(BvhTriangle), bvh.triangles);
    v.ball_buffer = storage_buffer(7, (MAX_BALLS + MAX_CRATES) * 24 * 4, 0);
    gl.BufferData(GL_SHADER_STORAGE_BUFFER, (MAX_BALLS + MAX_CRATES) * 24 * 4, 0, GL_DYNAMIC_DRAW);   /* rewritten every frame */
    v.bvh = bvh;
    release_memory(skip, s->primitive_count);

    v.material_colors = storage_buffer(4, (u64)s->material_count * 16, 0);
    gl.UseProgram(v.material_color_program);
    for (u32 i = 0; i < s->material_count; i++) {
        const Material *m = &s->materials[i];
        bind(0, GL_TEXTURE_2D, m->base_color >= 0 ? v.image_textures[m->base_color] : v.white_texture);
        gl.Uniform1ui(0, i);
        gl.Uniform4f(1, m->base_color_factor[0], m->base_color_factor[1], m->base_color_factor[2], m->lamp ? -15.0f : m->base_color_factor[3]);   /* below zero: glows this brightly */
        gl.DispatchCompute(1, 1, 1);
    }
    gl.MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    for (int axis = 0; axis < 3; axis++) {
        v.uniforms.probe_grid[axis] = s->bounds_min[axis];
        v.uniforms.probe_counts[axis] = (u32)((s->bounds_max[axis] - s->bounds_min[axis]) / PROBE_SPACING) + 2;
    }
    v.uniforms.probe_grid[3] = PROBE_SPACING;
    v.uniforms.probe_counts[3] = PROBE_TILES_PER_ROW;
    v.probe_total = v.uniforms.probe_counts[0] * v.uniforms.probe_counts[1] * v.uniforms.probe_counts[2];
    v.probe_step = 16;   /* a sixteenth of the probes each frame; fewer once they settle (update_probes) */
    u32 rows = (v.probe_total + PROBE_TILES_PER_ROW - 1) / PROBE_TILES_PER_ROW;
    float *active = allocate_memory((u64)v.probe_total * 4);
    for (u32 i = 0; i < v.probe_total; i++) active[i] = 1;
    v.probe_states = storage_buffer(5, (u64)v.probe_total * 4, active);
    release_memory(active, (u64)v.probe_total * 4);
    v.ray_results = texture(GL_TEXTURE_2D, GL_RGBA16F, PROBE_RAYS, (v.probe_total + v.probe_step - 1) / v.probe_step, 1, GL_NEAREST);
    v.irradiance_atlas = texture(GL_TEXTURE_2D, GL_RGBA16F, PROBE_TILES_PER_ROW * 8, rows * 8, 1, GL_LINEAR);
    v.distance_atlas = texture(GL_TEXTURE_2D, GL_RG16F, PROBE_TILES_PER_ROW * 16, rows * 16, 1, GL_LINEAR);
    v.probes_fresh = 1;
    print_number(v.probe_total);
    print(" light probes\n");
}

static float random_unit(void) {   /* xorshift */
    v.random ^= v.random << 13;
    v.random ^= v.random >> 17;
    v.random ^= v.random << 5;
    return (float)(v.random >> 8) / 16777216.0f;
}

static void random_rotation(float out[16]) {   /* a uniformly random rotation, from a random unit quaternion (Shoemake) */
    float u1 = random_unit(), u2 = random_unit() * 6.2831853f, u3 = random_unit() * 6.2831853f;
    float a = square_root(1 - u1), b = square_root(u1);
    float x = a * sine(u2), y = a * cosine(u2), z = b * sine(u3), w = b * cosine(u3);
    float m[16] = { 1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0,
                    2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0,
                    2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0,
                    0, 0, 0, 1 };
    memcpy(out, m, sizeof m);
}

static void create_programs(void) {
    v.shadow_program = program("SCENE_VERTEX", "SHADOW_FRAGMENT");
    v.gbuffer_program = program("SCENE_VERTEX", "GBUFFER_FRAGMENT");
    v.spray_program = program("SPRAY_VERTEX", "SPRAY_FRAGMENT");
    v.flame_program = program("FLAME_VERTEX", "FLAME_FRAGMENT");
    v.depth_of_field_program = program("FULLSCREEN_VERTEX", "DEPTH_OF_FIELD_FRAGMENT");
    v.motion_blur_program = program("FULLSCREEN_VERTEX", "MOTION_BLUR_FRAGMENT");
    v.light_shadow_program = program("SCENE_VERTEX", "LIGHT_SHADOW_FRAGMENT");
    v.ball_program = program("BALL_VERTEX", "BALL_FRAGMENT");
    v.ball_shadow_program = program("BALL_VERTEX", "BALL_SHADOW_FRAGMENT");
    v.wake_program = program("WAKE_VERTEX", "IMPACT_FRAGMENT");
    v.crate_program = program("CRATE_VERTEX", "CRATE_FRAGMENT");
    v.crate_shadow_program = program("CRATE_VERTEX", "BALL_SHADOW_FRAGMENT");
    v.object_program = program("OBJECT_VERTEX", "OBJECT_FRAGMENT");
    v.object_shadow_program = program("OBJECT_VERTEX", "SHADOW_FRAGMENT");
    v.screen_program = program("SCREEN_VERTEX", "SCREEN_FRAGMENT");
    v.reflection_program = program("REFLECTION_TRACE_COMPUTE", 0);
    v.wave_program = program("WAVE_COMPUTE", 0);
    v.impact_program = program("IMPACT_VERTEX", "IMPACT_FRAGMENT");
    v.sky_program = program("FULLSCREEN_VERTEX", "SKY_FRAGMENT");
    v.specular_program = program("FULLSCREEN_VERTEX", "SPECULAR_FILTER_FRAGMENT");
    v.occlusion_program = program("FULLSCREEN_VERTEX", "AMBIENT_OCCLUSION_FRAGMENT");
    v.lighting_program = program("FULLSCREEN_VERTEX", "LIGHTING_FRAGMENT");
    v.fog_program = program("FULLSCREEN_VERTEX", "FOG_FRAGMENT");
    v.anti_aliasing_program = program("FULLSCREEN_VERTEX", "ANTI_ALIASING_FRAGMENT");
    v.bloom_down_program = program("FULLSCREEN_VERTEX", "BLOOM_DOWN_FRAGMENT");
    v.bloom_up_program = program("FULLSCREEN_VERTEX", "BLOOM_UP_FRAGMENT");
    v.exposure_program = program("EXPOSURE_COMPUTE", 0);
    v.final_program = program("FULLSCREEN_VERTEX", "FINAL_FRAGMENT");
    v.material_color_program = program("MATERIAL_COLOR_COMPUTE", 0);
    v.probe_trace_program = program("PROBE_TRACE_COMPUTE", 0);
    v.probe_irradiance_program = program("PROBE_IRRADIANCE_COMPUTE", 0);
    v.probe_distance_program = program("PROBE_DISTANCE_COMPUTE", 0);
}

/* Every program's stages as our SPIR-V, created as Vulkan shader modules under the validation layer.
   Returns the number of validation messages. */
int viewer_check_shaders(void) {
    if (!vulkan_check_begin()) fail("--check-shaders needs Vulkan and its validation layer");
    own_shaders = 2;
    create_programs();
    int messages = vulkan_check_end();
    print_number(checked_stages), print(" stages created as Vulkan shader modules, ");
    print_number((u64)messages), print(" validation messages\n");
    return messages;
}

/* ---------------------------------------------------------------- passes */

static void draw_primitives(u32 first, u32 count, int shadow_pass) {
    Scene *s = &v.scene;
    for (u32 i = first; i < first + count; i++) {
        const Primitive *p = &s->primitives[i];
        const Material *m = &s->materials[p->material];
        if (shadow_pass && m->lamp) continue;   /* glass a light shines out through */
        if (!shadow_pass || m->alpha_mask) {
            bind(0, GL_TEXTURE_2D, m->base_color >= 0 ? v.image_textures[m->base_color] : v.white_texture);
            bind(1, GL_TEXTURE_2D, m->normal >= 0 ? v.image_textures[m->normal] : v.flat_normal_texture);
            bind(2, GL_TEXTURE_2D, m->metallic_roughness >= 0 ? v.image_textures[m->metallic_roughness] : v.white_texture);
        }
        gl.Uniform4f(1, m->base_color_factor[0], m->base_color_factor[1], m->base_color_factor[2], m->base_color_factor[3]);
        gl.Uniform3f(2, m->metallic, m->roughness, m->water ? -1.0f : m->lamp ? -2.0f : m->alpha_mask ? m->alpha_cutoff : 0.0f);
        gl.DrawElements(GL_TRIANGLES, (i32)p->index_count, GL_UNSIGNED_INT, (const void *)((u64)p->first_index * 4));
    }
}

static void draw_scene(int shadow_pass) { draw_primitives(0, v.scene_primitives, shadow_pass); }

static void object_matrix(float m[16], const float position[3], const float q[4], float scale) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    const float rotation[16] = { 1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0,
                                 2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0,
                                 2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0, 0, 0, 0, 1 };
    for (int i = 0; i < 12; i++) m[i] = rotation[i] * scale;
    for (int i = 0; i < 3; i++) m[12 + i] = position[i];
    m[15] = 1;
}

static void draw_objects(u32 program, const float view_projection[16], int shadow_pass) {
    if (!v.object_count) return;
    gl.UseProgram(program);
    for (u32 i = 0; i < v.object_count; i++) {
        const Object *o = &v.objects[i];
        float model[16], transform[16];
        object_matrix(model, o->position, o->orientation, o->scale);
        multiply(transform, view_projection, model);
        gl.UniformMatrix4fv(0, 1, 0, transform);
        gl.UniformMatrix4fv(4, 1, 0, model);
        gl.UniformMatrix4fv(5, 1, 0, o->previous);
        draw_primitives(v.models[o->model].first_primitive, v.models[o->model].primitive_count, shadow_pass);
    }
}

static void fullscreen(u32 framebuffer, u32 width, u32 height) {
    gl.BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    gl.Viewport(0, 0, (i32)width, (i32)height);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
}

static void cube_face(u32 cube, u32 face, u32 level) {
    gl.BindFramebuffer(GL_FRAMEBUFFER, v.scratch_target);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, cube, (i32)level);
    gl.Viewport(0, 0, SKY_SIZE >> level, SKY_SIZE >> level);
    gl.Uniform1i(0, (i32)face);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
}

static void render_sun_dependent(void) {   /* the sky, its reflections and the shadow map */
    gl.UseProgram(v.sky_program);
    for (u32 face = 0; face < 6; face++) cube_face(v.sky_cube, face, 0);
    bind(0, GL_TEXTURE_CUBE_MAP, v.sky_cube);
    gl.GenerateMipmap(GL_TEXTURE_CUBE_MAP);
    gl.UseProgram(v.specular_program);
    for (u32 level = 0; level < SPECULAR_LEVELS; level++) {
        gl.Uniform1f(1, (float)level / (SPECULAR_LEVELS - 1));
        for (u32 face = 0; face < 6; face++) cube_face(v.specular_cube, face, level);
    }

    gl.BindFramebuffer(GL_FRAMEBUFFER, v.shadow_static_target);
    gl.Viewport(0, 0, SHADOW_SIZE, SHADOW_SIZE);
    gl.Enable(GL_DEPTH_TEST);
    gl.DepthFunc(GL_LESS);
    gl.Clear(GL_DEPTH_BUFFER_BIT);
    gl.Enable(GL_POLYGON_OFFSET_FILL);
    gl.PolygonOffset(1.5f, 2.0f);
    gl.UseProgram(v.shadow_program);
    float from_texture[16] = { 2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0, -1, -1, -1, 1 };
    multiply(v.shadow_transform, from_texture, v.uniforms.shadow_matrix);   /* back from 0..1 to clip space */
    gl.UniformMatrix4fv(0, 1, 0, v.shadow_transform);
    draw_scene(1);
    gl.Disable(GL_POLYGON_OFFSET_FILL);
    gl.Disable(GL_DEPTH_TEST);
    v.sun_changed = 0;
    v.frames_since_sun = 0;
    v.history_valid = 0;
    v.shadow_fresh = 1;
}

static void draw_bodies(u32 ball_program, u32 crate_program, const float transform[16]) {
    if (v.ball_count) {
        gl.UseProgram(ball_program);
        gl.UniformMatrix4fv(0, 1, 0, transform);
        gl.DrawArraysInstanced(GL_TRIANGLES, 0, BALL_VERTICES, (i32)v.ball_count);
    }
    if (v.crate_count) {
        gl.UseProgram(crate_program);
        gl.UniformMatrix4fv(0, 1, 0, transform);
        gl.Uniform1i(1, (i32)v.ball_count);   /* crates follow the balls in the buffer */
        gl.DrawArraysInstanced(GL_TRIANGLES, 0, 36, (i32)v.crate_count);
    }
}

/* The sun's shadow map: the scene's, copied, with the balls and crates drawn in where they are now. */
static void update_moving_shadows(void) {
    u32 moving = v.ball_count + v.crate_count + v.object_count;
    if (!moving && !v.shadow_fresh) return;
    gl.CopyImageSubData(v.shadow_static, GL_TEXTURE_2D, 0, 0, 0, 0, v.shadow_map, GL_TEXTURE_2D, 0, 0, 0, 0, SHADOW_SIZE, SHADOW_SIZE, 1);
    v.shadow_fresh = 0;
    if (!moving) return;
    gl.BindFramebuffer(GL_FRAMEBUFFER, v.shadow_target);
    gl.Viewport(0, 0, SHADOW_SIZE, SHADOW_SIZE);
    gl.Enable(GL_DEPTH_TEST);
    gl.Enable(GL_POLYGON_OFFSET_FILL);
    gl.PolygonOffset(1.5f, 2.0f);
    draw_bodies(v.ball_shadow_program, v.crate_shadow_program, v.shadow_transform);
    draw_objects(v.object_shadow_program, v.shadow_transform, 1);
    gl.Disable(GL_POLYGON_OFFSET_FILL);
    gl.Disable(GL_DEPTH_TEST);
}

/* ---------------------------------------------------------------- physics */

static Pool POOL = { { -2.48f, -0.88f }, { 1.48f, 0.38f }, 0.36f, 0 };   /* WAVE_ORIGIN, WAVE_SIZE and WATER_LEVEL in viewer.glsl; material set by add_pool */

static void remember_pose(float pose[7], const float position[3], const float orientation[4]) {   /* for motion vectors */
    for (int i = 0; i < 3; i++) pose[i] = position[i];
    for (int i = 0; i < 4; i++) pose[3 + i] = orientation[i];
}

void ball_throw(const float from[3], const float velocity[3]) {
    Ball *b = &v.balls[v.next_ball];
    *b = (Ball){ .radius = 0.11f, .density = 650.0f, .orientation = { 0, 0, 0, 1 } };   /* wood: it floats, two thirds under */
    for (int i = 0; i < 3; i++) b->position[i] = from[i], b->velocity[i] = velocity[i];
    remember_pose(v.previous_balls[v.next_ball], b->position, b->orientation);
    v.wake[v.next_ball][0] = v.wake[v.next_ball][1] = 0;
    v.next_ball = (v.next_ball + 1) % MAX_BALLS;   /* past the limit, the oldest goes */
    if (v.ball_count < MAX_BALLS) v.ball_count++;
}

void crate_throw(const float from[3], const float velocity[3], const float spin[3]) {
    Crate *c = &v.crates[v.next_crate];
    *c = (Crate){ .half = { 0.2f, 0.2f, 0.2f }, .density = 450.0f, .orientation = { 0, 0, 0, 1 } };   /* pine: floats nearly half out */
    for (int i = 0; i < 3; i++) c->position[i] = from[i], c->velocity[i] = velocity[i], c->spin[i] = spin[i];
    remember_pose(v.previous_crates[v.next_crate], c->position, c->orientation);
    v.crate_wake[v.next_crate][0] = v.crate_wake[v.next_crate][1] = 0;
    v.next_crate = (v.next_crate + 1) % MAX_CRATES;
    if (v.crate_count < MAX_CRATES) v.crate_count++;
}

/* ---------------------------------------------------------------- objects */

static void rotate_by(const float q[4], const float in[3], float out[3]) {   /* in + 2 q x (q x in + w in) */
    float t[3], u[3];
    cross3(t, q, in);
    for (int i = 0; i < 3; i++) t[i] += q[3] * in[i];
    cross3(u, q, t);
    for (int i = 0; i < 3; i++) out[i] = in[i] + 2 * u[i];
}

/* From an object's origin to the centre of its box, which is where the physics holds it. */
static void body_offset(const Object *o, float offset[3]) {
    const Model *m = &v.models[o->model];
    float centre[3] = { m->centre[0] * o->scale, m->centre[1] * o->scale, m->centre[2] * o->scale };
    rotate_by(o->orientation, centre, offset);
}

/* Steps the thrown objects as crates. ponytail: gathered into one array each step, and they
   meet balls but not crates; one list of boxes for both when that matters. */
static void step_thrown_objects(void) {
    Crate bodies[MAX_OBJECTS];
    u32 count = 0;
    for (u32 i = 0; i < v.object_count; i++)
        if (v.objects[i].thrown) bodies[count++] = v.objects[i].body;
    if (!count) return;
    crates_step(bodies, count, v.balls, v.ball_count, &v.bvh, &POOL, PHYSICS_STEP);
    count = 0;
    for (u32 i = 0; i < v.object_count; i++)
        if (v.objects[i].thrown) v.objects[i].body = bodies[count++];
}

static void append(void **array, u64 old_bytes, const void *more, u64 more_bytes) {
    u8 *bigger = allocate_memory(old_bytes + more_bytes);
    memcpy(bigger, *array, old_bytes);
    memcpy(bigger + old_bytes, more, more_bytes);
    *array = bigger;   /* ponytail: the old arrays stay mapped; this happens once a model */
}

u32 model_load(const char *path) {
    if (v.uploaded) fail("model_load: models load in game_start, before the scene goes to the GPU");
    if (v.model_count == MAX_MODELS) fail("model_load: 16 models at most");
    Scene m = { 0 }, *s = &v.scene;
    load_gltf(path, &m);
    for (u32 i = 0; i < m.index_count; i++) m.indices[i] += s->vertex_count;
    for (u32 i = 0; i < m.primitive_count; i++) m.primitives[i].first_index += s->index_count, m.primitives[i].material += s->material_count;
    for (u32 i = 0; i < m.material_count; i++) {
        Material *material = &m.materials[i];
        if (material->base_color >= 0) material->base_color += (i32)s->image_count;
        if (material->normal >= 0) material->normal += (i32)s->image_count;
        if (material->metallic_roughness >= 0) material->metallic_roughness += (i32)s->image_count;
    }
    Model *model = &v.models[v.model_count];
    model->first_primitive = s->primitive_count, model->primitive_count = m.primitive_count;
    for (int i = 0; i < 3; i++) model->centre[i] = (m.bounds_min[i] + m.bounds_max[i]) * 0.5f, model->half[i] = (m.bounds_max[i] - m.bounds_min[i]) * 0.5f;
    append((void **)&s->vertices, s->vertex_count * sizeof(SceneVertex), m.vertices, m.vertex_count * sizeof(SceneVertex));
    append((void **)&s->indices, s->index_count * 4ull, m.indices, m.index_count * 4ull);
    append((void **)&s->primitives, s->primitive_count * sizeof(Primitive), m.primitives, m.primitive_count * sizeof(Primitive));
    append((void **)&s->materials, s->material_count * sizeof(Material), m.materials, m.material_count * sizeof(Material));
    append((void **)&s->images, s->image_count * sizeof(Image), m.images, m.image_count * sizeof(Image));
    s->vertex_count += m.vertex_count, s->index_count += m.index_count, s->primitive_count += m.primitive_count;
    s->material_count += m.material_count, s->image_count += m.image_count;
    return v.model_count++;
}

u32 object_add(u32 model, const float position[3], float scale) {
    if (v.object_count == MAX_OBJECTS) fail("object_add: 64 objects at most");
    if (model >= v.model_count) fail("object_add: no such model");
    Object *o = &v.objects[v.object_count];
    *o = (Object){ .model = model, .orientation = { 0, 0, 0, 1 }, .scale = scale };
    for (int i = 0; i < 3; i++) o->position[i] = position[i];
    object_matrix(o->previous, o->position, o->orientation, o->scale);
    return v.object_count++;
}

void object_place(u32 object, const float position[3], const float orientation[4]) {
    Object *o = &v.objects[object];
    o->thrown = 0;
    for (int i = 0; i < 3; i++) o->position[i] = position[i];
    for (int i = 0; i < 4; i++) o->orientation[i] = orientation[i];
}

void object_where(u32 object, float position[3], float orientation[4]) {
    const Object *o = &v.objects[object];
    for (int i = 0; i < 3; i++) position[i] = o->position[i];
    for (int i = 0; i < 4; i++) orientation[i] = o->orientation[i];
}

void object_throw(u32 object, const float velocity[3], const float spin[3]) {
    Object *o = &v.objects[object];
    const Model *m = &v.models[o->model];
    float offset[3];
    body_offset(o, offset);
    o->body = (Crate){ .density = OBJECT_DENSITY };
    for (int i = 0; i < 3; i++) {
        o->body.position[i] = o->position[i] + offset[i];
        o->body.velocity[i] = velocity[i], o->body.spin[i] = spin[i];
        o->body.half[i] = m->half[i] * o->scale;
    }
    for (int i = 0; i < 4; i++) o->body.orientation[i] = o->orientation[i];
    o->thrown = 1;
}

/* Water a body pushes aside, spread over a patch twice its width, and air where it plunges in. */
static void stir(float wake[2], float before, float after, float width, float falling) {
    wake[0] -= (after - before) / (3.14159265f * width * width) * 3.0f;
    if (before == 0 && after > 0 && falling < -1.0f) wake[1] += -falling * 2.0f;
}

static void body_row(float row[24], const float position[3], float size, const float orientation[4], const float pose[7],
                     const float look[4], const float wake[2]) {   /* matches Body in viewer.glsl */
    const float values[24] = { position[0], position[1], position[2], size, orientation[0], orientation[1], orientation[2], orientation[3],
                               pose[0], pose[1], pose[2], 0, pose[3], pose[4], pose[5], pose[6],
                               look[0], look[1], look[2], look[3], wake[0], wake[1], 0, 0 };
    memcpy(row, values, sizeof values);
}

/* Steps the balls and crates at a fixed rate, and notes the water each pushes aside for the waves. */
static void simulate_bodies(float seconds) {
    for (u32 i = 0; i < v.ball_count; i++) remember_pose(v.previous_balls[i], v.balls[i].position, v.balls[i].orientation);
    for (u32 i = 0; i < v.crate_count; i++) remember_pose(v.previous_crates[i], v.crates[i].position, v.crates[i].orientation);
    for (u32 i = 0; i < v.object_count; i++) object_matrix(v.objects[i].previous, v.objects[i].position, v.objects[i].orientation, v.objects[i].scale);
    if (seconds < v.physics_time || seconds - v.physics_time > 0.25f) v.physics_time = seconds;   /* the clock restarted, or a long stall */
    for (; v.physics_time + PHYSICS_STEP <= seconds; v.physics_time += PHYSICS_STEP) {
        float before[MAX_BALLS], falling[MAX_BALLS], crate_before[MAX_CRATES], crate_falling[MAX_CRATES];
        for (u32 i = 0; i < v.ball_count; i++) before[i] = ball_submerged_volume(&v.balls[i], &POOL), falling[i] = v.balls[i].velocity[1];
        for (u32 i = 0; i < v.crate_count; i++) crate_before[i] = crate_submerged_volume(&v.crates[i], &POOL), crate_falling[i] = v.crates[i].velocity[1];
        physics_step(v.balls, v.ball_count, &v.bvh, &POOL, PHYSICS_STEP);
        crates_step(v.crates, v.crate_count, v.balls, v.ball_count, &v.bvh, &POOL, PHYSICS_STEP);
        step_thrown_objects();
        for (u32 i = 0; i < v.ball_count; i++)
            stir(v.wake[i], before[i], ball_submerged_volume(&v.balls[i], &POOL), 2 * v.balls[i].radius, falling[i]);
        for (u32 i = 0; i < v.crate_count; i++)
            stir(v.crate_wake[i], crate_before[i], crate_submerged_volume(&v.crates[i], &POOL), 2 * v.crates[i].half[0], crate_falling[i]);
    }

    for (u32 i = 0; i < v.object_count; i++) {   /* where the physics left the thrown ones */
        Object *o = &v.objects[i];
        if (!o->thrown) continue;
        float offset[3];
        for (int k = 0; k < 4; k++) o->orientation[k] = o->body.orientation[k];
        body_offset(o, offset);
        for (int k = 0; k < 3; k++) o->position[k] = o->body.position[k] - offset[k];
    }

    float data[MAX_BALLS + MAX_CRATES][24];   /* balls, then crates */
    for (u32 i = 0; i < v.ball_count; i++) {
        static const float COLORS[4][4] = { { 0.55f, 0.12f, 0.08f, 0 }, { 0.12f, 0.25f, 0.5f, 0 }, { 0.6f, 0.45f, 0.1f, 0 }, { 0.15f, 0.4f, 0.18f, 0 } };
        body_row(data[i], v.balls[i].position, v.balls[i].radius, v.balls[i].orientation, v.previous_balls[i], COLORS[i % 4], v.wake[i]);
    }
    for (u32 i = 0; i < v.crate_count; i++) {
        const Crate *c = &v.crates[i];
        float half[4] = { c->half[0], c->half[1], c->half[2], (float)i };   /* w: which crate, to vary the wood */
        body_row(data[v.ball_count + i], c->position, c->half[0], c->orientation, v.previous_crates[i], half, v.crate_wake[i]);
    }
    gl.BindBuffer(GL_SHADER_STORAGE_BUFFER, v.ball_buffer);
    gl.BufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (i64)((v.ball_count + v.crate_count) * sizeof data[0]), data);
    for (u32 i = 0; i < v.ball_count; i++) v.wake[i][0] = v.wake[i][1] = 0;   /* handed to the waves this frame */
    for (u32 i = 0; i < v.crate_count; i++) v.crate_wake[i][0] = v.crate_wake[i][1] = 0;
}

static void update_probes(void) {
    /* The scene stands still, so once the probes have caught up with the sun (about ten updates
       each, at the 0.8 blend) they only need refreshing slowly; the cost stays even frame to frame. */
    v.probe_step = v.frames_since_sun++ < 240 ? 16 : 64;
    u32 phase = v.frame_number % v.probe_step, count = (v.probe_total - phase + v.probe_step - 1) / v.probe_step;
    gl.UseProgram(v.probe_trace_program);
    bind(0, GL_TEXTURE_2D, v.shadow_map);
    bind(1, GL_TEXTURE_CUBE_MAP, v.sky_cube);
    bind(2, GL_TEXTURE_2D, v.irradiance_atlas);
    bind(3, GL_TEXTURE_2D, v.distance_atlas);
    bind(4, GL_TEXTURE_CUBE_MAP_ARRAY, v.light_shadows);
    gl.BindImageTexture(0, v.ray_results, 0, 0, 0, GL_WRITE_ONLY, GL_RGBA16F);
    gl.Uniform1ui(1, phase);
    gl.Uniform1ui(2, v.probe_step);
    gl.Uniform1i(3, v.probes_fresh);
    gl.DispatchCompute(count * PROBE_RAYS / 64, 1, 1);
    gl.MemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    mark("probe rays");

    u32 programs[2] = { v.probe_irradiance_program, v.probe_distance_program }, atlases[2] = { v.irradiance_atlas, v.distance_atlas };
    u32 formats[2] = { GL_RGBA16F, GL_RG16F };
    gl.BindImageTexture(0, v.ray_results, 0, 0, 0, GL_READ_ONLY, GL_RGBA16F);
    for (int i = 0; i < 2; i++) {
        gl.UseProgram(programs[i]);
        gl.BindImageTexture(1, atlases[i], 0, 0, 0, GL_READ_WRITE, formats[i]);
        gl.Uniform1ui(1, phase);
        gl.Uniform1ui(2, v.probe_step);
        gl.Uniform1i(3, v.probes_fresh);
        gl.DispatchCompute(count, 1, 1);
        mark(i ? "probe distance" : "probe irradiance");
    }
    gl.MemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
    v.probes_fresh = 0;
}

/* Each local light's view of the scene in six directions, as distances. The scene and lights
   stand still, so this is drawn once. */
static void render_light_shadows(void) {
    static const float FACES[6][2][3] = {   /* the direction each cube face looks, and its up, as OpenGL lays out cube maps */
        { { 1, 0, 0 }, { 0, -1, 0 } }, { { -1, 0, 0 }, { 0, -1, 0 } }, { { 0, 1, 0 }, { 0, 0, 1 } },
        { { 0, -1, 0 }, { 0, 0, -1 } }, { { 0, 0, 1 }, { 0, -1, 0 } }, { { 0, 0, -1 }, { 0, -1, 0 } },
    };
    const float near = 0.02f;
    float projection[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, (LIGHT_RANGE + near) / (near - LIGHT_RANGE), -1, 0, 0, 2 * LIGHT_RANGE * near / (near - LIGHT_RANGE), 0 };
    gl.BindFramebuffer(GL_FRAMEBUFFER, v.light_shadow_target);
    gl.Viewport(0, 0, LIGHT_SHADOW_SIZE, LIGHT_SHADOW_SIZE);
    gl.Enable(GL_DEPTH_TEST);
    gl.DepthFunc(GL_LESS);
    gl.UseProgram(v.light_shadow_program);
    for (u32 i = 0; i < LIGHT_COUNT; i++) {
        gl.Uniform3f(3, LIGHTS[i].position[0], LIGHTS[i].position[1], LIGHTS[i].position[2]);
        for (u32 face = 0; face < 6; face++) {
            float right[3], view[16], transform[16];
            cross3(right, FACES[face][0], FACES[face][1]);
            view_matrix(view, LIGHTS[i].position, right, FACES[face][1], FACES[face][0]);
            multiply(transform, projection, view);
            gl.FramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, v.light_shadows, 0, (i32)(i * 6 + face));
            gl.Clear(GL_DEPTH_BUFFER_BIT);
            gl.UniformMatrix4fv(0, 1, 0, transform);
            draw_scene(1);
        }
    }
    gl.Disable(GL_DEPTH_TEST);
}

/* Steps the pool's waves at a fixed rate, which the wave equation needs to stay stable. */
static void simulate_water(float seconds) {
    if (seconds < v.wave_time || seconds - v.wave_time > 0.25f) v.wave_time = seconds;   /* the clock restarted, or a long stall */
    gl.Enable(GL_PROGRAM_POINT_SIZE);
    gl.BlendFunc(GL_ONE, GL_ONE);
    for (; v.wave_time + WAVE_STEP <= seconds; v.wave_time += WAVE_STEP) {
        u32 next = v.wave_current ^ 1;
        gl.UseProgram(v.wave_program);
        bind(0, GL_TEXTURE_2D, v.wave[v.wave_current]);
        gl.BindImageTexture(0, v.wave[next], 0, 0, 0, GL_WRITE_ONLY, GL_RGBA32F);
        gl.DispatchCompute((WAVE_WIDTH + 7) / 8, (WAVE_HEIGHT + 7) / 8, 1);
        gl.MemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
        gl.UseProgram(v.impact_program);   /* then the drops that landed meanwhile */
        gl.Uniform1f(0, v.wave_time + WAVE_STEP);
        gl.BindFramebuffer(GL_FRAMEBUFFER, v.wave_target[next]);
        gl.Viewport(0, 0, WAVE_WIDTH, WAVE_HEIGHT);
        gl.Enable(GL_BLEND);
        gl.DrawArrays(GL_POINTS, 0, SPOUT_DROPLETS);
        gl.Disable(GL_BLEND);
        v.wave_current = next;
    }
    if (v.ball_count + v.crate_count) {   /* this frame's wakes, uploaded with the bodies */
        gl.UseProgram(v.wake_program);
        gl.BindFramebuffer(GL_FRAMEBUFFER, v.wave_target[v.wave_current]);
        gl.Viewport(0, 0, WAVE_WIDTH, WAVE_HEIGHT);
        gl.Enable(GL_BLEND);
        gl.DrawArrays(GL_POINTS, 0, (i32)(v.ball_count + v.crate_count));
        gl.Disable(GL_BLEND);
    }
}

/* The fountain's drops, see-through, blended over the lit image and hidden behind what is nearer. */
static void draw_spray(u32 current) {
    gl.BindFramebuffer(GL_FRAMEBUFFER, v.spray_target);
    gl.Enable(GL_DEPTH_TEST);
    gl.DepthMask(0);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    gl.UseProgram(v.spray_program);
    gl.Uniform1i(0, v.history_valid);
    bind(0, GL_TEXTURE_2D, v.history[current ^ 1]);
    bind(1, GL_TEXTURE_2D, v.shadow_map);
    bind(2, GL_TEXTURE_2D, v.irradiance_atlas);
    bind(3, GL_TEXTURE_2D, v.distance_atlas);
    bind(4, GL_TEXTURE_CUBE_MAP, v.specular_cube);
    bind(5, GL_TEXTURE_2D, v.fog);
    bind(6, GL_TEXTURE_2D, v.wave[v.wave_current]);
    gl.DrawArraysInstanced(GL_TRIANGLES, 0, 6, SPRAY_DROPLETS + FOAM_BUBBLES);   /* drops and bubbles, two triangles each */
    gl.BlendFunc(GL_ONE, GL_ONE);   /* fire only adds light */
    gl.UseProgram(v.flame_program);
    gl.DrawArraysInstanced(GL_TRIANGLES, 0, 6, LIGHT_COUNT - 1);   /* every light after the lantern is a fire */
    gl.Disable(GL_BLEND);
    gl.DepthMask(1);
    gl.Disable(GL_DEPTH_TEST);
}

static void draw_screen(void);

static void render_frame(float seconds) {
    update_camera_matrices();
    v.uniforms.camera[3] = seconds;
    v.uniforms.resolution[0] = (float)v.render_width;
    v.uniforms.resolution[1] = (float)v.render_height;
    v.uniforms.resolution[2] = 1.0f / (float)v.render_width;
    v.uniforms.resolution[3] = 1.0f / (float)v.render_height;
    v.uniforms.options[0] = v.features;
    v.uniforms.options[1] = v.frame_number;
    v.uniforms.options[2] = LIGHT_COUNT;
    for (u32 i = 0; i < LIGHT_COUNT; i++) {
        /* fire flickers: a few unrelated wobbles summed */
        float flicker = LIGHTS[i].fire ? 0.82f + 0.1f * sine(seconds * 13.0f + (float)i * 1.7f)
                                           + 0.05f * sine(seconds * 31.7f + (float)i * 4.1f) + 0.03f * sine(seconds * 71.0f + (float)i) : 1.0f;
        for (int k = 0; k < 3; k++) {
            v.uniforms.light_position[i][k] = LIGHTS[i].position[k];
            v.uniforms.light_color[i][k] = LIGHTS[i].color[k] * flicker;
        }
    }
    random_rotation(v.uniforms.ray_rotation);
    gl.BindBuffer(GL_UNIFORM_BUFFER, v.uniform_buffer);
    gl.BufferSubData(GL_UNIFORM_BUFFER, 0, sizeof v.uniforms, &v.uniforms);
    mark("start");
    double frame_cpu = now_seconds();
    if (v.sun_changed) render_sun_dependent();
    mark("sun, sky and shadow map");
    double cpu_start = now_seconds();
    simulate_bodies(seconds);
    if (profile.on) print_milliseconds("    CPU physics ", now_seconds() - cpu_start);
    update_moving_shadows();
    mark("moving shadows");
    if (v.features & INDIRECT) update_probes();
    mark("light probes, the rest");
    simulate_water(seconds);
    mark("water");

    gl.BindFramebuffer(GL_FRAMEBUFFER, v.gbuffer_target);
    gl.Viewport(0, 0, (i32)v.render_width, (i32)v.render_height);
    gl.Enable(GL_DEPTH_TEST);
    gl.DepthFunc(GL_LESS);
    gl.ClearColor(0, 0, 0, 0);
    gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    gl.UseProgram(v.gbuffer_program);
    gl.UniformMatrix4fv(0, 1, 0, v.uniforms.view_projection);
    bind(3, GL_TEXTURE_2D, v.wave[v.wave_current]);
    draw_scene(0);
    draw_bodies(v.ball_program, v.crate_program, v.uniforms.view_projection);
    draw_objects(v.object_program, v.uniforms.view_projection, 0);
    gl.Disable(GL_DEPTH_TEST);
    mark("g-buffer");

    gl.UseProgram(v.occlusion_program);
    bind(0, GL_TEXTURE_2D, v.depth);
    bind(1, GL_TEXTURE_2D, v.normal);
    fullscreen(v.occlusion_target, v.render_width, v.render_height);
    mark("ambient occlusion");

    gl.UseProgram(v.fog_program);
    bind(0, GL_TEXTURE_2D, v.depth);
    bind(1, GL_TEXTURE_2D, v.shadow_map);
    bind(2, GL_TEXTURE_2D, v.irradiance_atlas);
    bind(3, GL_TEXTURE_2D, v.distance_atlas);
    bind(4, GL_TEXTURE_CUBE_MAP_ARRAY, v.light_shadows);
    fullscreen(v.fog_target, v.render_width / 2, v.render_height / 2);
    mark("fog");

    gl.UseProgram(v.reflection_program);
    bind(0, GL_TEXTURE_2D, v.shadow_map);
    bind(1, GL_TEXTURE_CUBE_MAP, v.sky_cube);
    bind(2, GL_TEXTURE_2D, v.irradiance_atlas);
    bind(3, GL_TEXTURE_2D, v.distance_atlas);
    bind(4, GL_TEXTURE_CUBE_MAP_ARRAY, v.light_shadows);
    bind(5, GL_TEXTURE_2D, v.depth);
    bind(6, GL_TEXTURE_2D, v.normal);
    gl.BindImageTexture(0, v.reflections, 0, 0, 0, GL_WRITE_ONLY, GL_RGBA16F);
    gl.DispatchCompute((v.render_width / 4 + 7) / 8, (v.render_height / 4 + 7) / 8, 1);
    gl.MemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
    mark("ray-traced reflections");

    gl.UseProgram(v.lighting_program);
    bind(0, GL_TEXTURE_2D, v.albedo);
    bind(1, GL_TEXTURE_2D, v.normal);
    bind(2, GL_TEXTURE_2D, v.depth);
    bind(3, GL_TEXTURE_2D, v.occlusion);
    bind(4, GL_TEXTURE_CUBE_MAP, v.specular_cube);
    bind(5, GL_TEXTURE_2D, v.shadow_map);
    bind(6, GL_TEXTURE_2D, v.irradiance_atlas);
    bind(7, GL_TEXTURE_2D, v.distance_atlas);
    bind(8, GL_TEXTURE_2D, v.fog);
    bind(9, GL_TEXTURE_2D, v.shadow_map);
    gl.BindSampler(9, v.plain_depth_sampler);
    u32 current = v.frame_number & 1;
    bind(10, GL_TEXTURE_2D, v.history[current ^ 1]);
    bind(11, GL_TEXTURE_CUBE_MAP_ARRAY, v.light_shadows);
    bind(12, GL_TEXTURE_2D, v.reflections);
    gl.Uniform1i(0, v.history_valid);
    fullscreen(v.lit_target, v.render_width, v.render_height);
    gl.BindSampler(9, 0);
    mark("lighting");
    draw_spray(current);
    mark("spray and flames");
    u32 anti_aliasing_input = v.lit;
    if (v.features & LENS) {
        gl.UseProgram(v.depth_of_field_program);
        gl.Uniform4f(0, (float)v.render_width, (float)v.render_height, 1.0f / (float)v.render_width, 1.0f / (float)v.render_height);
        bind(0, GL_TEXTURE_2D, v.lit);
        bind(1, GL_TEXTURE_2D, v.depth);
        fullscreen(v.focused_target, v.render_width, v.render_height);
        anti_aliasing_input = v.focused;
    }
    mark("depth of field");

    gl.UseProgram(v.anti_aliasing_program);
    gl.Uniform1i(0, v.history_valid);
    gl.Uniform3f(1, v.jitter[0], v.jitter[1], 0);   /* geometry moved by minus this, so each sample shows the scene this far over */
    gl.Uniform4f(2, (float)v.width, (float)v.height, 1.0f / (float)v.width, 1.0f / (float)v.height);
    bind(0, GL_TEXTURE_2D, anti_aliasing_input);
    bind(1, GL_TEXTURE_2D, v.history[current ^ 1]);
    bind(2, GL_TEXTURE_2D, v.depth);
    bind(3, GL_TEXTURE_2D, v.motion);
    fullscreen(v.history_target[current], v.width, v.height);
    v.history_valid = 1;
    mark("anti-aliasing");

    gl.UseProgram(v.motion_blur_program);
    gl.Uniform4f(0, (float)v.width, (float)v.height, 1.0f / (float)v.width, 1.0f / (float)v.height);
    bind(0, GL_TEXTURE_2D, v.history[current]);
    bind(1, GL_TEXTURE_2D, v.depth);
    bind(2, GL_TEXTURE_2D, v.motion);
    fullscreen(v.lens_target, v.width, v.height);
    mark("motion blur");

    gl.UseProgram(v.bloom_down_program);
    for (int i = 0; i < BLOOM_LEVELS; i++) {
        gl.Uniform1i(0, i == 0);
        bind(0, GL_TEXTURE_2D, i == 0 ? v.lens : v.bloom[i - 1]);
        fullscreen(v.bloom_target[i], v.width >> (i + 1), v.height >> (i + 1));
    }
    gl.UseProgram(v.bloom_up_program);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_ONE, GL_ONE);
    for (int i = BLOOM_LEVELS - 1; i > 0; i--) {
        bind(0, GL_TEXTURE_2D, v.bloom[i]);
        fullscreen(v.bloom_target[i - 1], v.width >> i, v.height >> i);
    }
    gl.Disable(GL_BLEND);
    mark("bloom");

    gl.UseProgram(v.exposure_program);
    gl.Uniform1f(0, v.exposure_adaptation);
    bind(0, GL_TEXTURE_2D, v.bloom[3]);
    gl.DispatchCompute(1, 1, 1);
    gl.MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    gl.UseProgram(v.final_program);
    bind(0, GL_TEXTURE_2D, v.lens);
    bind(1, GL_TEXTURE_2D, v.bloom[0]);
    fullscreen(v.output_target, v.width, v.height);
    draw_screen();
    mark("exposure, final and 2D");
    if (profile.on) print_milliseconds("    CPU to submit the frame ", now_seconds() - frame_cpu);
    v.frame_number++;
}

/* Starts copying the finished frame to the CPU; returns the previous frame's pixels (or 0), whose copy is done by now. */
static const u32 *read_frame(int wait_for_this_frame) {
    u32 slot = v.frame_number & 1;
    gl.BindFramebuffer(GL_FRAMEBUFFER, v.output_target);
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER, v.readback[slot]);
    gl.ReadPixels(0, 0, (i32)v.width, (i32)v.height, GL_BGRA, GL_UNSIGNED_BYTE, 0);
    if (!wait_for_this_frame) {
        slot ^= 1;
        if (v.frame_number < 2) return 0;
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, v.readback[slot]);
    }
    return gl.MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (i64)v.width * v.height * 4, GL_MAP_READ_BIT);
}

static void release_frame(void) {
    gl.UnmapBuffer(GL_PIXEL_PACK_BUFFER);
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
}

/* ---------------------------------------------------------------- viewing */

typedef struct { float x, y, z, yaw, pitch; } Viewpoint;

static const Viewpoint VIEWPOINTS[] = {   /* for screenshots */
    { -11.0f, 1.7f, -0.3f, 1.5708f, 0.08f },   /* through the arch: sun shaft */
    { 8.0f, 1.6f, 3.6f, -1.25f, 0.05f },       /* lower arcade */
    { -9.5f, 6.2f, -4.0f, 1.2f, -0.12f },      /* upper gallery */
    { -6.0f, 1.6f, -0.4f, 1.5708f, 0.42f },    /* courtyard, looking up the galleries */
    { 0.5f, 1.4f, 0.0f, 0.0f, 1.15f },         /* straight up at the sky */
    { 6.0f, 6.4f, 4.6f, -0.9f, -0.35f },       /* from the gallery, down into the courtyard */
    { 2.9f, 0.8f, -0.75f, -1.42f, -0.08f },    /* low along the pool */
    { 0.45f, 0.75f, -0.25f, -1.5708f, -0.3f }, /* close on where the fountain lands */
    { 3.9f, 1.3f, 0.2f, 0.0f, -0.12f },        /* a hanging fire bowl in the arcade */
    { 1.9f, 1.1f, 1.5f, -1.5708f, -0.3f },     /* the crates and balls dropped beside the pool */
};

static void place_camera(const Viewpoint *at) {
    v.camera[0] = at->x, v.camera[1] = at->y, v.camera[2] = at->z, v.yaw = at->yaw, v.pitch = at->pitch;
    v.history_valid = 0;
}

/* ---------------------------------------------------------------- game.h */

int key_held(u32 key) { return key < 256 && input.down[key]; }
int key_pressed(u32 key) { return key < 256 && input.down[key] && !v.was_down[key]; }

void mouse_moved(float *x, float *y) {
    *x = input.look_x, *y = input.look_y;
    input.look_x = input.look_y = 0;
}

void mouse_position(float *x, float *y) { *x = input.pointer_x, *y = input.pointer_y; }
int mouse_held(u32 button) { return button < 3 && input.buttons[button]; }
int mouse_pressed(u32 button) { return button < 3 && input.buttons[button] && !v.was_button[button]; }

void camera_place(const float position[3], float yaw, float pitch) {
    for (int i = 0; i < 3; i++) v.camera[i] = position[i];
    v.yaw = yaw;
    v.pitch = pitch > 1.5f ? 1.5f : pitch < -1.5f ? -1.5f : pitch;
}

void camera_where(float position[3], float *yaw, float *pitch) {
    for (int i = 0; i < 3; i++) position[i] = v.camera[i];
    *yaw = v.yaw, *pitch = v.pitch;
}

void sun_place(float elevation, float azimuth) {
    v.sun_elevation = elevation > 1.5f ? 1.5f : elevation < 0.02f ? 0.02f : elevation;
    v.sun_azimuth = azimuth;
    update_sun();
}

void sun_where(float *elevation, float *azimuth) { *elevation = v.sun_elevation, *azimuth = v.sun_azimuth; }

u32 effects(void) { return v.features; }

void effects_set(u32 features) {
    v.features = features & ALL_EFFECTS;
    v.history_valid = 0;   /* the last frame was drawn another way */
}

/* ---------------------------------------------------------------- the 2D layer */

static void read_font(void) {   /* before game_start, so a game can measure text there */
    v.font = (const FontHeader *)font_sdf;
    if (v.font->magic != 0x31464453 /* SDF1 */) fail("font.sdf is not a font font_bake.py made");
    v.font_glyphs = (const FontGlyph *)(v.font + 1);
}

static void upload_image(ScreenImage *image) {   /* mipmapped, so it stays smooth drawn small */
    u32 levels = 1;
    while ((image->width | image->height) >> levels) levels++;
    image->texture = texture(GL_TEXTURE_2D, GL_RGBA8, image->width, image->height, levels, GL_LINEAR);
    gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (i32)image->width, (i32)image->height, GL_RGBA, GL_UNSIGNED_BYTE, image->pixels);
    gl.GenerateMipmap(GL_TEXTURE_2D);
    release_memory(image->pixels, (u64)image->width * image->height * 4);
    image->pixels = 0;
}

static void create_screen(void) {
    v.font_atlas = texture(GL_TEXTURE_2D, GL_R8, v.font->atlas_width, v.font->atlas_height, 1, GL_LINEAR);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (i32)v.font->atlas_width, (i32)v.font->atlas_height, GL_RED, GL_UNSIGNED_BYTE,
                     (const u8 *)(v.font_glyphs + v.font->glyph_count));
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    v.screen_buffer = storage_buffer(6, sizeof v.quads, 0);
    gl.BufferData(GL_SHADER_STORAGE_BUFFER, sizeof v.quads, 0, GL_DYNAMIC_DRAW);   /* rewritten every frame */
    for (u32 i = 0; i < v.image_count; i++) upload_image(&v.images[i]);   /* those game_start loaded */
    v.screen_ready = 1;
}

static void screen_quad(u32 texture, const float rect[4], const float source[4], const float color[4], float kind, float radius) {
    if (v.quad_count == MAX_QUADS) return;   /* past the cap the rest of the frame's 2D goes undrawn */
    ScreenQuad *q = &v.quads[v.quad_count];
    for (int i = 0; i < 4; i++) q->rect[i] = rect[i], q->source[i] = source[i], q->color[i] = color[i];
    q->kind[0] = kind, q->kind[1] = radius, q->kind[2] = q->kind[3] = 0;
    v.quad_textures[v.quad_count++] = texture;
}

static const FontGlyph *font_glyph(char c) {   /* characters the font lacks show as '?' */
    u32 index = (u32)(u8)c - v.font->first;
    return &v.font_glyphs[index < v.font->glyph_count ? index : '?' - v.font->first];
}

void text_draw(const char *text, float x, float y, float size, const float color[4]) {
    float scale = size / v.font->size, pen_x = x, baseline = y + v.font->ascent * scale;
    for (const char *c = text; *c; c++) {
        if (*c == '\n') {
            pen_x = x, baseline += v.font->line_height * scale;
            continue;
        }
        const FontGlyph *g = font_glyph(*c);
        if (g->width > 2 * v.font->spread) {   /* the space has nothing to draw */
            float rect[4] = { pen_x + g->x * scale, baseline + g->y * scale, g->width * scale, g->height * scale };
            float source[4] = { (float)g->atlas_x, (float)g->atlas_y, g->width, g->height };
            screen_quad(v.font_atlas, rect, source, color, QUAD_GLYPH, 0);
        }
        pen_x += g->advance * scale;
    }
}

void screen_size(float *width, float *height) { *width = (float)v.width, *height = (float)v.height; }

float text_width(const char *text, float size) {
    float line = 0, widest = 0;
    for (const char *c = text; *c; c++) {
        line = *c == '\n' ? 0 : line + font_glyph(*c)->advance;
        if (line > widest) widest = line;
    }
    return widest * size / v.font->size;
}

void rect_draw(float x, float y, float width, float height, float radius, const float color[4]) {
    const float rect[4] = { x, y, width, height }, none[4] = { 0, 0, 1, 1 };
    screen_quad(v.font_atlas, rect, none, color, QUAD_RECT, radius);   /* any texture: a rectangle reads none */
}

u32 image_load(const char *path) {
    if (v.image_count == MAX_IMAGES) fail("image_load: 64 images at most");
    u64 size;
    const u8 *file = read_file(path, &size);
    Image decoded;
    if (!file || !(decode_png(file, size, &decoded) || decode_jpeg(file, size, &decoded))) {
        print(path);
        fail(": not a PNG or JPEG image this engine can read");
    }
    ScreenImage *image = &v.images[v.image_count];
    *image = (ScreenImage){ 0, decoded.width, decoded.height, decoded.pixels };
    if (v.screen_ready) upload_image(image);   /* otherwise when the GPU is ready */
    return v.image_count++;
}

void image_size(u32 image, float *width, float *height) {
    *width = (float)v.images[image].width, *height = (float)v.images[image].height;
}

void sprite_draw(u32 image, float x, float y, float width, float height, const float color[4]) {
    const ScreenImage *i = &v.images[image];
    const float rect[4] = { x, y, width, height }, source[4] = { 0, 0, (float)i->width, (float)i->height };
    screen_quad(i->texture, rect, source, color, QUAD_IMAGE, 0);
}

/* ponytail: one look for every button; a game wanting its own builds it from rect_draw, text_draw and the mouse. */
int button_draw(const char *label, float x, float y, float width, float height) {
    static const float REST[4] = { 0.08f, 0.09f, 0.11f, 0.72f }, HOVER[4] = { 0.2f, 0.23f, 0.28f, 0.85f }, HELD[4] = { 0.32f, 0.4f, 0.5f, 0.9f };
    static const float LABEL[4] = { 0.95f, 0.96f, 0.98f, 1 };
    int over = input.pointer_x >= x && input.pointer_x < x + width && input.pointer_y >= y && input.pointer_y < y + height;
    rect_draw(x, y, width, height, height * 0.25f, !over ? REST : input.buttons[MOUSE_LEFT] ? HELD : HOVER);
    float size = height * 0.45f;
    text_draw(label, x + (width - text_width(label, size)) * 0.5f, y + (height - v.font->line_height * size / v.font->size) * 0.5f, size, LABEL);
    return over && mouse_pressed(MOUSE_LEFT);
}

static void draw_screen(void) {   /* over the finished frame, in the order drawn, then forgotten */
    if (!v.quad_count) return;
    gl.BindBuffer(GL_SHADER_STORAGE_BUFFER, v.screen_buffer);
    gl.BufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (i64)(v.quad_count * sizeof v.quads[0]), v.quads);
    gl.UseProgram(v.screen_program);
    gl.Uniform4f(0, (float)v.width, (float)v.height, 1.0f / (float)v.width, 1.0f / (float)v.height);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    gl.BindFramebuffer(GL_FRAMEBUFFER, v.output_target);
    gl.Viewport(0, 0, (i32)v.width, (i32)v.height);
    for (u32 first = 0, last; first < v.quad_count; first = last) {   /* one draw for each run of quads with the same texture */
        for (last = first + 1; last < v.quad_count && v.quad_textures[last] == v.quad_textures[first];) last++;
        bind(0, GL_TEXTURE_2D, v.quad_textures[first]);
        gl.DrawArrays(GL_TRIANGLES, (i32)(first * 6), (i32)((last - first) * 6));
    }
    gl.Disable(GL_BLEND);
    v.quad_count = 0;
}

static void save_view(const char *path) {
    const u32 *pixels = read_frame(1);
    u32 *rgb = allocate_memory((u64)v.width * v.height * 4);
    for (u64 i = 0; i < (u64)v.width * v.height; i++) rgb[i] = pixels[i] & 0xFFFFFF;
    release_frame();
    save_png(path, rgb, v.width, v.height);
    release_memory(rgb, (u64)v.width * v.height * 4);
}


/* ---------------------------------------------------------------- the pool */

/* Sponza has no water, so the viewer adds a stone basin of it down the courtyard. */
#define POOL_BOXES 6
#define GLOWS 1   /* the lantern; the fires are drawn as flames by draw_spray */
#define POOL_VERTICES ((POOL_BOXES + GLOWS) * 24 + 4)   /* the boxes, the glowing ones, the water */
#define POOL_INDICES ((POOL_BOXES + GLOWS) * 36 + 6)

static void add_quad(Scene *s, const float corner[4][3], const float normal[3]) {
    u32 first = s->vertex_count;
    for (int i = 0; i < 4; i++) {
        SceneVertex *vertex = &s->vertices[s->vertex_count++];
        memcpy(vertex->position, corner[i], sizeof vertex->position);
        memcpy(vertex->normal, normal, sizeof vertex->normal);
        int along = normal[0] != 0 ? 2 : 0, up = normal[1] != 0 ? 2 : 1;   /* texture laid on the face's own plane */
        vertex->uv[0] = corner[i][along] * 0.5f;
        vertex->uv[1] = corner[i][up] * 0.5f;
    }
    static const u32 ORDER[6] = { 0, 1, 2, 0, 2, 3 };
    for (int i = 0; i < 6; i++) s->indices[s->index_count++] = first + ORDER[i];
}

static void add_box(Scene *s, const float low[3], const float high[3]) {
    for (int axis = 0; axis < 3; axis++)
        for (int side = 0; side < 2; side++) {
            int a = (axis + 1) % 3, b = (axis + 2) % 3;
            float normal[3] = { 0, 0, 0 }, corner[4][3];
            normal[axis] = side ? 1.0f : -1.0f;
            for (int i = 0; i < 4; i++) {
                int u = i == 1 || i == 2, w = i >= 2;
                if (!side) u = !u;   /* both faces wind counter-clockwise seen from outside */
                corner[i][axis] = side ? high[axis] : low[axis];
                corner[i][a] = u ? high[a] : low[a];
                corner[i][b] = w ? high[b] : low[b];
            }
            add_quad(s, corner, normal);
        }
}

static void grow(void **array, u64 old_bytes, u64 new_bytes) {
    void *bigger = allocate_memory(new_bytes);
    memcpy(bigger, *array, old_bytes);
    *array = bigger;   /* ponytail: the old arrays stay mapped; this happens once */
}

static void add_pool(Scene *s) {
    /* The basin wears the floor's stone: the material of the widest primitive at ground level. */
    u32 stone = 0;
    float widest = 0;
    for (u32 i = 0; i < s->primitive_count; i++) {
        const Primitive *p = &s->primitives[i];
        float area = (p->bounds_max[0] - p->bounds_min[0]) * (p->bounds_max[2] - p->bounds_min[2]);
        if (p->bounds_max[1] < 0.5f && area > widest) widest = area, stone = p->material;
    }
    grow((void **)&s->vertices, (u64)s->vertex_count * sizeof(SceneVertex), (u64)(s->vertex_count + POOL_VERTICES) * sizeof(SceneVertex));
    grow((void **)&s->indices, (u64)s->index_count * 4, (u64)(s->index_count + POOL_INDICES) * 4);
    grow((void **)&s->primitives, (u64)s->primitive_count * sizeof(Primitive), (u64)(s->primitive_count + 3) * sizeof(Primitive));
    grow((void **)&s->materials, (u64)s->material_count * sizeof(Material), (u64)(s->material_count + 2) * sizeof(Material));

    /* down the middle of the courtyard, clear of the plant pots on either side */
    const float x0 = -2.7f, x1 = 1.7f, z0 = -1.1f, z1 = 0.6f, rim = 0.45f, wall = 0.22f, water = 0.36f;   /* WATER_LEVEL in viewer.glsl */
    const float boxes[POOL_BOXES][2][3] = {
        { { x0, 0, z0 }, { x1, rim, z0 + wall } },
        { { x0, 0, z1 - wall }, { x1, rim, z1 } },
        { { x0, 0, z0 + wall }, { x0 + wall, rim, z1 - wall } },
        { { x1 - wall, 0, z0 + wall }, { x1, rim, z1 - wall } },
        { { -0.6f, 0, -0.4f }, { -0.4f, 1.1f, -0.1f } },   /* a plinth standing in the water; SPOUT in viewer.glsl is its top */
        { { -0.55f, rim, 0.44f }, { -0.45f, 1.0f, 0.54f } },   /* a post on the near rim, holding the lantern */
    };
    Primitive *basin = &s->primitives[s->primitive_count++];
    basin->first_index = s->index_count;
    for (int i = 0; i < POOL_BOXES; i++) add_box(s, boxes[i][0], boxes[i][1]);
    basin->index_count = s->index_count - basin->first_index;
    basin->material = stone;

    Material *pool_water = &s->materials[s->material_count];
    *pool_water = (Material){ .base_color = -1, .normal = -1, .metallic_roughness = -1,
                              .base_color_factor = { 0.02f, 0.035f, 0.03f, 1 }, .roughness = 0.02f, .water = 1 };
    Primitive *surface = &s->primitives[s->primitive_count++];
    surface->first_index = s->index_count;
    const float corner[4][3] = { { x0 + wall, water, z0 + wall }, { x0 + wall, water, z1 - wall },
                                 { x1 - wall, water, z1 - wall }, { x1 - wall, water, z0 + wall } };
    const float up[3] = { 0, 1, 0 };
    add_quad(s, corner, up);
    surface->index_count = 6;
    surface->material = POOL.material = s->material_count++;

    Material *glow = &s->materials[s->material_count];
    *glow = (Material){ .base_color = -1, .normal = -1, .metallic_roughness = -1, .base_color_factor = { 1, 0.62f, 0.3f, 1 }, .lamp = 1 };
    Primitive *lantern = &s->primitives[s->primitive_count++];
    lantern->first_index = s->index_count;
    const float lantern_low[3] = { -0.58f, 1.0f, 0.41f }, lantern_high[3] = { -0.42f, 1.16f, 0.57f };   /* LAMP in viewer.glsl is its centre */
    add_box(s, lantern_low, lantern_high);
    lantern->index_count = 36 * GLOWS;
    lantern->material = s->material_count++;

    for (u32 i = s->primitive_count - 3; i < s->primitive_count; i++)
        for (int axis = 0; axis < 3; axis++) {
            Primitive *p = &s->primitives[i];
            p->bounds_min[axis] = 1e30f, p->bounds_max[axis] = -1e30f;
            for (u32 k = p->first_index; k < p->first_index + p->index_count; k++) {
                float value = s->vertices[s->indices[k]].position[axis];
                if (value < p->bounds_min[axis]) p->bounds_min[axis] = value;
                if (value > p->bounds_max[axis]) p->bounds_max[axis] = value;
            }
        }
}

int viewer_main(const char *scene_path, int screenshot, int validate, int own, int vulkan) {
    own_shaders = own;
    on_vulkan = vulkan;
    double start = now_seconds();
    load_gltf(scene_path, &v.scene);
    add_pool(&v.scene);
    v.scene_primitives = v.scene.primitive_count;
    v.features = ALL_EFFECTS;
    v.sun_elevation = 1.2f;
    v.sun_azimuth = 1.2f;
    read_font();
    game_start();   /* the game loads its models now, before the scene goes to the GPU */
    print("Loaded ");
    print_number(v.scene.index_count / 3);
    print(" triangles, ");
    print_number(v.scene.image_count);
    print(" images in ");
    print_milliseconds("", now_seconds() - start);

    v.width = 1920;
    v.height = 1080;
    v.render_width = (u32)(v.width * RENDER_SCALE);
    v.render_height = (u32)(v.height * RENDER_SCALE);
    if (on_vulkan) vkgl_start(validate);
    else if (!gl_context_start(4, 6, validate)) fail("the scene viewer needs OpenGL 4.6");
    gl.Enable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    gl.Enable(GL_FRAMEBUFFER_SRGB);   /* the g-buffer's albedo is sRGB: encoded when drawn, decoded when read */
    gl.PixelStorei(GL_PACK_ALIGNMENT, 4);
    upload_scene();
    create_targets();
    create_programs();
    create_screen();
    v.random = 0x9E3779B9u;
    render_light_shadows();
    create_indirect_lighting();
    update_sun();
    print_milliseconds("Ready after ", now_seconds() - start);

    if (screenshot) {
        /* balls dropped into the pool and on to the courtyard floor, settled by the time the pool views come */
        static const float DROPS[6][3] = { { 0.6f, 2.0f, -0.3f }, { 1.1f, 3.0f, -0.6f }, { -1.6f, 2.5f, -0.2f },
                                           { 0.8f, 1.5f, 1.6f }, { 1.4f, 2.2f, -1.9f }, { -0.1f, 2.8f, 0.0f } };
        for (int i = 0; i < 6; i++) {
            float still[3] = { 0.3f * (float)(i % 3) - 0.3f, 0, 0.2f };
            ball_throw(DROPS[i], still);
        }
        /* two crates side by side past the pool's end, clear of the plant pots, with a third dropped on them, and one into the water */
        static const float CRATES[4][3] = { { 2.3f, 0.4f, -0.5f }, { 2.3f, 0.4f, -0.05f }, { 2.35f, 1.6f, -0.28f }, { -1.2f, 1.8f, -0.3f } };
        for (int i = 0; i < 4; i++) {
            float none[3] = { 0, 0, 0 }, tip[3] = { 0, 0, i == 3 ? 2.0f : 0 };
            crate_throw(CRATES[i], none, tip);
        }
        for (u32 i = 0; i < sizeof VIEWPOINTS / sizeof VIEWPOINTS[0]; i++) {
            place_camera(&VIEWPOINTS[i]);
            double frame_start = 0;
            u32 frames = i == 0 ? 400 : 60;   /* the first view also lets the light probes settle */
            for (u32 frame = 0; frame < frames; frame++) {   /* let anti-aliasing and exposure settle */
                v.exposure_adaptation = frame == 0 ? 1.0f : 0.1f;
                if (frame == frames - 1) gl.Finish(), frame_start = now_seconds(), profile.on = 1;
                game_update(1.0f / 30.0f);   /* no keys down: the game's text and its own motion only */
                render_frame((float)frame / 30.0f);
                if (frame == frames - 1) gl.Finish(), print_milliseconds("GPU frame time: ", now_seconds() - frame_start), print_profile(), profile.on = 0;
            }
            char path[64];
            append_text(append_number(append_text(path, "Scene View "), i + 1), ".png");
            save_view(path);
        }
        /* The first view again with effects taken away, to show what each one adds. */
        static const struct { u32 features; const char *path; } WITHOUT[] = {
            { SHADOWS | AMBIENT_OCCLUSION | BLOOM | ANTI_ALIASING, "Scene View 1 Without Bounce Light Or Fog.png" },
            { SHADOWS, "Scene View 1 Plain Sunlight Only.png" },
        };
        for (u32 i = 0; i < 2; i++) {
            v.features = WITHOUT[i].features;
            place_camera(&VIEWPOINTS[0]);
            for (u32 frame = 0; frame < 60; frame++) {
                v.exposure_adaptation = frame == 0 ? 1.0f : 0.1f;
                render_frame((float)frame / 30.0f);
            }
            save_view(WITHOUT[i].path);
        }
        /* The arcade and the pool at dusk, lit by the fires and the lantern. */
        v.features = SHADOWS | AMBIENT_OCCLUSION | INDIRECT | BLOOM | ANTI_ALIASING | FOG | REFLECTIONS | LENS;
        v.sun_elevation = 0.03f;
        update_sun();
        static const struct { u32 view; const char *path; } DUSK[] = { { 8, "Scene View 9 At Dusk.png" }, { 1, "Scene View 2 At Dusk.png" }, { 6, "Scene View 7 At Dusk.png" } };
        for (u32 i = 0; i < 3; i++) {
            place_camera(&VIEWPOINTS[DUSK[i].view]);
            for (u32 frame = 0; frame < (i == 0 ? 240u : 60u); frame++) {   /* the first lets the light probes catch up with the sunset */
                v.exposure_adaptation = frame == 0 ? 1.0f : 0.1f;
                render_frame((float)frame / 30.0f);
            }
            save_view(DUSK[i].path);
        }
    } else {
        window_open("FZEngine - Scene Viewer", v.width, v.height);
        window_fullscreen();
        for (u32 i = 0; i < 3; i++) {
            GpuBuffer buffer;
            u32 image = texture(GL_TEXTURE_2D, GL_RGBA8, v.width, v.height, 1, GL_NEAREST);
            if (!(on_vulkan ? vkgl_export_texture(image, &buffer) : gl_export_texture(image, &buffer)) || window_add_gpu_buffer(&buffer) != (int)i) break;
            v.shown[i] = image;
            v.shown_target[i] = target(1, &v.shown[i], 0);
            v.shown_count++;
        }
        print(v.shown_count ? "Frames go straight from the GPU to the screen\n" : "Frames are copied through the CPU\n");
        audio_start();
        double last = now_seconds(), fps_timer = last;
        float smooth_dt = 1.0f / 60.0f;
        u32 frames = 0, shots = 0;
        const u32 *pixels;
        while (window_wait()) {
            double now = now_seconds();
            float dt = (float)(now - last);
            last = now;
            /* moving by a smoothed frame time keeps motion even when one frame is late */
            smooth_dt += ((dt > 0.1f ? 0.1f : dt) - smooth_dt) * 0.1f;
            game_update(smooth_dt);
            memcpy(v.was_down, input.down, sizeof v.was_down);
            memcpy(v.was_button, input.buttons, sizeof v.was_button);
            float forward[3], right[3], up[3];
            camera_axes(forward, right, up);
            audio_mix(v.camera, right);
            v.exposure_adaptation = 1.0f - 1.0f / (1.0f + 3.0f * dt);   /* settles in about a second */
            int slot = v.shown_count ? window_free_buffer() : -1;
            if (slot >= 0) v.output_target = v.shown_target[slot];
            render_frame((float)(now - start));
            if (input.screenshot_requested) {
                input.screenshot_requested = 0;
                char path[64];
                append_text(append_number(append_text(path, "Scene Screenshot "), ++shots), ".png");
                save_view(path);
            }
            if (slot >= 0) {
                gl.Flush();   /* the desktop waits for the GPU to finish before showing it */
                window_present_gpu(slot);
            } else if ((pixels = read_frame(0))) {
                window_present(pixels, v.width, v.height);
                release_frame();
            }
            frames++;
            if (now - fps_timer >= 1) {
                print("fps ");
                print_number(frames);
                print("\n");
                frames = 0;
                fps_timer = now;
            }
        }
    }
    if (on_vulkan) vkgl_stop();
    else gl_context_stop();
    if (validate) {
        print_number(gl_debug_messages);
        print(on_vulkan ? " Vulkan validation messages\n" : " OpenGL validation messages\n");
    }
    return validate && gl_debug_messages ? 1 : 0;
}
