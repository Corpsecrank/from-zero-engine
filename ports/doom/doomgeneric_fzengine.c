/* Part of the Doom port in ports/doom, under the GNU GPL v2 like the rest of that folder.
   The Doom side of the port: doomgeneric's six platform functions (DG_*) on top of FZEngine's
   Linux platform layer, through the small functions in fz_platform.c. The window, keyboard,
   mouse and clock are FZEngine's hand-written Wayland client and system calls; Doom itself, from
   doomgeneric, uses the C library.

   Controls: arrows or W/S turn and move, A/D strafe, Ctrl or right mouse button fire, Space or E
   use, Shift run, Alt strafe with the arrows, drag with the left mouse button to turn, 1-7 pick a
   weapon, Esc menu, Enter confirm, Y/N answer.

   --headless-frames N [file.ppm]: no window; run N frames, write the last one as a PPM image and
   quit. For checking the port on a machine where nobody is watching. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "doomgeneric.h"
#include "doomkeys.h"
#include "d_event.h"

void fz_window_open(const char *title, unsigned width, unsigned height);
void fz_present(const unsigned *pixels, unsigned width, unsigned height);
int fz_window_wait(void);
double fz_seconds(void);
int fz_key_down(unsigned evdev_code);
int fz_button_down(unsigned button);
void fz_take_look(float *x, float *y);

#define WINDOW_SCALE 2   /* the window is a whole multiple of Doom's 640 x 400 frame, as window_present needs */

static int headless_frames, frames_drawn;
static const char *headless_path = "fzdoom.ppm";
static double start_seconds;

/* Linux evdev key codes (what FZEngine's input.down is indexed by) and the Doom key each sends. */
static const struct { unsigned char evdev, doom; } KEYS[] = {
    { 103, KEY_UPARROW }, { 108, KEY_DOWNARROW }, { 105, KEY_LEFTARROW }, { 106, KEY_RIGHTARROW },
    { 17, KEY_UPARROW }, { 31, KEY_DOWNARROW }, { 30, KEY_STRAFE_L }, { 32, KEY_STRAFE_R },   /* W S A D */
    { 29, KEY_FIRE }, { 97, KEY_FIRE }, { 57, KEY_USE }, { 18, KEY_USE },                     /* Ctrl, Space, E */
    { 42, KEY_RSHIFT }, { 54, KEY_RSHIFT }, { 56, KEY_RALT }, { 100, KEY_RALT },
    { 1, KEY_ESCAPE }, { 28, KEY_ENTER }, { 15, KEY_TAB }, { 14, KEY_BACKSPACE },
    { 12, KEY_MINUS }, { 13, KEY_EQUALS }, { 119, KEY_PAUSE },
    { 59, KEY_F1 }, { 60, KEY_F2 }, { 61, KEY_F3 }, { 62, KEY_F4 }, { 63, KEY_F5 }, { 64, KEY_F6 },
    { 65, KEY_F7 }, { 66, KEY_F8 }, { 67, KEY_F9 }, { 68, KEY_F10 }, { 87, KEY_F11 }, { 88, KEY_F12 },
    { 2, '1' }, { 3, '2' }, { 4, '3' }, { 5, '4' }, { 6, '5' }, { 7, '6' }, { 8, '7' }, { 9, '8' }, { 10, '9' }, { 11, '0' },
    /* letters, for cheats, save names and Y/N: the evdev rows q-p, a-l, z-m */
    { 16, 'q' }, { 19, 'r' }, { 20, 't' }, { 21, 'y' }, { 22, 'u' }, { 23, 'i' }, { 24, 'o' }, { 25, 'p' },
    { 33, 'f' }, { 34, 'g' }, { 35, 'h' }, { 36, 'j' }, { 37, 'k' }, { 38, 'l' },
    { 44, 'z' }, { 45, 'x' }, { 46, 'c' }, { 47, 'v' }, { 48, 'b' }, { 49, 'n' }, { 50, 'm' },
};
#define KEY_COUNT (sizeof KEYS / sizeof KEYS[0])

static unsigned char was_down[KEY_COUNT], right_button_was_down;

int fz_doom_main(int argument_count, char **arguments) {
    for (int i = 1; i < argument_count; i++)
        if (strcmp(arguments[i], "--headless-frames") == 0 && i + 1 < argument_count) {
            headless_frames = atoi(arguments[i + 1]);   /* lint-allow(atoi-family): a test option; 0 for junk just means a window */
            if (i + 2 < argument_count && arguments[i + 2][0] != '-') headless_path = arguments[i + 2];
        }
    doomgeneric_Create(argument_count, arguments);
    for (;;) doomgeneric_Tick();
}

void DG_Init(void) {
    start_seconds = fz_seconds();
    if (!headless_frames) fz_window_open("FZEngine - Doom", DOOMGENERIC_RESX * WINDOW_SCALE, DOOMGENERIC_RESY * WINDOW_SCALE);
}

static void write_ppm(const char *path) {
    FILE *file = fopen(path, "wb");
    if (!file) {
        fprintf(stderr, "fzdoom: cannot write %s\n", path);
        exit(1);
    }
    fprintf(file, "P6\n%d %d\n255\n", DOOMGENERIC_RESX, DOOMGENERIC_RESY);
    for (int i = 0; i < DOOMGENERIC_RESX * DOOMGENERIC_RESY; i++) {
        unsigned pixel = DG_ScreenBuffer[i];
        unsigned char rgb[3] = { (unsigned char)(pixel >> 16), (unsigned char)(pixel >> 8), (unsigned char)pixel };
        if (fwrite(rgb, 1, 3, file) != 3) {
            fprintf(stderr, "fzdoom: writing %s failed\n", path);
            exit(1);
        }
    }
    if (fclose(file) != 0) {
        fprintf(stderr, "fzdoom: writing %s failed\n", path);
        exit(1);
    }
    printf("fzdoom: frame %d written to %s\n", frames_drawn, path);
}

void DG_DrawFrame(void) {
    frames_drawn++;
    if (headless_frames) {
        if (frames_drawn >= headless_frames) write_ppm(headless_path), exit(0);
        return;
    }
    fz_present(DG_ScreenBuffer, DOOMGENERIC_RESX, DOOMGENERIC_RESY);
    if (!fz_window_wait()) exit(0);   /* the window was closed */
}

void DG_SleepMs(uint32_t ms) { usleep(ms * 1000); }

uint32_t DG_GetTicksMs(void) { return (uint32_t)((fz_seconds() - start_seconds) * 1000.0); }

/* Mouse: turning while dragging with the left button, and the right button as fire. Posted
   straight to Doom's event queue, as its own mouse drivers do. */
static void post_mouse(void) {
    float x, y;
    fz_take_look(&x, &y);
    int right = fz_button_down(1);
    if (x == 0 && right == right_button_was_down) return;
    right_button_was_down = (unsigned char)right;
    event_t event = { ev_mouse, right ? 1 : 0, (int)(x * 3.0f), 0, 0 };   /* data1 buttons (bit 0 fire), data2 turn; no forward motion */
    D_PostEvent(&event);
}

/* One key change a call, until there are none; Doom calls this in a loop each tic. */
int DG_GetKey(int *pressed, unsigned char *key) {
    if (headless_frames) return 0;
    for (unsigned i = 0; i < KEY_COUNT; i++) {
        unsigned char down = (unsigned char)fz_key_down(KEYS[i].evdev);
        if (down != was_down[i]) {
            was_down[i] = down;
            *pressed = down;
            *key = KEYS[i].doom;
            return 1;
        }
    }
    post_mouse();
    return 0;
}

void DG_SetWindowTitle(const char *title) { (void)title; }   /* lint-allow(void-cast-without-reason): xdg-shell titles are set once, in window_open */
