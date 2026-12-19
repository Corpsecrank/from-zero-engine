/* The scene viewer: a glTF scene loaded by our own decoders and lit by the
   OpenGL renderer in viewer.c. Linux only for now. */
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

void load_gltf(const char *path, Scene *scene);   /* fails with a message on anything it cannot read */
int decode_png(const u8 *file, u64 size, Image *image);
int decode_jpeg(const u8 *file, u64 size, Image *image);

int viewer_main(const char *scene_path, int screenshot, int validate);

#endif
