/* The demo game on the scene viewer: fly around, move the sun, throw balls and crates, and
   switch the renderer's effects to see what each adds. Uses only game.h. */

#include "game.h"

void game_start(void) {
    static const float ARCH[3] = { -11.0f, 1.7f, -0.3f };   /* through the arch, into the sun shaft */
    camera_place(ARCH, 1.5708f, 0.08f);
    print("WASD move, Q/E down/up, Shift faster, drag to look, arrow keys move the sun,\n"
          "1-8 switch shadows, ambient occlusion, indirect light, bloom, anti-aliasing, fog, reflections, depth of field and motion blur.\n"
          "F throws a ball, G a crate, F12 screenshot, Esc quit.\n");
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
    if (key_pressed(KEY_G)) {
        float tumble[3] = { right[0] * 4.0f, right[1] * 4.0f + 1.5f, right[2] * 4.0f };   /* end over end, as thrown */
        crate_throw(from, velocity, tumble);
    }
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
}
