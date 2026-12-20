/* Part of the Doom port in ports/doom, under the GNU GPL v2 like the rest of that folder.
   The FZEngine side of the Doom port: what linux.c needs from an engine core (input, fail and a
   few text helpers, normally in engine.c), and a handful of plain functions the Doom side calls.
   It includes engine.h and no C library header, because engine.h declares memcpy and friends
   with the engine's own types; doomgeneric_fzengine.c is the other half and uses the C library. */

#include "engine.h"

Input input;

void start_program(i64 *stack) __attribute__((noreturn));   /* linux.c */
int fz_doom_main(int argument_count, char **arguments);      /* doomgeneric_fzengine.c */

u64 text_length(const char *text) {
    u64 length = 0;
    while (text[length]) length++;
    return length;
}

int text_equal(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

char *append_text(char *out, const char *text) {
    while (*text) *out++ = *text++;
    *out = 0;
    return out;
}

void __attribute__((noreturn)) fail(const char *reason) {
    write_output(1, "fzdoom: ", 8);
    write_output(1, reason, text_length(reason));
    write_output(1, "\n", 1);
    exit_program(1);
}

/* linux.c calls this once it has the environment (it needs XDG_RUNTIME_DIR and WAYLAND_DISPLAY). */
int engine_main(int argument_count, char **arguments) { return fz_doom_main(argument_count, arguments); }

/* The C library starts the program here, not at linux.c's _start (build.sh makes that one local).
   On Linux x86-64 the kernel leaves argc, argv and envp in a row on the stack, and argv still
   points into that block, so argv[-1] is argc: exactly what linux.c's start_program reads. */
int main(int argument_count __attribute__((unused)), char **arguments) {   /* start_program reads argc from the block */
    start_program((i64 *)arguments - 1);
}

void fz_window_open(const char *title, u32 width, u32 height) { window_open(title, width, height); }
void fz_present(const u32 *pixels, u32 width, u32 height) { window_present(pixels, width, height); }
int fz_window_wait(void) { return window_wait(); }
double fz_seconds(void) { return now_seconds(); }
int fz_key_down(u32 evdev_code) { return evdev_code < 256 && input.down[evdev_code]; }
int fz_button_down(u32 button) { return button < 3 && input.buttons[button]; }

void fz_take_look(float *x, float *y) {   /* pointer movement while dragging since the last call, in window pixels */
    *x = input.look_x, *y = input.look_y;
    input.look_x = input.look_y = 0;
}
