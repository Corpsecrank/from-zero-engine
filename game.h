/* What a game sees of the engine. The game supplies game_start and game_update; the engine
   loads the scene, opens the window, calls game_start once and then game_update before every
   frame it draws. Everything else here the game calls. demo.c is the example. */
#ifndef GAME_H
#define GAME_H

#include "engine.h"

void game_start(void);
void game_update(float dt);   /* dt: seconds since the last update, smoothed so one late frame does not jolt */

/* input; keys are the KEY_ codes in engine.h */
int key_held(u32 key);
int key_pressed(u32 key);                 /* went down since the last update */
void mouse_moved(float *x, float *y);     /* pointer movement while dragging since the last update, in pixels */
void mouse_position(float *x, float *y);  /* the pointer, in window pixels from the top-left */
enum { MOUSE_LEFT, MOUSE_RIGHT, MOUSE_MIDDLE };
int mouse_held(u32 button);
int mouse_pressed(u32 button);            /* went down since the last update */

/* the camera: yaw turns about the vertical, 0 looking down -z; pitch tilts up, within ±1.5 */
void camera_place(const float position[3], float yaw, float pitch);
void camera_where(float position[3], float *yaw, float *pitch);
void camera_axes(float forward[3], float right[3], float up[3]);

/* the sun, in radians: elevation above the horizon (kept within 0.02..1.5), azimuth around it */
void sun_place(float elevation, float azimuth);
void sun_where(float *elevation, float *azimuth);

/* bodies the physics moves; the oldest is reused once there are 32 balls or 16 crates */
void ball_throw(const float from[3], const float velocity[3]);
void crate_throw(const float from[3], const float velocity[3], const float spin[3]);

/* objects: models from glTF files, placed in the world. ponytail: models load only in game_start,
   before the scene goes to the GPU; loading later needs buffers of their own. Objects are lit
   and cast the sun's shadow, but are not in the reflections' ray tracing or the bounce light,
   and balls and crates pass through those the game places (thrown ones collide). */
u32 model_load(const char *path);                                    /* fails on a file it cannot read */
u32 object_add(u32 model, const float position[3], float scale);     /* up to 64; scale: the same on every axis */
void object_place(u32 object, const float position[3], const float orientation[4]);   /* orientation: a quaternion x, y, z, w; takes it back from the physics */
void object_where(u32 object, float position[3], float orientation[4]);
void object_throw(u32 object, const float velocity[3], const float spin[3]);   /* the physics moves it from here, as a box round the model */

/* sound: mono clips mixed in stereo. A placed sound is quieter further from the camera and pans
   as it turns; one without a position plays evenly in both ears. */
u32 sound_load(const char *path);                                  /* a 16-bit PCM WAV file */
u32 sound_create(const float *samples, u32 count, u32 rate);       /* mono samples within -1..1, copied */
u32 sound_play(u32 sound, const float *position, float volume, int loop);   /* position 0: not placed. Returns a voice */
void sound_move(u32 voice, const float position[3]);               /* a voice that has finished is left alone */
void sound_stop(u32 voice);

/* the 2D layer, over the frame: in window pixels from its top-left corner, drawn in the order
   called and for this frame only, so a game draws what it wants seen every update. Colors are
   red, green, blue, opacity, as the screen shows them. Up to 4096 quads a frame (a glyph is one). */
void screen_size(float *width, float *height);     /* the window, in pixels */
void text_draw(const char *text, float x, float y, float size, const float color[4]);   /* size: pixels an em; '\n' starts a line */
float text_width(const char *text, float size);   /* of its longest line */
void rect_draw(float x, float y, float width, float height, float radius, const float color[4]);   /* radius: rounded corners */
u32 image_load(const char *path);                 /* a PNG or JPEG, at any time; up to 64 */
void image_size(u32 image, float *width, float *height);
void sprite_draw(u32 image, float x, float y, float width, float height, const float color[4]);   /* color tints it; white leaves it */
int button_draw(const char *label, float x, float y, float width, float height);   /* 1 the update it is clicked */

/* the renderer's effects, each one bit */
enum { SHADOWS = 1, AMBIENT_OCCLUSION = 2, INDIRECT = 4, BLOOM = 8, ANTI_ALIASING = 16, FOG = 32, REFLECTIONS = 64, LENS = 128,
       ALL_EFFECTS = 255 };
u32 effects(void);
void effects_set(u32 effects);

#endif
