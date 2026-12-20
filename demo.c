/* The demo game on the scene viewer: fly around, move the sun, throw balls, crates and avocados,
   and switch the renderer's effects to see what each adds. A boom box and a slowly turning
   bottle stand beside the pool. Uses only game.h. */

#include "game.h"

#define AVOCADOS 24

static u32 avocado_model, avocados[AVOCADOS], avocado_count, next_avocado, bottle;
static float bottle_turn;

static void place_props(void) {
    static const float BOOM_BOX[3] = { -0.3f, 0.8f, 0.95f }, BOTTLE[3] = { 0.5f, 0.26f, 0.75f }, nothing[3] = { 0, 0, 0 };
    object_throw(object_add(model_load("Boom Box/BoomBox.gltf"), BOOM_BOX, 20.0f), nothing, nothing);   /* dropped: it lands on the floor */
    bottle = object_add(model_load("Water Bottle/WaterBottle.gltf"), BOTTLE, 2.0f);
    avocado_model = model_load("Avocado/Avocado.gltf");
    static const float DROPS[3][3] = { { 0.2f, 1.2f, 1.2f }, { -0.4f, 1.5f, -0.2f }, { 0.9f, 1.8f, 1.5f } };   /* the second into the pool */
    for (u32 i = 0; i < 3; i++) {
        float spin[3] = { 1.0f + (float)i, 0.5f, 2.0f - (float)i };
        avocados[avocado_count++] = object_add(avocado_model, DROPS[i], 4.0f);
        object_throw(avocados[i], nothing, spin);
    }
}

void game_start(void) {
    place_props();
    static const float ARCH[3] = { -11.0f, 1.7f, -0.3f };   /* through the arch, into the sun shaft */
    camera_place(ARCH, 1.5708f, 0.08f);
    print("WASD move, Q/E down/up, Shift faster, drag to look, arrow keys move the sun,\n"
          "1-8 switch shadows, ambient occlusion, indirect light, bloom, anti-aliasing, fog, reflections, depth of field and motion blur.\n"
          "F throws a ball, G a crate, H an avocado, F12 screenshot, Esc quit.\n");
}

static void fly(float dt) {
    float position[3], yaw, pitch, forward[3], right[3], up[3], look_x, look_y;
    camera_where(position, &yaw, &pitch);
    camera_axes(forward, right, up);
    float speed = (key_held(KEY_SHIFT) ? 8.0f : 2.5f) * dt;
    float along = (float)(key_held(KEY_W) - key_held(KEY_S)), side = (float)(key_held(KEY_D) - key_held(KEY_A));
    for (int i = 0; i < 3; i++) position[i] += (forward[i] * along + right[i] * side) * speed;
    position[1] += (float)(key_held(KEY_E) - key_held(KEY_Q)) * speed;
    mouse_moved(&look_x, &look_y);
    camera_place(position, yaw + look_x * 0.004f, pitch - look_y * 0.004f);
}

static void move_sun(float dt) {
    float turn = (float)(key_held(KEY_RIGHT) - key_held(KEY_LEFT)), rise = (float)(key_held(KEY_UP) - key_held(KEY_DOWN));
    if (turn == 0 && rise == 0) return;   /* a moving sun redraws the shadows and relights the probes */
    float elevation, azimuth;
    sun_where(&elevation, &azimuth);
    sun_place(elevation + rise * dt * 0.3f, azimuth + turn * dt * 0.5f);
}

static void throw_things(void) {   /* where the camera looks */
    float position[3], yaw, pitch, forward[3], right[3], up[3], from[3], velocity[3];
    camera_where(position, &yaw, &pitch);
    camera_axes(forward, right, up);
    for (int i = 0; i < 3; i++) from[i] = position[i] + forward[i] * 0.5f, velocity[i] = forward[i] * 6.0f + up[i];
    if (key_pressed(KEY_F)) ball_throw(from, velocity);
    float tumble[3] = { right[0] * 4.0f, right[1] * 4.0f + 1.5f, right[2] * 4.0f };   /* end over end, as thrown */
    if (key_pressed(KEY_G)) crate_throw(from, velocity, tumble);
    if (key_pressed(KEY_H)) {   /* a new avocado, or once there are enough the oldest thrown again */
        u32 avocado;
        if (avocado_count < AVOCADOS) avocado = avocados[avocado_count++] = object_add(avocado_model, from, 4.0f);
        else avocado = avocados[next_avocado], next_avocado = (next_avocado + 1) % AVOCADOS;
        static const float UPRIGHT[4] = { 0, 0, 0, 1 };
        object_place(avocado, from, UPRIGHT);
        object_throw(avocado, velocity, tumble);
    }
}

static void turn_bottle(float dt) {   /* a quarter turn a second about the vertical */
    bottle_turn += dt * 1.5708f;
    if (bottle_turn > 2 * 3.14159265f) bottle_turn -= 2 * 3.14159265f;
    float position[3], orientation[4];
    object_where(bottle, position, orientation);
    float turned[4] = { 0, sine(bottle_turn * 0.5f), 0, cosine(bottle_turn * 0.5f) };
    object_place(bottle, position, turned);
}

static void switch_effects(void) {
    static const char *const NAMES[8] = { "shadows", "ambient occlusion", "indirect light", "bloom", "anti-aliasing", "fog", "reflections",
                                          "depth of field and motion blur" };
    for (u32 i = 0; i < 8; i++) {   /* keys 1-8: the bits in game.h's order */
        if (!key_pressed(KEY_1 + i)) continue;
        effects_set(effects() ^ (1u << i));
        print(NAMES[i]);
        print(effects() & (1u << i) ? " on\n" : " off\n");
    }
}

void game_update(float dt) {
    fly(dt);
    move_sun(dt);
    throw_things();
    switch_effects();
    turn_bottle(dt);
}
