/* Crate physics checks, run with ./build.sh test: a floor (y = 0) and a wall (x = 2) in one BVH
   leaf. Crates dropped flat or tumbling, and one in the corner, must come to rest dead still; crates
   thrown at the wall must not fly off or spin up; a stack must stay still; and a crate asleep on another
   must fall when the lower one is knocked away. The C library supplies printf here only. */
#include "engine.h"
#include "scene.h"
int printf(const char *, ...);

float square_root(float value) { return __builtin_sqrtf(value); }   /* engine.c has its own; this keeps the test to physics.c alone */

static BvhTriangle tris[4];
static BvhNode node;
static Bvh bvh = { &node, tris, 1, 4 };
static Pool pool = { { 100, 100 }, { 101, 101 }, -10, 999 };

static void tri(int i, float a[3], float b[3], float c[3]) {
    memcpy(tris[i].position, a, 12);
    for (int k = 0; k < 3; k++) tris[i].edge1[k] = b[k] - a[k], tris[i].edge2[k] = c[k] - a[k];
    tris[i].material = 1;
}

static Crate make(float x, float y, float vx, float vy, float sx, float sy, float tilt) {
    Crate c = { .half = { 0.2f, 0.2f, 0.2f }, .density = 450.0f };
    c.position[0] = x, c.position[1] = y, c.velocity[0] = vx, c.velocity[1] = vy, c.spin[0] = sx, c.spin[1] = sy;
    c.orientation[2] = __builtin_sinf(tilt / 2), c.orientation[3] = __builtin_cosf(tilt / 2);
    return c;
}

static int settled(const char *name, Crate c) {
    float worst = 0, dt = 1.0f / 240;
    for (int s = 0; s < 240 * 6; s++) {
        crates_step(&c, 1, 0, 0, &bvh, &pool, dt);
        if (s > 240 * 4) {   /* last two seconds */
            float speed = __builtin_sqrtf(c.velocity[0] * c.velocity[0] + c.velocity[1] * c.velocity[1] + c.velocity[2] * c.velocity[2])
                        + 0.2f * __builtin_sqrtf(c.spin[0] * c.spin[0] + c.spin[1] * c.spin[1] + c.spin[2] * c.spin[2]);
            if (speed > worst) worst = speed;
        }
    }
    int ok = worst < 0.01f && c.position[1] > 0.17f && c.position[1] < 0.31f;
    printf("%-28s %s  rest motion %.4f m/s, height %.3f\n", name, ok ? "PASS" : "FAIL", worst, c.position[1]);
    return ok;
}

static int wall_hits(void) {   /* 40 throws at the wall as the viewer throws: 6 m/s, tumbling, at varied angles */
    float fastest_rebound = 0, fastest_spin = 0;
    for (int trial = 0; trial < 40; trial++) {
        float yaw = (trial % 8 - 3.5f) * 0.15f;
        Crate c = make(0.8f, 1.2f, 6.0f, 1.0f + (trial / 8) * 0.5f, yaw * 4.0f, 1.5f, 0);
        c.velocity[2] = 6.0f * yaw, c.spin[2] = -4.0f;
        int hit = 0;
        for (int s = 0; s < 240 * 3; s++) {
            crates_step(&c, 1, 0, 0, &bvh, &pool, 1.0f / 240);
            if (c.position[0] > 2.0f) { printf("thrown at the wall: went through\n"); return 0; }
            if (c.position[0] > 1.7f) hit = 1;
            if (!hit) continue;
            float spin = __builtin_sqrtf(c.spin[0] * c.spin[0] + c.spin[1] * c.spin[1] + c.spin[2] * c.spin[2]);
            if (-c.velocity[0] > fastest_rebound) fastest_rebound = -c.velocity[0];
            if (spin > fastest_spin) fastest_spin = spin;
        }
    }
    /* rebound: no more than restitution allows of 6 m/s; spin: the old solver reached 22.7 rad/s */
    int ok = fastest_rebound < 6.0f * 0.25f && fastest_spin < 15.0f;
    printf("%-28s %s  fastest rebound %.2f m/s, fastest spin after the hit %.1f rad/s\n", "40 throws at the wall", ok ? "PASS" : "FAIL",
           fastest_rebound, fastest_spin);
    return ok;
}

static int stacked(void) {   /* two side by side, a third dropped across them, as in the screenshot run */
    Crate c[3] = { make(0, 0.4f, 0, 0, 0, 0, 0), make(0, 0.4f, 0, 0, 0, 0, 0), make(0, 1.6f, 0, 0, 0, 0, 0) };
    c[0].position[2] = -0.21f, c[1].position[2] = 0.24f, c[2].position[2] = 0.02f;
    float worst = 0;
    for (int s = 0; s < 240 * 6; s++) {
        crates_step(c, 3, 0, 0, &bvh, &pool, 1.0f / 240);
        if (s > 240 * 4)
            for (int k = 0; k < 3; k++) {
                float speed = __builtin_sqrtf(c[k].velocity[0] * c[k].velocity[0] + c[k].velocity[1] * c[k].velocity[1] + c[k].velocity[2] * c[k].velocity[2]);
                if (speed > worst) worst = speed;
            }
    }
    int ok = worst < 0.001f;
    printf("%-28s %s  rest motion %.4f m/s, top at %.3f\n", "stack of three", ok ? "PASS" : "FAIL", worst, c[2].position[1]);
    return ok;
}

static int support_removed(void) {   /* a sleeping crate on another must fall when the lower one is knocked away */
    Crate c[2] = { make(0, 0.21f, 0, 0, 0, 0, 0), make(0, 0.62f, 0, 0, 0, 0, 0) };
    for (int s = 0; s < 240 * 3; s++) crates_step(c, 2, 0, 0, &bvh, &pool, 1.0f / 240);
    c[0].velocity[2] = 8.0f;   /* knocked out from under */
    for (int s = 0; s < 240 * 3; s++) crates_step(c, 2, 0, 0, &bvh, &pool, 1.0f / 240);
    int ok = c[1].position[1] < 0.25f;
    printf("%-28s %s  top crate ended at height %.3f\n", "support knocked away", ok ? "PASS" : "FAIL", c[1].position[1]);
    return ok;
}

int main(void) {
    float a[3] = { -5, 0, -5 }, b[3] = { -5, 0, 5 }, c[3] = { 5, 0, 5 }, d[3] = { 5, 0, -5 };
    tri(0, a, b, c), tri(1, a, c, d);
    float e[3] = { 2, -1, -5 }, f[3] = { 2, 5, -5 }, g[3] = { 2, 5, 5 }, h[3] = { 2, -1, 5 };
    tri(2, e, g, f), tri(3, e, h, g);   /* faces -x, toward the room */
    node = (BvhNode){ { -10, -10, -10 }, 0, { 10, 10, 10 }, 4 };
    int ok = 1;
    ok &= settled("dropped flat", make(0, 1.0f, 0, 0, 0, 0, 0));
    ok &= settled("dropped tilted, spinning", make(0, 1.0f, 0.5f, 0, 3.0f, 2.0f, 0.5f));
    ok &= settled("resting in the corner", make(1.79f, 0.21f, 0, 0, 0, 0, 0));
    ok &= wall_hits();
    ok &= stacked();
    ok &= support_removed();
    return !ok;
}
