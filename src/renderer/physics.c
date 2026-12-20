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

/* ---------------------------------------------------------------- crates
   Boxes need more than balls: they rest on faces and edges, and tumble. Each crate is touched at
   its eight corners and twelve edge midpoints. Each point is swept from where it was to where
   it is against the scene's triangles, so none slips through a floor between steps. Contacts
   are solved with sequential impulses with friction (Catto, "Iterative Dynamics with Temporal
   Coherence", GDC 2005). Crates meet each other where one's points enter the other's box.
   Buoyancy pushes at 27 points through the box, so a floating crate rights itself. A crate held
   still on dry ground falls asleep until something moves it. */

#define CRATE_FRICTION 0.5f
#define CRATE_RESTITUTION 0.25f   /* wood: a crate keeps little of its speed into a surface */
#define CRATE_SKIN 0.01f   /* how near a surface a point counts as touching it */
#define CRATE_POINTS 20

static void cross(const float a[3], const float b[3], float out[3]) {
    float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    out[0] = x, out[1] = y, out[2] = z;
}

static void rotate(const float q[4], const float v[3], float out[3]) {   /* v + 2 q x (q x v + w v) */
    float t[3], u[3];
    cross(q, v, t);
    for (int i = 0; i < 3; i++) t[i] += q[3] * v[i];
    cross(q, t, u);
    for (int i = 0; i < 3; i++) out[i] = v[i] + 2 * u[i];
}

static void unrotate(const float q[4], const float v[3], float out[3]) {
    float inverse[4] = { -q[0], -q[1], -q[2], q[3] };
    rotate(inverse, v, out);
}

static float crate_mass(const Crate *c) { return c->density * 8 * c->half[0] * c->half[1] * c->half[2]; }

/* The turning a twist about the world axis gives: the inverse inertia, rotated into the world. */
static void turn_from(const Crate *c, const float twist[3], float out[3]) {
    float m = crate_mass(c), h2[3] = { c->half[0] * c->half[0], c->half[1] * c->half[1], c->half[2] * c->half[2] };
    float local[3];
    unrotate(c->orientation, twist, local);
    local[0] /= m / 3 * (h2[1] + h2[2]), local[1] /= m / 3 * (h2[0] + h2[2]), local[2] /= m / 3 * (h2[0] + h2[1]);
    rotate(c->orientation, local, out);
}

static void crate_point(const Crate *c, int k, float out[3]) {   /* corners first, then edge midpoints */
    static const signed char POINTS[CRATE_POINTS][3] = {
        { -1, -1, -1 }, { 1, -1, -1 }, { -1, 1, -1 }, { 1, 1, -1 }, { -1, -1, 1 }, { 1, -1, 1 }, { -1, 1, 1 }, { 1, 1, 1 },
        { 0, -1, -1 }, { 0, 1, -1 }, { 0, -1, 1 }, { 0, 1, 1 }, { -1, 0, -1 }, { 1, 0, -1 }, { -1, 0, 1 }, { 1, 0, 1 },
        { -1, -1, 0 }, { 1, -1, 0 }, { -1, 1, 0 }, { 1, 1, 0 } };
    float local[3] = { POINTS[k][0] * c->half[0], POINTS[k][1] * c->half[1], POINTS[k][2] * c->half[2] };
    rotate(c->orientation, local, out);
}

/* How fast the body moves at offset r from its centre: v + spin x r. A ball's spin is not its
   own (it follows its rolling), so for a ball only the velocity counts. */
typedef struct { float *velocity, *spin; Crate *crate; float inverse_mass; } Body;

static void point_velocity(const Body *b, const float r[3], float out[3]) {
    float turning[3] = { 0, 0, 0 };
    if (b->crate) cross(b->spin, r, turning);
    for (int i = 0; i < 3; i++) out[i] = b->velocity[i] + turning[i];
}

static float resistance(const Body *b, const float r[3], const float direction[3]) {   /* 1 / effective mass along direction */
    if (!b->crate) return b->inverse_mass;
    float twist[3], turn[3], moved[3];
    cross(r, direction, twist);
    turn_from(b->crate, twist, turn);
    cross(turn, r, moved);
    return b->inverse_mass + dot(direction, moved);
}

static void push(const Body *b, const float r[3], const float impulse[3]) {
    for (int i = 0; i < 3; i++) b->velocity[i] += impulse[i] * b->inverse_mass;
    if (!b->crate) return;
    float twist[3], turn[3];
    cross(r, impulse, twist);
    turn_from(b->crate, twist, turn);
    for (int i = 0; i < 3; i++) b->spin[i] += turn[i];
}

/* One contact between body a (at ra from its centre) and body b (at rb; null for the scene):
   normal points from b toward a. Stops the approach, bounces hard hits, resists sliding, and
   parts bodies that overlap at the speed given (Baumgarte), so overlap is undone through
   velocity, which the other contacts can answer, never by moving a body into another. */
static void resolve(const Body *a, const float ra[3], const Body *b, const float rb[3], const float normal[3], float parting) {
    float va[3], vb[3] = { 0, 0, 0 }, relative[3];
    point_velocity(a, ra, va);
    if (b) point_velocity(b, rb, vb);
    for (int i = 0; i < 3; i++) relative[i] = va[i] - vb[i];
    float approach = dot(relative, normal);
    if (approach >= parting) return;
    float bounce = approach < -1.0f ? RESTITUTION : 0;
    float j = (parting - (1 + bounce) * approach) / (resistance(a, ra, normal) + (b ? resistance(b, rb, normal) : 0));
    float slide[3];
    for (int i = 0; i < 3; i++) slide[i] = relative[i] - approach * normal[i];
    float slide_speed = square_root(dot(slide, slide)), impulse[3];
    float friction = 0;
    if (slide_speed > 1e-5f) {
        for (int i = 0; i < 3; i++) slide[i] /= slide_speed;
        friction = slide_speed / (resistance(a, ra, slide) + (b ? resistance(b, rb, slide) : 0));
        if (friction > CRATE_FRICTION * j) friction = CRATE_FRICTION * j;
    }
    for (int i = 0; i < 3; i++) impulse[i] = j * normal[i] - friction * slide[i];
    push(a, ra, impulse);
    if (b) {
        float back[3] = { -impulse[0], -impulse[1], -impulse[2] };
        push(b, rb, back);
    }
}

static int inside_triangle(const BvhTriangle *t, const float p[3]) {   /* p on its plane; judged by its own winding */
    const float *a = t->position;
    float edges[3][3], corners[3][3], normal[3];
    cross(t->edge1, t->edge2, normal);
    for (int i = 0; i < 3; i++) {
        corners[0][i] = a[i], corners[1][i] = a[i] + t->edge1[i], corners[2][i] = a[i] + t->edge2[i];
    }
    for (int e = 0; e < 3; e++) {
        float to_point[3], side[3];
        for (int i = 0; i < 3; i++) edges[e][i] = corners[(e + 1) % 3][i] - corners[e][i], to_point[i] = p[i] - corners[e][i];
        cross(edges[e], to_point, side);
        if (dot(side, normal) < -1e-6f) return 0;
    }
    return 1;
}

#define NEARBY_MAX 512   /* triangles one crate can be near at once */

typedef struct { const BvhTriangle *triangle; float face[3]; } Nearby;   /* face: its unit normal */

/* The scene's triangles inside a box: gathered once per crate per step, so its points are
   tested against a short list instead of each searching the BVH. */
static u32 gather_triangles(const Bvh *bvh, const Pool *pool, const float low[3], const float high[3], Nearby *out) {
    u32 found = 0, stack[BVH_MAX_DEPTH + 4], count = 0, node = 0;
    for (;;) {
        const BvhNode *n = &bvh->nodes[node];
        int touches = 1;
        for (int i = 0; i < 3; i++)
            if (high[i] < n->min[i] || low[i] > n->max[i]) touches = 0;
        if (touches && n->count) {
            for (u32 k = n->first; k < n->first + n->count && found < NEARBY_MAX; k++) {
                const BvhTriangle *t = &bvh->triangles[k];
                if ((t->material & 0x7FFFFFFFu) == pool->material) continue;
                int apart = 0;   /* leaves are large: keep only triangles whose own bounds meet the box */
                for (int i = 0; i < 3; i++) {
                    float a = t->position[i], b = a + t->edge1[i], c = a + t->edge2[i];
                    float least = a < b ? (a < c ? a : c) : (b < c ? b : c), most = a > b ? (a > c ? a : c) : (b > c ? b : c);
                    if (most < low[i] || least > high[i]) apart = 1;
                }
                if (apart) continue;
                float face[3];
                cross(t->edge1, t->edge2, face);
                float length = square_root(dot(face, face));
                if (length < 1e-12f) continue;
                out[found].triangle = t;
                for (int i = 0; i < 3; i++) out[found].face[i] = face[i] / length;
                found++;
            }
        } else if (touches) {
            stack[count++] = n->first + 1;
            node = n->first;
            continue;
        }
        if (count == 0) return found;
        node = stack[--count];
    }
}

/* A point of a crate against the nearby triangles: the surface it would reach deepest this
   step, and the gap to it now, beyond the skin (negative once inside). */
static int touch_scene(const Nearby *nearby, u32 nearby_count, const float from[3], const float to[3], float normal[3], float *gap) {
    int found = 0;
    float deepest = 0;
    for (u32 k = 0; k < nearby_count; k++) {
        const BvhTriangle *t = nearby[k].triangle;
        float face[3] = { nearby[k].face[0], nearby[k].face[1], nearby[k].face[2] }, before[3], after[3];
        for (int i = 0; i < 3; i++) before[i] = from[i] - t->position[i], after[i] = to[i] - t->position[i];
        float was = dot(before, face), now = dot(after, face);
        if (was < 0 && (t->material & 0x80000000u)) {   /* double-sided, met from the back: face the other way */
            for (int i = 0; i < 3; i++) face[i] = -face[i];
            was = -was, now = -now;
        }
        if (now >= CRATE_SKIN || was < -0.1f || (found && now >= deepest)) continue;   /* clear of it, well behind a one-sided face, or not the deepest */
        float on_plane[3];
        for (int i = 0; i < 3; i++) on_plane[i] = to[i] - face[i] * now;
        if (!inside_triangle(t, on_plane)) continue;
        found = 1;
        deepest = now;
        *gap = was - CRATE_SKIN;
        for (int i = 0; i < 3; i++) normal[i] = face[i];
    }
    return found;
}

static int float_crate(Crate *c, const Pool *pool, float dt) {   /* buoyancy and drag at 27 points through the box; whether any is wet */
    Body body = { c->velocity, c->spin, c, 1 / crate_mass(c) };
    float share = crate_mass(c) / 27;
    int wet = 0;
    for (int x = -1; x <= 1; x++)
        for (int y = -1; y <= 1; y++)
            for (int z = -1; z <= 1; z++) {
                float local[3] = { x * c->half[0] * 0.667f, y * c->half[1] * 0.667f, z * c->half[2] * 0.667f }, r[3], p[3];
                rotate(c->orientation, local, r);
                for (int i = 0; i < 3; i++) p[i] = c->position[i] + r[i];
                if (p[0] < pool->min[0] || p[0] > pool->max[0] || p[2] < pool->min[1] || p[2] > pool->max[1] || p[1] > pool->level) continue;
                float moving[3], impulse[3];
                point_velocity(&body, r, moving);
                for (int i = 0; i < 3; i++) impulse[i] = -moving[i] * share * 3.0f * dt;   /* the water's drag */
                impulse[1] += WATER_DENSITY / c->density * share * GRAVITY * dt;
                push(&body, r, impulse);
                wet = 1;
            }
    return wet;
}

float crate_submerged_volume(const Crate *c, const Pool *pool) {   /* from the centre's depth, near enough for wakes */
    if (c->position[0] < pool->min[0] || c->position[0] > pool->max[0] || c->position[2] < pool->min[1] || c->position[2] > pool->max[1]) return 0;
    float h = c->half[1], wet = (pool->level - (c->position[1] - h)) / (2 * h);
    if (wet <= 0) return 0;
    return 8 * c->half[0] * c->half[1] * c->half[2] * (wet > 1 ? 1 : wet);
}

/* A contact found once per step and solved over several passes. pushed and rubbed: the impulse
   given so far along the normal and across it. Later passes may take back part of it, so contacts
   at several points share the load instead of each overshooting it (Catto 2005, accumulated
   impulses). b is null for the scene; the normal points from b toward a. */
typedef struct { Crate *a, *b; float ra[3], rb[3], normal[3], target, pushed, rubbed[3]; } Contact;

static Body crate_body(Crate *c) { return (Body){ c->velocity, c->spin, c, 1 / crate_mass(c) }; }

static void relative_velocity(const Contact *t, float out[3]) {
    Body a = crate_body(t->a);
    float vb[3] = { 0, 0, 0 };
    point_velocity(&a, t->ra, out);
    if (t->b) {
        Body b = crate_body(t->b);
        point_velocity(&b, t->rb, vb);
    }
    for (int i = 0; i < 3; i++) out[i] -= vb[i];
}

/* The speed along the normal a contact aims for, judged once before solving: close a gap this
   step and no further, or part an overlap gently; a hard hit that lands this step bounces. */
static void aim(Contact *t, float gap, float dt) {
    float moving[3];
    relative_velocity(t, moving);
    float approach = dot(moving, t->normal);
    t->target = gap > 0 ? -gap / dt : -0.2f * gap / dt;
    if (approach < -1.0f && approach * dt < -(gap > 0 ? gap : 0)) t->target = -CRATE_RESTITUTION * approach;
    t->pushed = 0;
    for (int i = 0; i < 3; i++) t->rubbed[i] = 0;
}

static float contact_resistance(const Contact *t, const float direction[3]) {
    Body a = crate_body(t->a), b = t->b ? crate_body(t->b) : a;
    return resistance(&a, t->ra, direction) + (t->b ? resistance(&b, t->rb, direction) : 0);
}

static void apply(const Contact *t, const float impulse[3]) {
    Body a = crate_body(t->a);
    push(&a, t->ra, impulse);
    if (!t->b) return;
    Body b = crate_body(t->b);
    float back[3] = { -impulse[0], -impulse[1], -impulse[2] };
    push(&b, t->rb, back);
}

/* Bring the accumulated push to what the target speed needs, never pulling, then friction up to
   its share of that push. */
static void solve(Contact *t) {
    float moving[3];
    relative_velocity(t, moving);
    float more = (t->target - dot(moving, t->normal)) / contact_resistance(t, t->normal);
    if (t->pushed + more < 0) more = -t->pushed;
    t->pushed += more;
    float impulse[3] = { t->normal[0] * more, t->normal[1] * more, t->normal[2] * more };
    apply(t, impulse);

    relative_velocity(t, moving);
    float along = dot(moving, t->normal), slide[3];
    for (int i = 0; i < 3; i++) slide[i] = moving[i] - along * t->normal[i];
    float slide_speed = square_root(dot(slide, slide));
    if (slide_speed < 1e-6f) return;
    for (int i = 0; i < 3; i++) slide[i] /= slide_speed;
    float stop = slide_speed / contact_resistance(t, slide), total[3];
    for (int i = 0; i < 3; i++) total[i] = t->rubbed[i] - slide[i] * stop;
    float size = square_root(dot(total, total)), limit = CRATE_FRICTION * t->pushed;
    if (size > limit)
        for (int i = 0; i < 3; i++) total[i] *= limit / size;
    for (int i = 0; i < 3; i++) impulse[i] = total[i] - t->rubbed[i], t->rubbed[i] = total[i];
    apply(t, impulse);
}

/* Crate a against crate b, across b's faces: the face axis along which the two overlap least
   separates them, and each of a's points inside b becomes a contact pushing out along it. Called
   both ways round, so b's points in a are found too. ponytail: edge crossing edge is missed; the
   edge cross-product axes would catch it. */
static u32 crate_contacts(Crate *a, Crate *b, float dt, Contact *out, u32 room) {
    float axes_b[3][3], between[3], normal[3] = { 0, 0, 0 }, least = 1e9f;
    for (int j = 0; j < 3; j++) {
        float unit[3] = { j == 0, j == 1, j == 2 };
        rotate(b->orientation, unit, axes_b[j]);
    }
    for (int i = 0; i < 3; i++) between[i] = a->position[i] - b->position[i];
    for (int j = 0; j < 3; j++) {
        float reach = b->half[j], along = dot(between, axes_b[j]);
        for (int k = 0; k < 3; k++) {
            float unit[3] = { k == 0, k == 1, k == 2 }, axis_a[3];
            rotate(a->orientation, unit, axis_a);
            float c = dot(axes_b[j], axis_a);
            reach += (c < 0 ? -c : c) * a->half[k];
        }
        float overlap = reach - (along < 0 ? -along : along);
        if (overlap <= 0) return 0;
        if (overlap < least) {
            least = overlap;
            for (int i = 0; i < 3; i++) normal[i] = axes_b[j][i] * (along < 0 ? -1.0f : 1.0f);
        }
    }
    u32 found = 0;
    for (int k = 0; k < CRATE_POINTS && found < room; k++) {
        Contact *t = &out[found];
        float local[3];
        crate_point(a, k, t->ra);
        for (int i = 0; i < 3; i++) t->rb[i] = a->position[i] + t->ra[i] - b->position[i];
        unrotate(b->orientation, t->rb, local);
        int inside = 1;
        for (int i = 0; i < 3; i++)
            if ((local[i] < 0 ? -local[i] : local[i]) > b->half[i] + CRATE_SKIN) inside = 0;
        if (!inside) continue;
        t->a = a, t->b = b;
        for (int i = 0; i < 3; i++) t->normal[i] = normal[i];
        aim(t, least > CRATE_SKIN ? CRATE_SKIN - least : 0, dt);   /* already touching: hold, or part what overlaps beyond the skin */
        found++;
    }
    return found;
}

static void ball_meets_crate(Ball *ball, Crate *c, float dt) {
    float offset[3], local[3], nearest[3], away[3];
    for (int i = 0; i < 3; i++) offset[i] = ball->position[i] - c->position[i];
    unrotate(c->orientation, offset, local);
    for (int i = 0; i < 3; i++) nearest[i] = local[i] < -c->half[i] ? -c->half[i] : local[i] > c->half[i] ? c->half[i] : local[i];
    for (int i = 0; i < 3; i++) away[i] = local[i] - nearest[i];
    float distance = square_root(dot(away, away));
    if (distance >= ball->radius || distance < 1e-6f) return;
    float normal[3], rc[3], rb[3];
    for (int i = 0; i < 3; i++) away[i] /= distance;
    rotate(c->orientation, away, normal);
    rotate(c->orientation, nearest, rc);
    for (int i = 0; i < 3; i++) rb[i] = -normal[i] * ball->radius;
    Body body_ball = { ball->velocity, ball->spin, 0, 1 / (ball->density * 4.18879f * ball->radius * ball->radius * ball->radius) };
    Body body_crate = { c->velocity, c->spin, c, 1 / crate_mass(c) };
    resolve(&body_ball, rb, &body_crate, rc, normal, 0.2f * (ball->radius - distance) / dt);
}

void crates_step(Crate *crates, u32 count, Ball *balls, u32 ball_count, const Bvh *bvh, const Pool *pool, float dt) {
    float before[32][CRATE_POINTS][3];   /* where each point was, to sweep it ponytail: up to 32 crates */
    u8 wet[32];
    if (count > 32) count = 32;
    for (u32 n = 0; n < count; n++) {
        Crate *c = &crates[n];
        for (int k = 0; k < CRATE_POINTS; k++) {
            crate_point(c, k, before[n][k]);
            for (int i = 0; i < 3; i++) before[n][k][i] += c->position[i];
        }
        c->velocity[1] -= GRAVITY * dt;
        wet[n] = (u8)float_crate(c, pool, dt);
        for (int i = 0; i < 3; i++) c->velocity[i] *= 1 - 0.02f * dt, c->spin[i] *= 1 - 0.05f * dt;
    }
    static Nearby nearby[NEARBY_MAX];
    static Contact contacts[32 * CRATE_POINTS * 3];   /* ponytail: room for every crate on the scene and resting on two others */
    const u32 room = sizeof contacts / sizeof contacts[0];
    u32 found = 0;
    for (u32 n = 0; n < count; n++) {   /* everything the crate could reach this step, with room to spare */
        Crate *c = &crates[n];
        float reach = square_root(dot(c->half, c->half)) + square_root(dot(c->velocity, c->velocity)) * dt * 2 + 0.05f, low[3], high[3];
        for (int i = 0; i < 3; i++) low[i] = c->position[i] - reach, high[i] = c->position[i] + reach;
        u32 nearby_count = gather_triangles(bvh, pool, low, high, nearby);
        for (int k = 0; k < CRATE_POINTS && found < room; k++) {   /* where each point is heading this step, and what it would meet */
            Contact *t = &contacts[found];
            float to[3], turning[3], gap;
            crate_point(c, k, t->ra);
            cross(c->spin, t->ra, turning);
            for (int i = 0; i < 3; i++) to[i] = c->position[i] + t->ra[i] + (c->velocity[i] + turning[i]) * dt;
            if (!touch_scene(nearby, nearby_count, before[n][k], to, t->normal, &gap)) continue;
            t->a = c, t->b = 0;
            aim(t, gap, dt);
            found++;
        }
    }
    for (u32 a = 0; a < count; a++)
        for (u32 b = 0; b < count; b++)
            if (a != b) found += crate_contacts(&crates[a], &crates[b], dt, contacts + found, room - found);
    for (int iteration = 0; iteration < 8; iteration++) {   /* contacts settle together over a few passes */
        for (u32 k = 0; k < found; k++) solve(&contacts[k]);
        for (u32 a = 0; a < count; a++)
            for (u32 b = 0; b < ball_count; b++) ball_meets_crate(&balls[b], &crates[a], dt);
    }
    u8 held[32] = { 0 };   /* pressed on by something this step and out of the water: only a held crate may sleep */
    for (u32 k = 0; k < found; k++)
        if (contacts[k].pushed > 0) {
            held[contacts[k].a - crates] = 1;
            if (contacts[k].b) held[contacts[k].b - crates] = 1;
        }
    for (u32 n = 0; n < count; n++) {
        Crate *c = &crates[n];
        /* Asleep once held and barely moving for half a second, so a resting pile does not creep with what the
           solver leaves over; any push that gets it moving wakes it. */
        int barely = held[n] && !wet[n] && dot(c->velocity, c->velocity) < 0.05f * 0.05f && dot(c->spin, c->spin) < 0.1f * 0.1f;
        c->still = barely ? c->still + dt : 0;
        if (c->still > 0.5f) {
            for (int i = 0; i < 3; i++) c->velocity[i] = c->spin[i] = 0;
            continue;
        }
        for (int i = 0; i < 3; i++) c->position[i] += c->velocity[i] * dt;
        float *q = c->orientation, s[3] = { c->spin[0] * dt * 0.5f, c->spin[1] * dt * 0.5f, c->spin[2] * dt * 0.5f };
        float turned[4] = { q[0] + s[0] * q[3] + s[1] * q[2] - s[2] * q[1], q[1] + s[1] * q[3] + s[2] * q[0] - s[0] * q[2],
                            q[2] + s[2] * q[3] + s[0] * q[1] - s[1] * q[0], q[3] - s[0] * q[0] - s[1] * q[1] - s[2] * q[2] };
        float length = square_root(turned[0] * turned[0] + turned[1] * turned[1] + turned[2] * turned[2] + turned[3] * turned[3]);
        for (int i = 0; i < 4; i++) q[i] = turned[i] / length;
    }
}
