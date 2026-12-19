/* Rigid balls that roll, bounce off each other and the scene, and float in the pool.
   Collisions use the ray-tracing BVH: a ball visits the nodes its bounding box touches and is
   pushed out of the nearest point of every triangle it overlaps (Ericson, "Real-Time Collision
   Detection", 2005, 5.1.5). Steps are small enough (1/240 s) that a thrown ball cannot pass
   through a wall between them. */

#include "engine.h"
#include "scene.h"

#define GRAVITY 9.81f
#define WATER_DENSITY 1000.0f
#define RESTITUTION 0.45f   /* how much of its speed into a surface a ball keeps bouncing back */
#define PI 3.14159265f

static float dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

static void closest_on_triangle(const float p[3], const BvhTriangle *t, float out[3]) {
    const float *a = t->position, *ab = t->edge1, *ac = t->edge2;
    float ap[3], bp[3], cp[3];
    for (int i = 0; i < 3; i++) ap[i] = p[i] - a[i], bp[i] = ap[i] - ab[i], cp[i] = ap[i] - ac[i];
    float d1 = dot(ab, ap), d2 = dot(ac, ap), d3 = dot(ab, bp), d4 = dot(ac, bp), d5 = dot(ab, cp), d6 = dot(ac, cp);
    float u = 0, w = 0;   /* the point is a + u * ab + w * ac */
    float vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
    if (d1 <= 0 && d2 <= 0) {
    } else if (d3 >= 0 && d4 <= d3) {
        u = 1;
    } else if (vc <= 0 && d1 >= 0 && d3 <= 0) {
        u = d1 / (d1 - d3);
    } else if (d6 >= 0 && d5 <= d6) {
        w = 1;
    } else if (vb <= 0 && d2 >= 0 && d6 <= 0) {
        w = d2 / (d2 - d6);
    } else if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) {
        w = (d4 - d3) / ((d4 - d3) + (d5 - d6)), u = 1 - w;
    } else {
        float scale = 1 / (va + vb + vc);
        u = vb * scale, w = vc * scale;
    }
    for (int i = 0; i < 3; i++) out[i] = a[i] + ab[i] * u + ac[i] * w;
}

/* A surface contact: out of the surface, bounce what was heading into it, and turn the sliding
   along it into rolling. */
static void resolve_contact(Ball *b, const float normal[3], float depth, float dt) {
    for (int i = 0; i < 3; i++) b->position[i] += normal[i] * depth;
    float into = dot(b->velocity, normal);
    if (into < 0)
        for (int i = 0; i < 3; i++) b->velocity[i] -= (1 + (into < -0.5f ? RESTITUTION : 0)) * into * normal[i];   /* slow contacts settle instead of jittering */
    float slide[3];
    into = dot(b->velocity, normal);
    for (int i = 0; i < 3; i++) slide[i] = (b->velocity[i] - into * normal[i]) * (1 - 2.0f * dt);   /* rolling resistance */
    for (int i = 0; i < 3; i++) b->velocity[i] = slide[i] + into * normal[i];
    /* rolling without slipping: spin = normal x slide / radius */
    b->spin[0] = (normal[1] * slide[2] - normal[2] * slide[1]) / b->radius;
    b->spin[1] = (normal[2] * slide[0] - normal[0] * slide[2]) / b->radius;
    b->spin[2] = (normal[0] * slide[1] - normal[1] * slide[0]) / b->radius;
}

static void collide_with_scene(Ball *b, const Bvh *bvh, const Pool *pool, float dt) {
    u32 stack[BVH_MAX_DEPTH + 4], depth = 0, node = 0;
    for (;;) {
        const BvhNode *n = &bvh->nodes[node];
        int touches = 1;
        for (int i = 0; i < 3; i++)
            if (b->position[i] + b->radius < n->min[i] || b->position[i] - b->radius > n->max[i]) touches = 0;
        if (touches && n->count) {
            for (u32 t = n->first; t < n->first + n->count; t++) {
                if ((bvh->triangles[t].material & 0x7FFFFFFFu) == pool->material) continue;
                float nearest[3], away[3];
                closest_on_triangle(b->position, &bvh->triangles[t], nearest);
                for (int i = 0; i < 3; i++) away[i] = b->position[i] - nearest[i];
                float distance_squared = dot(away, away);
                if (distance_squared >= b->radius * b->radius || distance_squared < 1e-12f) continue;
                float distance = square_root(distance_squared);
                for (int i = 0; i < 3; i++) away[i] /= distance;
                resolve_contact(b, away, b->radius - distance, dt);
            }
        } else if (touches) {
            stack[depth++] = n->first + 1;
            node = n->first;
            continue;
        }
        if (depth == 0) return;
        node = stack[--depth];
    }
}

static void collide_balls(Ball *a, Ball *b) {
    float between[3];
    for (int i = 0; i < 3; i++) between[i] = b->position[i] - a->position[i];
    float distance = square_root(dot(between, between)), reach = a->radius + b->radius;
    if (distance >= reach || distance < 1e-6f) return;
    float mass_a = a->density * a->radius * a->radius * a->radius, mass_b = b->density * b->radius * b->radius * b->radius;
    float share_a = mass_b / (mass_a + mass_b), share_b = mass_a / (mass_a + mass_b);
    for (int i = 0; i < 3; i++) {
        between[i] /= distance;
        a->position[i] -= between[i] * (reach - distance) * share_a;
        b->position[i] += between[i] * (reach - distance) * share_b;
    }
    float closing = (b->velocity[0] - a->velocity[0]) * between[0] + (b->velocity[1] - a->velocity[1]) * between[1]
                  + (b->velocity[2] - a->velocity[2]) * between[2];
    if (closing >= 0) return;
    for (int i = 0; i < 3; i++) {
        a->velocity[i] += (1 + RESTITUTION) * closing * share_a * between[i];
        b->velocity[i] -= (1 + RESTITUTION) * closing * share_b * between[i];
    }
}

float ball_submerged_volume(const Ball *b, const Pool *pool) {   /* the spherical cap under the water */
    if (b->position[0] < pool->min[0] || b->position[0] > pool->max[0] || b->position[2] < pool->min[1] || b->position[2] > pool->max[1]) return 0;
    float h = pool->level - (b->position[1] - b->radius);
    if (h <= 0) return 0;
    if (h > 2 * b->radius) h = 2 * b->radius;
    return PI * h * h * (3 * b->radius - h) / 3;
}

void physics_step(Ball *balls, u32 count, const Bvh *bvh, const Pool *pool, float dt) {
    for (u32 k = 0; k < count; k++) {
        Ball *b = &balls[k];
        float volume = 4.0f / 3.0f * PI * b->radius * b->radius * b->radius;
        float wet = ball_submerged_volume(b, pool) / volume;
        /* gravity, with the water's buoyancy against it, then the water's drag */
        b->velocity[1] += (WATER_DENSITY * wet / b->density - 1) * GRAVITY * dt;
        float drag = 1 - (wet > 0 ? 3.0f * wet * dt : 0.02f * dt);
        for (int i = 0; i < 3; i++) b->velocity[i] *= drag, b->spin[i] *= drag;
        for (int i = 0; i < 3; i++) b->position[i] += b->velocity[i] * dt;
        /* turn by the spin: q += 0.5 * (spin, 0) * q * dt */
        float *q = b->orientation, s[3] = { b->spin[0] * dt * 0.5f, b->spin[1] * dt * 0.5f, b->spin[2] * dt * 0.5f };
        float turned[4] = { q[0] + s[0] * q[3] + s[1] * q[2] - s[2] * q[1], q[1] + s[1] * q[3] + s[2] * q[0] - s[0] * q[2],
                            q[2] + s[2] * q[3] + s[0] * q[1] - s[1] * q[0], q[3] - s[0] * q[0] - s[1] * q[1] - s[2] * q[2] };
        float length = square_root(turned[0] * turned[0] + turned[1] * turned[1] + turned[2] * turned[2] + turned[3] * turned[3]);
        for (int i = 0; i < 4; i++) q[i] = turned[i] / length;
        collide_with_scene(b, bvh, pool, dt);
    }
    for (u32 i = 0; i < count; i++)
        for (u32 j = i + 1; j < count; j++) collide_balls(&balls[i], &balls[j]);
}
