/* macOS platform layer. macOS has no stable system-call interface: libSystem is
   the operating system's own API there, as kernel32 is on Windows. This file uses
   its write, open, close, clock and exit calls and nothing else. Windowed play is
   not written for macOS yet; --screenshot and --compare run headless. */

#include "engine.h"

extern i64 write(int fd, const void *bytes, u64 count);
extern int open(const char *path, int flags, ...);
extern int close(int fd);
extern u64 clock_gettime_nsec_np(u32 clock);
extern void _exit(int code) __attribute__((noreturn));
extern void *mmap(void *address, u64 length, int protection, int flags, int fd, i64 offset);
extern int munmap(void *address, u64 length);

void write_output(int to_error, const char *text, u64 length) {
    /* lint-allow(ignored-return): console output is best effort, as in linux.c and windows.c; a failed write has nowhere to be reported */
    write(to_error ? 2 : 1, text, length);
}

int write_file(const char *path, const u8 *bytes, u64 count) {
    int fd = open(path, 0x1 | 0x200 | 0x400 /* write, create, truncate */, 0644);
    if (fd < 0) return 0;
    while (count) {
        i64 written = write(fd, bytes, count);
        if (written <= 0) break;
        bytes += written;
        count -= (u64)written;
    }
    return close(fd) == 0 && count == 0;
}

void *allocate_memory(u64 size) {
    void *memory = mmap(0, size, 3 /* read, write */, 0x1002 /* private, anonymous */, -1, 0);
    if (memory == (void *)-1) fail("out of memory");
    return memory;
}

void release_memory(void *memory, u64 size) { munmap(memory, size); }

double now_seconds(void) { return (double)clock_gettime_nsec_np(4 /* CLOCK_MONOTONIC_RAW */) * 1e-9; }

void __attribute__((noreturn)) exit_program(int code) { _exit(code); }

void window_open(const char *title, u32 width, u32 height) {
    (void)title, (void)width, (void)height;
    fail("windowed play is not written for macOS yet; use --screenshot or --compare");
}

int window_wait(void) { return 0; }
void window_present(const u32 *pixels, u32 width, u32 height) { (void)pixels, (void)width, (void)height; }

int main(int argument_count, char **arguments) { return engine_main(argument_count, arguments); }
