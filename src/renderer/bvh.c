/* A bounding volume hierarchy over the scene's triangles, so the GPU can trace
   rays through 260,000 triangles without testing each one. Built top-down,
   choosing each split by the surface area heuristic over 12 bins per axis
   (Wald, "On fast Construction of SAH-based Bounding Volume Hierarchies", 2007).
   Large triangles are first cut into pieces no longer than a metre or so, so
   their boxes do not overlap everything else (after Ernst & Greiner, "Early
   Split Clipping for Bounding Volume Hierarchies", 2007). */

#include "scene.h"

#define BINS 12
#define LEAF_MAX 8
#define LONGEST_EDGE 1.0f

typedef struct { float min[3], max[3]; } Box;

static void box_empty(Box *b) {
    for (int i = 0; i < 3; i++) b->min[i] = 1e30f, b->max[i] = -1e30f;
}

static void box_grow(Box *b, const float p[3]) {
    for (int i = 0; i < 3; i++) {
        if (p[i] < b->min[i]) b->min[i] = p[i];
        if (p[i] > b->max[i]) b->max[i] = p[i];
    }
}

static void box_merge(Box *b, const Box *other) {
    box_grow(b, other->min);
    box_grow(b, other->max);
}

static float box_area(const Box *b) {
    float x = b->max[0] - b->min[0], y = b->max[1] - b->min[1], z = b->max[2] - b->min[2];
    return x < 0 ? 0 : 2 * (x * y + y * z + z * x);
}

typedef struct { float corner[3][3]; u32 material; } Piece;

static struct {
    Piece *pieces;
    u32 *order;          /* triangle numbers, rearranged so each leaf's are consecutive */
    float *centroids;    /* three per triangle */
    Box *bounds;
} build;

static const float *corner(u32 piece, u32 which) { return build.pieces[piece].corner[which]; }

static float squared_distance(const float a[3], const float b[3]) {
    float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return x * x + y * y + z * z;
}

/* Halves the longest edge until every edge is short enough. Writes the pieces when out is not 0; returns how many. */
static u32 cut_triangle(const float a[3], const float b[3], const float c[3], u32 material, Piece *out) {
    float ab = squared_distance(a, b), bc = squared_distance(b, c), ca = squared_distance(c, a);
    float longest = ab > bc ? (ab > ca ? ab : ca) : (bc > ca ? bc : ca);
    if (longest <= LONGEST_EDGE * LONGEST_EDGE) {
        if (out) {
            memcpy(out->corner[0], a, 12);
            memcpy(out->corner[1], b, 12);
            memcpy(out->corner[2], c, 12);
            out->material = material;
        }
        return 1;
    }
    const float *p = a, *q = b, *r = c;   /* rotate so the longest edge is p-q, keeping the winding */
    if (longest == bc) p = b, q = c, r = a;
    else if (longest == ca) p = c, q = a, r = b;
    float middle[3] = { (p[0] + q[0]) * 0.5f, (p[1] + q[1]) * 0.5f, (p[2] + q[2]) * 0.5f };
    u32 first = cut_triangle(p, middle, r, material, out);
    return first + cut_triangle(middle, q, r, material, out ? out + first : 0);
}

/* Fills the node for order[start..end), returns where to split it, or 0 for a leaf. */
static u32 split_node(BvhNode *node, u32 start, u32 end) {
    Box box, centroid_box;
    box_empty(&box);
    box_empty(&centroid_box);
    for (u32 i = start; i < end; i++) {
        box_merge(&box, &build.bounds[build.order[i]]);
        box_grow(&centroid_box, &build.centroids[build.order[i] * 3]);
    }
    memcpy(node->min, box.min, sizeof box.min);
    memcpy(node->max, box.max, sizeof box.max);
    u32 count = end - start;
    float best_cost = (float)count * box_area(&box);   /* the cost of making this a leaf */
    int best_axis = -1;
    u32 best_bin = 0;
    for (int axis = 0; axis < 3; axis++) {
        float low = centroid_box.min[axis], extent = centroid_box.max[axis] - low;
        if (extent < 1e-6f) continue;
        Box bin_box[BINS];
        u32 bin_count[BINS] = { 0 };
        for (int b = 0; b < BINS; b++) box_empty(&bin_box[b]);
        for (u32 i = start; i < end; i++) {
            u32 t = build.order[i], b = (u32)((build.centroids[t * 3 + axis] - low) * (BINS / extent));
            if (b >= BINS) b = BINS - 1;
            bin_count[b]++;
            box_merge(&bin_box[b], &build.bounds[t]);
        }
        float right_area[BINS];
        u32 right_count[BINS];
        Box right;
        box_empty(&right);
        for (int b = BINS - 1, total = 0; b > 0; b--) {   /* everything at or after bin b goes right */
            box_merge(&right, &bin_box[b]);
            total += (int)bin_count[b];
            right_area[b] = box_area(&right);
            right_count[b] = (u32)total;
        }
        Box left;
        box_empty(&left);
        u32 left_count = 0;
        for (int b = 1; b < BINS; b++) {
            box_merge(&left, &bin_box[b - 1]);
            left_count += bin_count[b - 1];
            float cost = 0.5f * box_area(&box) + (float)left_count * box_area(&left) + (float)right_count[b] * right_area[b];
            if (left_count && right_count[b] && cost < best_cost) best_cost = cost, best_axis = axis, best_bin = (u32)b;
        }
    }
    if (best_axis < 0 && count <= LEAF_MAX) return 0;
    if (best_axis < 0) return start + count / 2;   /* identical centroids: split the list in half */

    float low = centroid_box.min[best_axis], scale = BINS / (centroid_box.max[best_axis] - low);
    u32 middle = start;
    for (u32 i = start; i < end; i++) {
        u32 t = build.order[i], b = (u32)((build.centroids[t * 3 + best_axis] - low) * scale);
        if ((b >= BINS ? BINS - 1 : b) < best_bin) {
            build.order[i] = build.order[middle];
            build.order[middle++] = t;
        }
    }
    return middle;
}

void build_bvh(const Scene *scene, const u8 *skip_primitive, Bvh *bvh) {
    u32 total = 0;
    for (int pass = 0; pass < 2; pass++) {   /* count the pieces, then make them */
        total = 0;
        for (u32 p = 0; p < scene->primitive_count; p++) {
            if (skip_primitive[p]) continue;
            const Primitive *primitive = &scene->primitives[p];
            for (u32 i = primitive->first_index; i < primitive->first_index + primitive->index_count; i += 3)
                total += cut_triangle(scene->vertices[scene->indices[i]].position, scene->vertices[scene->indices[i + 1]].position,
                                      scene->vertices[scene->indices[i + 2]].position, primitive->material,
                                      pass ? build.pieces + total : 0);
        }
        if (!pass) build.pieces = allocate_memory((u64)total * sizeof(Piece));
    }
    build.order = allocate_memory((u64)total * 4);
    build.centroids = allocate_memory((u64)total * 12);
    build.bounds = allocate_memory((u64)total * sizeof(Box));
    for (u32 t = 0; t < total; t++) {
        build.order[t] = t;
        box_empty(&build.bounds[t]);
        for (u32 c = 0; c < 3; c++) box_grow(&build.bounds[t], corner(t, c));
        for (int axis = 0; axis < 3; axis++)
            build.centroids[t * 3 + axis] = (corner(t, 0)[axis] + corner(t, 1)[axis] + corner(t, 2)[axis]) / 3;
    }

    bvh->nodes = allocate_memory((u64)total * 2 * sizeof(BvhNode));
    bvh->node_count = 1;
    u32 stack[BVH_MAX_DEPTH + 2][4] = { { 0, 0, total, 0 } }, pending = 1;   /* node, start, end, depth */
    while (pending) {
        pending--;
        u32 node = stack[pending][0], start = stack[pending][1], end = stack[pending][2], level = stack[pending][3];
        u32 middle = split_node(&bvh->nodes[node], start, end);
        if (!middle || level == BVH_MAX_DEPTH) {   /* the GPU's traversal stack bounds the depth */
            bvh->nodes[node].first = start;
            bvh->nodes[node].count = end - start;
            continue;
        }
        u32 left = bvh->node_count;
        bvh->node_count += 2;
        bvh->nodes[node].first = left;
        bvh->nodes[node].count = 0;
        u32 right_entry[4] = { left + 1, middle, end, level + 1 }, left_entry[4] = { left, start, middle, level + 1 };
        memcpy(stack[pending++], right_entry, sizeof right_entry);
        memcpy(stack[pending++], left_entry, sizeof left_entry);
    }

    bvh->triangle_count = total;
    bvh->triangles = allocate_memory((u64)total * sizeof(BvhTriangle));
    for (u32 i = 0; i < total; i++) {
        u32 t = build.order[i];
        BvhTriangle *out = &bvh->triangles[i];
        const float *a = corner(t, 0), *b = corner(t, 1), *c = corner(t, 2);
        for (int axis = 0; axis < 3; axis++) {
            out->position[axis] = a[axis];
            out->edge1[axis] = b[axis] - a[axis];
            out->edge2[axis] = c[axis] - a[axis];
        }
        u32 m = build.pieces[t].material;
        out->material = m | (scene->materials[m].double_sided ? 0x80000000u : 0);
    }
    release_memory(build.pieces, (u64)total * sizeof(Piece));
    release_memory(build.order, (u64)total * 4);
    release_memory(build.centroids, (u64)total * 12);
    release_memory(build.bounds, (u64)total * sizeof(Box));
}
