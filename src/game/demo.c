/* The demo game on the scene viewer: fly around, move the sun, throw balls, crates and avocados,
   and switch the renderer's effects to see what each adds. A boom box plays a tune beside the
   pool, where a bottle slowly turns. Uses only game.h; the sounds are made here, not loaded. */

#include "game.h"

#define AVOCADOS 24

#define SOUND_RATE 24000
#define TUNE_SECONDS 8

static u32 avocado_model, avocados[AVOCADOS], avocado_count, next_avocado, bottle, boom_box;
static u32 whoosh, tune_voice, help_hidden, menu_open, avocado_icon;
static float bottle_turn, smooth_fps = 60;

static float random_signed(void) {   /* xorshift, -1..1 */
    static u32 state = 0x2545F491u;
    state ^= state << 13, state ^= state >> 17, state ^= state << 5;
    return (float)(state >> 8) / 8388608.0f - 1.0f;
}

/* A plucked string (Karplus and Strong, 1983): a burst of noise going round a delay one period
   long, softened a little each time round, rings at that pitch and dies away. Added into a loop. */
static void pluck(float *out, u32 length, u32 start, u32 midi_note, float loudness, float sustain) {
    float frequency = 440.0f;
    for (u32 n = 69; n < midi_note; n++) frequency *= 1.0594631f;
    for (u32 n = midi_note; n < 69; n++) frequency /= 1.0594631f;
    float string[1024];
    u32 period = (u32)((float)SOUND_RATE / frequency);
    for (u32 i = 0; i < period; i++) string[i] = random_signed();
    for (u32 i = 0; i < SOUND_RATE * 3 / 2; i++) {
        u32 k = i % period;
        out[(start + i) % length] += string[k] * loudness;   /* rings past the loop's end into its start */
        string[k] = (string[k] + string[(k + 1) % period]) * 0.5f * sustain;
    }
}

static u32 make_tune(void) {   /* A minor, F, C, G, a bar each at 120 beats a minute, picked in eighths over a bass */
    static float tune[SOUND_RATE * TUNE_SECONDS];
    static const u8 CHORDS[4][4] = { { 57, 60, 64, 69 }, { 53, 57, 60, 65 }, { 60, 64, 67, 72 }, { 55, 59, 62, 67 } };
    static const u8 PATTERN[8] = { 0, 1, 2, 3, 2, 1, 2, 1 };
    u32 bar = SOUND_RATE * 2, eighth = bar / 8;
    for (u32 c = 0; c < 4; c++) {
        pluck(tune, SOUND_RATE * TUNE_SECONDS, c * bar, CHORDS[c][0] - 12u, 0.35f, 0.999f);
        for (u32 e = 0; e < 8; e++) pluck(tune, SOUND_RATE * TUNE_SECONDS, c * bar + e * eighth, CHORDS[c][PATTERN[e]], 0.18f, 0.996f);
    }
    return sound_create(tune, SOUND_RATE * TUNE_SECONDS, SOUND_RATE);
}

static u32 make_whoosh(void) {   /* noise, smoothed, swelling and fading over a third of a second */
    static float samples[SOUND_RATE / 3];
    u32 count = SOUND_RATE / 3;
    float smooth = 0;
    for (u32 i = 0; i < count; i++) {
        float t = (float)i / (float)count, swell = 4 * t * (1 - t);
        smooth += (random_signed() - smooth) * (0.05f + 0.25f * swell);   /* brighter at its loudest, as air rushing past */
        samples[i] = smooth * swell * swell * 1.5f;
    }
    return sound_create(samples, count, SOUND_RATE);
}

static void place_props(void) {
    static const float BOOM_BOX[3] = { -0.3f, 0.8f, 0.95f }, BOTTLE[3] = { 0.5f, 0.26f, 0.75f }, nothing[3] = { 0, 0, 0 };
    boom_box = object_add(model_load("Boom Box/BoomBox.gltf"), BOOM_BOX, 20.0f);
    object_throw(boom_box, nothing, nothing);   /* dropped: it lands on the floor */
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
    avocado_icon = image_load("../assets/avocado-icon.png");   /* the repository's own; materials/ holds downloads only */
    whoosh = make_whoosh();
    tune_voice = sound_play(make_tune(), 0, 0.8f, 1);   /* placed at the boom box each update */
    static const float ARCH[3] = { -11.0f, 1.7f, -0.3f };   /* through the arch, into the sun shaft */
    camera_place(ARCH, 1.5708f, 0.08f);
}

static const char *const EFFECT_NAMES[8] = { "Shadows", "Ambient occlusion", "Bounce light", "Bloom", "Anti-aliasing", "Fog", "Reflections",
                                             "Depth of field and blur" };   /* game.h's effect bits, in order */

static void switch_effects(void) {   /* keys 1-8 */
    for (u32 i = 0; i < 8; i++)
        if (key_pressed(KEY_1 + i)) effects_set(effects() ^ (1u << i));
}

/* Tab opens a panel of buttons, one an effect, each saying whether it is on. */
static void effects_menu(float width, float height) {
    static const float PANEL[4] = { 0.02f, 0.025f, 0.03f, 0.6f }, TITLE[4] = { 1, 1, 1, 1 };
    if (key_pressed(KEY_TAB)) menu_open = !menu_open;
    if (!menu_open) return;
    float panel_width = 420, panel_height = 8 * 52 + 96, x = (width - panel_width) * 0.5f, y = (height - panel_height) * 0.5f;
    rect_draw(x, y, panel_width, panel_height, 18, PANEL);
    text_draw("Effects", x + 24, y + 18, 32, TITLE);
    for (u32 i = 0; i < 8; i++) {
        char label[64];
        *append_text(append_text(label, EFFECT_NAMES[i]), effects() & (1u << i) ? "   on" : "   off") = 0;
        if (button_draw(label, x + 24, y + 76 + (float)i * 52, panel_width - 48, 44)) effects_set(effects() ^ (1u << i));
    }
}

/* The HUD: name and frame rate, a panel counting avocados thrown, a crosshair, the effects menu
   (Tab), and the controls until F1 hides them. */
static void draw_hud(float dt) {
    static const float WHITE[4] = { 1, 1, 1, 1 }, SOFT[4] = { 0.85f, 0.88f, 0.92f, 0.9f };
    smooth_fps += (1.0f / (dt > 0.001f ? dt : 0.001f) - smooth_fps) * 0.05f;
    static const float PANEL[4] = { 0.02f, 0.025f, 0.03f, 0.55f }, AIM[4] = { 1, 1, 1, 0.8f };
    float width, height;
    screen_size(&width, &height);
    char fps[32], count[16];
    *append_text(append_number(fps, (u64)(smooth_fps + 0.5f)), " fps") = 0;
    *append_number(count, avocado_count) = 0;
    text_draw("FZEngine", 32, 24, 40, WHITE);
    text_draw(fps, 34, 72, 24, SOFT);
    float count_width = text_width(count, 30), panel_width = 64 + 12 + count_width + 28;   /* icon, gap, count, margins */
    rect_draw(width - 32 - panel_width, 24, panel_width, 72, 16, PANEL);   /* top-right: the avocados thrown */
    sprite_draw(avocado_icon, width - 32 - panel_width + 12, 28, 64, 64, WHITE);
    text_draw(count, width - 32 - 16 - count_width, 38, 30, WHITE);
    rect_draw(width * 0.5f - 1.5f, height * 0.5f - 9, 3, 18, 1.5f, AIM);   /* a crosshair, where throws go */
    rect_draw(width * 0.5f - 9, height * 0.5f - 1.5f, 18, 3, 1.5f, AIM);
    effects_menu(width, height);
    if (key_pressed(KEY_F1)) help_hidden = !help_hidden;
    text_draw(help_hidden ? "F1  controls" :
              "WASD  move      Q / E  down / up      Shift  faster      drag  look\n"
              "arrow keys  move the sun      1 - 8 or Tab  switch effects\n"
              "F  ball      G  crate      H  avocado      F12  screenshot      F1  hide      Esc  quit",
              34, height - (help_hidden ? 56.0f : 120.0f), 22, SOFT);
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
    if (menu_open) look_x = look_y = 0;   /* the mouse is for the menu's buttons */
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
    if (key_pressed(KEY_F) || key_pressed(KEY_G) || key_pressed(KEY_H)) sound_play(whoosh, from, 0.6f, 0);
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


void game_update(float dt) {
    fly(dt);
    move_sun(dt);
    throw_things();
    switch_effects();
    turn_bottle(dt);
    draw_hud(dt);
    float position[3], orientation[4];
    object_where(boom_box, position, orientation);
    sound_move(tune_voice, position);
}
