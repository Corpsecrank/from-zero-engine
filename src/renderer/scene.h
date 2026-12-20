/* The scene viewer: a glTF scene loaded by our own decoders and lit by the
   OpenGL renderer in viewer.c. Linux only so far: it needs read_file and the
   window's GPU buffers, which only linux.c supplies. */
#ifndef SCENE_H
#define SCENE_H

#include "engine.h"

typedef struct { float position[3], normal[3], uv[2]; } SceneVertex;   /* tangents come from screen derivatives */

typedef struct {
    u32 width, height, srgb;   /* srgb: used as a base colour, so its values are gamma encoded */
    u8 *pixels;                /* RGBA, 8 bits a channel, top row first */
} Image;

typedef struct {
    i32 base_color, normal, metallic_roughness;   /* image index, or -1 for none */
    float base_color_factor[4], metallic, roughness, alpha_cutoff;
    u32 alpha_mask;   /* glTF alphaMode MASK: cut out below alpha_cutoff */
    u32 double_sided;
    u32 water;        /* not from glTF: the viewer's own pool, shaded with moving ripples */
    u32 lamp;         /* not from glTF: the lantern by the pool, which glows */
} Material;

typedef struct {
    u32 first_index, index_count, material;
    float bounds_min[3], bounds_max[3];
} Primitive;

typedef struct {
    SceneVertex *vertices;
    u32 *indices;   /* absolute vertex numbers, three per triangle */
    Primitive *primitives;
    Material *materials;
    Image *images;
    u32 vertex_count, index_count, primitive_count, material_count, image_count;
    float bounds_min[3], bounds_max[3];
} Scene;

/* For ray tracing on the GPU; layouts match viewer.glsl. */
typedef struct { float min[3]; u32 first; float max[3]; u32 count; } BvhNode;   /* count 0: children at first, first + 1 */
typedef struct { float position[3]; u32 material; float edge1[3], unused1, edge2[3], unused2; } BvhTriangle;   /* material top bit: double-sided */
typedef struct { BvhNode *nodes; BvhTriangle *triangles; u32 node_count, triangle_count; } Bvh;
#define BVH_MAX_DEPTH 40

void build_bvh(const Scene *scene, const u8 *skip_primitive, Bvh *bvh);

/* physics.c */
typedef struct { float position[3], velocity[3], spin[3], orientation[4], radius, density; } Ball;   /* orientation: x, y, z, w */
typedef struct { float min[2], max[2], level; u32 material; } Pool;   /* the water: its extent on x and z, its surface height, and the material of its surface, which balls pass through */
void physics_step(Ball *balls, u32 count, const Bvh *bvh, const Pool *pool, float dt);
float ball_submerged_volume(const Ball *ball, const Pool *pool);
typedef struct { float position[3], velocity[3], spin[3], orientation[4], half[3], density, still; } Crate;   /* half: half its size along each axis; still: seconds it has barely moved */
void crates_step(Crate *crates, u32 count, Ball *balls, u32 ball_count, const Bvh *bvh, const Pool *pool, float dt);
float crate_submerged_volume(const Crate *crate, const Pool *pool);
void load_gltf(const char *path, Scene *scene);   /* fails with a message on anything it cannot read */
int decode_png(const u8 *file, u64 size, Image *image);
int decode_jpeg(const u8 *file, u64 size, Image *image);

/* audio.c: the mixer behind game.h's sounds */
void audio_start(void);
void audio_mix(const float listener[3], const float right[3]);   /* each frame: what the device wants, mixed */

int viewer_main(const char *scene_path, int screenshot, int validate, int own_shaders, int vulkan);
int viewer_check_shaders(void);   /* --check-shaders: every stage through spirv.c into Vulkan with validation */   /* own_shaders: through our compiler (shader.c) */

#endif
