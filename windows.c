/* Windows platform layer: no C runtime, only kernel32.dll, which is how Windows
   exposes its kernel (it has no stable system-call interface). Built with
   /entry:start, so this file is where the program begins. Windowed play is not
   written for Windows yet; --screenshot and --compare run headless. */

#include "engine.h"

typedef void *HANDLE;
__declspec(dllimport) HANDLE GetStdHandle(u32 which);
__declspec(dllimport) i32 WriteFile(HANDLE file, const void *bytes, u32 count, u32 *written, void *overlapped);
__declspec(dllimport) HANDLE CreateFileA(const char *path, u32 access, u32 share, void *security, u32 disposition,
                                         u32 attributes, HANDLE template_file);
__declspec(dllimport) i32 CloseHandle(HANDLE handle);
__declspec(dllimport) void ExitProcess(u32 code);
__declspec(dllimport) char *GetCommandLineA(void);
__declspec(dllimport) i32 QueryPerformanceCounter(i64 *count);
__declspec(dllimport) i32 QueryPerformanceFrequency(i64 *frequency);
__declspec(dllimport) void *VirtualAlloc(void *address, u64 size, u32 type, u32 protection);
__declspec(dllimport) i32 VirtualFree(void *address, u64 size, u32 type);

int _fltused;   /* the Microsoft toolchain expects this symbol in any program that uses floating point */

void write_output(int to_error, const char *text, u64 length) {
    u32 written;
    WriteFile(GetStdHandle(to_error ? (u32)-12 : (u32)-11), text, (u32)length, &written, 0);
}

int write_file(const char *path, const u8 *bytes, u64 count) {
    HANDLE file = CreateFileA(path, 0x40000000 /* GENERIC_WRITE */, 0, 0, 2 /* CREATE_ALWAYS */, 0x80, 0);
    if (file == (HANDLE)-1) return 0;
    int ok = 1;
    while (ok && count) {
        u32 chunk = count > 0x40000000 ? 0x40000000 : (u32)count, written = 0;
        ok = WriteFile(file, bytes, chunk, &written, 0) && written;
        bytes += written;
        count -= written;
    }
    return CloseHandle(file) && ok;
}

void *allocate_memory(u64 size) {
    void *memory = VirtualAlloc(0, size, 0x3000 /* commit and reserve */, 4 /* read and write */);
    if (!memory) fail("out of memory");
    return memory;
}

void release_memory(void *memory, u64 size) {
    (void)size;
    VirtualFree(memory, 0, 0x8000 /* release */);
}

double now_seconds(void) {
    i64 count, frequency;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    return (double)count / (double)frequency;
}

void __attribute__((noreturn)) exit_program(int code) {
    ExitProcess((u32)code);
    for (;;) {}
}

void window_open(const char *title, u32 width, u32 height) {
    (void)title, (void)width, (void)height;
    fail("windowed play is not written for Windows yet; use --screenshot or --compare");
}

int window_wait(void) { return 0; }
void window_present(const u32 *pixels, u32 width, u32 height) { (void)pixels, (void)width, (void)height; }

/* Split the command line on spaces outside double quotes; the quotes themselves are dropped. */
void start(void) {
    static char line[1024];
    static char *arguments[32];
    int count = 0, quoted = 0, in_argument = 0;
    const char *command = GetCommandLineA();
    char *out = line;
    for (; *command && out < line + sizeof line - 1 && count < 32; command++) {
        if (*command == '"') {
            quoted = !quoted;
        } else if (*command == ' ' && !quoted) {
            if (in_argument) *out++ = 0;
            in_argument = 0;
        } else {
            if (!in_argument) arguments[count++] = out;
            in_argument = 1;
            *out++ = *command;
        }
    }
    *out = 0;
    exit_program(engine_main(count, arguments));
}
