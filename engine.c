/* Scratch Engine
   A real-time 3D game renderer written from nothing. The core uses no C library,
   no graphics library and no window library: underneath it there is only the
   Linux kernel, reached with raw system calls, and the desktop compositor,
   spoken to in its own wire protocol (Wayland) over a socket.

   Each frame the game describes the scene once, as a list of vertices (Frame).
   Any backend can draw that list: the software rasterizer in this file, or the
   GPU backends in vulkan.c and opengl.c, which must produce the same picture.

   Controls: WASD move, Shift run, Space jump, drag with the left mouse button
   or use the arrow keys to look, F12 screenshot, Esc quit. Collect the gems. */

#include "engine.h"

/* ======================================================================
   Kernel: system calls and the few memory routines the compiler expects
   ====================================================================== */

enum {
    SYS_WRITE = 1, SYS_CLOSE = 3, SYS_POLL = 7, SYS_MMAP = 9, SYS_SOCKET = 41,
    SYS_CONNECT = 42, SYS_SENDMSG = 46, SYS_RECVMSG = 47, SYS_FTRUNCATE = 77,
    SYS_CLOCK_GETTIME = 228, SYS_EXIT_GROUP = 231, SYS_OPENAT = 257, SYS_MEMFD_CREATE = 319
};

static i64 system_call(i64 number, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f) {
    register i64 r10 __asm__("r10") = d;
    register i64 r8 __asm__("r8") = e;
    register i64 r9 __asm__("r9") = f;
    i64 result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return result;
}

#define SYSCALL(number, a, b, c) system_call(number, (i64)(a), (i64)(b), (i64)(c), 0, 0, 0)

/* The compiler may emit calls to these for struct copies and zeroing. Hidden, so
   that in the GPU build the driver keeps using the system's faster versions. */
#define INTERNAL __attribute__((visibility("hidden")))

INTERNAL void *memset(void *destination, int value, u64 count) {
    u8 *out = destination;
    while (count--) *out++ = (u8)value;
    return destination;
}

INTERNAL void *memcpy(void *destination, const void *source, u64 count) {
    u8 *out = destination;
    const u8 *in = source;
    while (count--) *out++ = *in++;
    return destination;
}

INTERNAL void *memmove(void *destination, const void *source, u64 count) {
    u8 *out = destination;
    const u8 *in = source;
    if (out < in) while (count--) *out++ = *in++;
    else while (count--) out[count] = in[count];
    return destination;
}

static void __attribute__((noreturn)) exit_program(int code) {
    SYSCALL(SYS_EXIT_GROUP, code, 0, 0);
    for (;;) {}
}

u64 text_length(const char *text) {
    u64 length = 0;
    while (text[length]) length++;
    return length;
}

int text_equal(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

static int name_matches(const char *typed, const char *name) {   /* case-insensitive */
    for (; *typed && *name; typed++, name++)
        if ((*typed | 32) != (*name | 32)) return 0;
    return *typed == *name;
}

static char *append_text(char *out, const char *text) {
    while (*text) *out++ = *text++;
    *out = 0;
    return out;
}

static char *append_number(char *out, u64 value) {
    char digits[24];
    int count = 0;
    do digits[count++] = (char)('0' + value % 10); while (value /= 10);
    while (count) *out++ = digits[--count];
    *out = 0;
    return out;
}

void print(const char *text) { SYSCALL(SYS_WRITE, 1, text, text_length(text)); }

void print_number(u64 value) {
    char digits[24];
    append_number(digits, value);
    print(digits);
}

void __attribute__((noreturn)) fail(const char *reason) {
    SYSCALL(SYS_WRITE, 2, "scratch-engine: ", 16);
    SYSCALL(SYS_WRITE, 2, reason, text_length(reason));
    SYSCALL(SYS_WRITE, 2, "\n", 1);
    exit_program(1);
}

static double now_seconds(void) {
    struct { i64 seconds, nanoseconds; } time;
    SYSCALL(SYS_CLOCK_GETTIME, 1 /* CLOCK_MONOTONIC */, &time, 0);
    return (double)time.seconds + (double)time.nanoseconds * 1e-9;
}

static char **environment;

static const char *find_environment(const char *name) {
    u64 length = text_length(name);
    for (char **entry = environment; *entry; entry++) {
        u64 i = 0;
        while (i < length && (*entry)[i] == name[i]) i++;
        if (i == length && (*entry)[i] == '=') return *entry + length + 1;
    }
    return 0;
}

/* ======================================================================
   Math
   ====================================================================== */

#define PI 3.14159265358979

typedef struct { float x, y, z; } Vec3;

static float sine(float angle) {
    double a = angle;
    a -= (double)(i64)(a / (2 * PI)) * (2 * PI);
    if (a > PI) a -= 2 * PI;
    if (a < -PI) a += 2 * PI;
    double term = a, sum = a;
    for (int n = 1; n < 10; n++) {                       /* Taylor series */
        term *= -a * a / ((2 * n) * (2 * n + 1));
        sum += term;
    }
    return (float)sum;
}

static float cosine(float angle) { return sine(angle + (float)(PI / 2)); }

static float square_root(float value) {
    if (value <= 0) return 0;
    float guess = value > 1 ? value : 1;
    for (int i = 0; i < 24; i++) guess = 0.5f * (guess + value / guess);   /* Newton */
    return guess;
}

static Vec3 add(Vec3 a, Vec3 b) { return (Vec3){ a.x + b.x, a.y + b.y, a.z + b.z }; }
static Vec3 subtract(Vec3 a, Vec3 b) { return (Vec3){ a.x - b.x, a.y - b.y, a.z - b.z }; }
static float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float length(Vec3 a) { return square_root(dot(a, a)); }

static Vec3 turn(Vec3 point, float yaw, float tilt) {
    float ct = cosine(tilt), st = sine(tilt), cy = cosine(yaw), sy = sine(yaw);
    Vec3 tilted = { point.x, point.y * ct - point.z * st, point.y * st + point.z * ct };
    return (Vec3){ tilted.x * cy + tilted.z * sy, tilted.y, -tilted.x * sy + tilted.z * cy };
}

/* ======================================================================
   Wayland: the compositor's wire protocol, by hand
   Every message is: object id, (size << 16 | opcode), then 32-bit arguments.
   ====================================================================== */

#define SCALE 2
#define WINDOW_W (RENDER_W * SCALE)
#define WINDOW_H (RENDER_H * SCALE)

struct io_vector { void *base; u64 length; };
struct message_header {
    void *name; u32 name_length;
    struct io_vector *io; u64 io_count;
    void *control; u64 control_length;
    i32 flags;
};
struct control_header { u64 length; i32 level, type; };

static struct {
    int socket, running, configured, sync_done, frame_ready;
    u32 next_id;
    u32 registry, compositor, shm, wm_base, seat, decoration_manager;
    u32 surface, xdg_surface, toplevel, keyboard, pointer;
    u32 sync_callback, frame_callback;
} wl = { .next_id = 2 };   /* id 1 is always the display */

static struct { u32 id; u32 *pixels; int busy; } window_buffer[2];

enum { KEY_ESC = 1, KEY_W = 17, KEY_A = 30, KEY_S = 31, KEY_D = 32, KEY_SHIFT = 42,
       KEY_SPACE = 57, KEY_F12 = 88, KEY_UP = 103, KEY_LEFT = 105, KEY_RIGHT = 106, KEY_DOWN = 108 };

static struct {
    u8 down[256];
    int dragging, screenshot_requested;
    float pointer_x, pointer_y, look_x, look_y;
} input;

static u32 request[256];
static int request_words;
static u32 request_opcode;

static u32 new_id(void) { return wl.next_id++; }   /* ponytail: ids never reused; ~800 days of frames before exhaustion */

static void begin_request(u32 object, u32 opcode) {
    request[0] = object;
    request_opcode = opcode;
    request_words = 2;
}

static void put_u32(u32 value) { request[request_words++] = value; }

static void put_string(const char *text) {
    u32 size = (u32)text_length(text) + 1, padded = (size + 3) & ~3u;
    put_u32(size);
    u8 *bytes = (u8 *)&request[request_words];
    for (u32 i = 0; i < padded; i++) bytes[i] = i < size - 1 ? (u8)text[i] : 0;
    request_words += (int)padded / 4;
}

static void send_request_with_fd(int fd) {
    request[1] = (u32)(request_words * 4) << 16 | request_opcode;
    struct io_vector io = { request, (u64)request_words * 4 };
    struct message_header message = { 0 };
    message.io = &io;
    message.io_count = 1;
    struct { struct control_header header; i32 fd, padding; } control = { { 20, 1, 1 }, fd, 0 };   /* SOL_SOCKET, SCM_RIGHTS */
    if (fd >= 0) {
        message.control = &control;
        message.control_length = sizeof control;
    }
    if (SYSCALL(SYS_SENDMSG, wl.socket, &message, 0) < 0) fail("lost the connection to the compositor");
}

static void send_request(void) { send_request_with_fd(-1); }

static u32 bind_global(u32 name, const char *interface) {
    u32 id = new_id();
    begin_request(wl.registry, 0);
    put_u32(name);
    put_string(interface);
    put_u32(1);   /* version 1 of everything is all we need */
    put_u32(id);
    send_request();
    return id;
}

static int received_fds[16], received_fd_count;

static int take_received_fd(void) {
    if (!received_fd_count) return -1;
    int fd = received_fds[0];
    memmove(received_fds, received_fds + 1, (u64)--received_fd_count * sizeof(int));
    return fd;
}

static void handle_global(const u32 *args) {
    const char *interface = (const char *)&args[2];
    if (text_equal(interface, "wl_compositor")) wl.compositor = bind_global(args[0], interface);
    else if (text_equal(interface, "wl_shm")) wl.shm = bind_global(args[0], interface);
    else if (text_equal(interface, "xdg_wm_base")) wl.wm_base = bind_global(args[0], interface);
    else if (text_equal(interface, "wl_seat") && !wl.seat) wl.seat = bind_global(args[0], interface);
    else if (text_equal(interface, "zxdg_decoration_manager_v1")) wl.decoration_manager = bind_global(args[0], interface);
}

static void handle_key(u32 key, u32 pressed) {
    if (key < sizeof input.down) input.down[key] = (u8)pressed;
    if (pressed && key == KEY_ESC) wl.running = 0;
    if (pressed && key == KEY_F12) input.screenshot_requested = 1;
}

static void handle_pointer(u32 opcode, const u32 *args) {
    if (opcode == 0 || opcode == 2) {   /* enter or motion: positions are 24.8 fixed point */
        float x = (float)(i32)args[opcode == 0 ? 2 : 1] / 256.0f;
        float y = (float)(i32)args[opcode == 0 ? 3 : 2] / 256.0f;
        if (opcode == 2 && input.dragging) {
            input.look_x += x - input.pointer_x;
            input.look_y += y - input.pointer_y;
        }
        input.pointer_x = x;
        input.pointer_y = y;
    } else if (opcode == 1) {
        input.dragging = 0;
    } else if (opcode == 3 && args[2] == 0x110) {   /* BTN_LEFT */
        input.dragging = args[3] == 1;
    }
}

static void handle_event(u32 object, u32 opcode, const u32 *args) {
    if (object == 1 && opcode == 0) {
        SYSCALL(SYS_WRITE, 2, "compositor error: ", 18);
        fail((const char *)&args[3]);
    }
    if (object == wl.registry && opcode == 0) {
        handle_global(args);
    } else if (object == wl.sync_callback && opcode == 0) {
        wl.sync_done = 1;
    } else if (object == wl.frame_callback && opcode == 0) {
        wl.frame_ready = 1;
    } else if (object == wl.wm_base && opcode == 0) {
        begin_request(wl.wm_base, 3);   /* pong, or the compositor thinks we froze */
        put_u32(args[0]);
        send_request();
    } else if (object == wl.xdg_surface && opcode == 0) {
        begin_request(wl.xdg_surface, 4);   /* ack_configure */
        put_u32(args[0]);
        send_request();
        wl.configured = 1;
    } else if (object == wl.toplevel && opcode == 1) {
        wl.running = 0;
    } else if (object == wl.seat && opcode == 0) {
        if ((args[0] & 1) && !wl.pointer) {
            wl.pointer = new_id();
            begin_request(wl.seat, 0);
            put_u32(wl.pointer);
            send_request();
        }
        if ((args[0] & 2) && !wl.keyboard) {
            wl.keyboard = new_id();
            begin_request(wl.seat, 1);
            put_u32(wl.keyboard);
            send_request();
        }
    } else if (object == wl.keyboard) {
        if (opcode == 0) SYSCALL(SYS_CLOSE, take_received_fd(), 0, 0);   /* keymap: raw key codes are enough */
        else if (opcode == 2) memset(input.down, 0, sizeof input.down);
        else if (opcode == 3) handle_key(args[2], args[3]);
    } else if (object == wl.pointer) {
        handle_pointer(opcode, args);
    } else {
        for (int i = 0; i < 2; i++)
            if (object == window_buffer[i].id && opcode == 0) window_buffer[i].busy = 0;
    }
}

static u32 incoming[16384];
static u32 incoming_bytes;

static void receive(void) {
    struct io_vector io = { (u8 *)incoming + incoming_bytes, sizeof incoming - incoming_bytes };
    u64 control[16];
    struct message_header message = { 0 };
    message.io = &io;
    message.io_count = 1;
    message.control = control;
    message.control_length = sizeof control;
    i64 received = SYSCALL(SYS_RECVMSG, wl.socket, &message, 0x40000000 /* MSG_CMSG_CLOEXEC */);
    if (received <= 0) fail("lost the connection to the compositor");
    incoming_bytes += (u32)received;

    u8 *cursor = (u8 *)control, *end = cursor + message.control_length;
    while (cursor + sizeof(struct control_header) <= end) {
        struct control_header *header = (struct control_header *)cursor;
        if (header->length < sizeof *header) break;
        if (header->level == 1 && header->type == 1) {
            i32 *fds = (i32 *)(header + 1);
            for (u64 i = 0; i < (header->length - sizeof *header) / 4; i++) {
                if (received_fd_count < 16) received_fds[received_fd_count++] = fds[i];
                else SYSCALL(SYS_CLOSE, fds[i], 0, 0);
            }
        }
        cursor += (header->length + 7) & ~7ull;
    }
}

static void dispatch(void) {
    u32 offset = 0;
    while (incoming_bytes - offset >= 8) {
        u32 *message = incoming + offset / 4;
        u32 size = message[1] >> 16;
        if (size < 8 || size % 4) fail("compositor sent a malformed message");
        if (incoming_bytes - offset < size) break;
        handle_event(message[0], message[1] & 0xFFFF, message + 2);
        offset += size;
    }
    memmove(incoming, (u8 *)incoming + offset, incoming_bytes - offset);
    incoming_bytes -= offset;
}

static void pump_events(int timeout_ms) {
    struct { i32 fd; i16 events, returned_events; } watch = { wl.socket, 1 /* POLLIN */, 0 };
    if (SYSCALL(SYS_POLL, &watch, 1, timeout_ms) > 0) {
        receive();
        dispatch();
    }
}

static void roundtrip(void) {
    wl.sync_callback = new_id();
    wl.sync_done = 0;
    begin_request(1, 0);   /* wl_display.sync */
    put_u32(wl.sync_callback);
    send_request();
    while (!wl.sync_done) pump_events(-1);
}

static void connect_to_compositor(void) {
    const char *display = find_environment("WAYLAND_DISPLAY");
    const char *runtime = find_environment("XDG_RUNTIME_DIR");
    if (!display) display = "wayland-0";
    if (display[0] != '/' && !runtime) fail("XDG_RUNTIME_DIR is not set");
    if ((runtime ? text_length(runtime) : 0) + text_length(display) + 2 > 108) fail("Wayland socket path is too long");

    struct { u16 family; char path[108]; } address = { 1 /* AF_UNIX */, { 0 } };
    char *end = address.path;
    if (display[0] != '/') end = append_text(append_text(end, runtime), "/");
    append_text(end, display);

    wl.socket = (int)SYSCALL(SYS_SOCKET, 1, 1 | 0x80000 /* SOCK_STREAM | SOCK_CLOEXEC */, 0);
    if (wl.socket < 0 || SYSCALL(SYS_CONNECT, wl.socket, &address, sizeof address) < 0)
        fail("cannot reach the Wayland compositor; is this a Wayland desktop session?");
}

static void create_buffers(void) {
    i64 frame_bytes = (i64)WINDOW_W * WINDOW_H * 4, pool_bytes = frame_bytes * 2;
    int fd = (int)SYSCALL(SYS_MEMFD_CREATE, "scratch-engine", 1 /* MFD_CLOEXEC */, 0);
    if (fd < 0 || SYSCALL(SYS_FTRUNCATE, fd, pool_bytes, 0) < 0) fail("cannot create shared memory");
    u8 *memory = (u8 *)system_call(SYS_MMAP, 0, pool_bytes, 3 /* read|write */, 1 /* MAP_SHARED */, fd, 0);
    if ((u64)memory > (u64)-4096) fail("cannot map shared memory");

    u32 pool = new_id();
    begin_request(wl.shm, 0);   /* create_pool; the fd travels beside the message */
    put_u32(pool);
    put_u32((u32)pool_bytes);
    send_request_with_fd(fd);
    SYSCALL(SYS_CLOSE, fd, 0, 0);

    for (int i = 0; i < 2; i++) {
        window_buffer[i].id = new_id();
        window_buffer[i].pixels = (u32 *)(memory + i * frame_bytes);
        begin_request(pool, 0);   /* create_buffer */
        put_u32(window_buffer[i].id);
        put_u32((u32)(i * frame_bytes));
        put_u32(WINDOW_W);
        put_u32(WINDOW_H);
        put_u32(WINDOW_W * 4);
        put_u32(1);   /* XRGB8888 */
        send_request();
    }
}

static void open_window(const char *title) {
    connect_to_compositor();
    wl.registry = new_id();
    begin_request(1, 1);   /* wl_display.get_registry */
    put_u32(wl.registry);
    send_request();
    roundtrip();   /* globals arrive and get bound */
    if (!wl.compositor || !wl.shm || !wl.wm_base) fail("compositor lacks wl_compositor, wl_shm or xdg_wm_base");
    roundtrip();   /* seat capabilities arrive */

    wl.surface = new_id();
    begin_request(wl.compositor, 0);
    put_u32(wl.surface);
    send_request();
    wl.xdg_surface = new_id();
    begin_request(wl.wm_base, 2);
    put_u32(wl.xdg_surface);
    put_u32(wl.surface);
    send_request();
    wl.toplevel = new_id();
    begin_request(wl.xdg_surface, 1);
    put_u32(wl.toplevel);
    send_request();
    begin_request(wl.toplevel, 2);
    put_string(title);
    send_request();
    begin_request(wl.toplevel, 3);
    put_string("scratch-engine");
    send_request();
    for (u32 opcode = 7; opcode <= 8; opcode++) {   /* max and min size: a fixed window */
        begin_request(wl.toplevel, opcode);
        put_u32(WINDOW_W);
        put_u32(WINDOW_H);
        send_request();
    }
    if (wl.decoration_manager) {   /* ask for a title bar drawn by the desktop */
        u32 decoration = new_id();
        begin_request(wl.decoration_manager, 1);
        put_u32(decoration);
        put_u32(wl.toplevel);
        send_request();
        begin_request(decoration, 1);
        put_u32(2);   /* server side */
        send_request();
    }
    begin_request(wl.surface, 6);   /* commit with no buffer asks for the first configure */
    send_request();
    while (!wl.configured) pump_events(-1);

    create_buffers();
    wl.running = 1;
    wl.frame_ready = 1;
}

static void present(const u32 *pixels, int which) {
    u32 *out = window_buffer[which].pixels;
    for (int y = 0; y < RENDER_H; y++) {   /* each rendered pixel becomes a SCALE x SCALE block */
        const u32 *source = pixels + y * RENDER_W;
        u32 *first_row = out + y * SCALE * WINDOW_W;
        for (int x = 0; x < WINDOW_W; x++) first_row[x] = source[x / SCALE];
        for (int copy = 1; copy < SCALE; copy++) memcpy(first_row + copy * WINDOW_W, first_row, WINDOW_W * 4);
    }
    window_buffer[which].busy = 1;

    begin_request(wl.surface, 1);   /* attach */
    put_u32(window_buffer[which].id);
    put_u32(0);
    put_u32(0);
    send_request();
    begin_request(wl.surface, 2);   /* damage */
    put_u32(0);
    put_u32(0);
    put_u32(WINDOW_W);
    put_u32(WINDOW_H);
    send_request();
    wl.frame_callback = new_id();
    begin_request(wl.surface, 3);   /* ask to be told when to draw the next frame */
    put_u32(wl.frame_callback);
    send_request();
    begin_request(wl.surface, 6);   /* commit */
    send_request();
    wl.frame_ready = 0;
}

/* ======================================================================
   Textures, generated from noise at start-up
   ====================================================================== */

enum { TEXTURE_GROUND, TEXTURE_BRICK, TEXTURE_CRATE, TEXTURE_GEM };

static const int HORIZON[3] = { HORIZON_RGB }, ZENITH[3] = { 58, 108, 190 };
static const Vec3 SUN = { 0.36f, 0.80f, 0.48f };   /* already unit length */

u32 textures[TEXTURE_COUNT][TEXTURE_TEXELS];

static u32 pack_color(int r, int g, int b) {
    r = r < 0 ? 0 : r > 255 ? 255 : r;
    g = g < 0 ? 0 : g > 255 ? 255 : g;
    b = b < 0 ? 0 : b > 255 ? 255 : b;
    return (u32)(r << 16 | g << 8 | b);
}

static u32 noise(u32 x, u32 y, u32 seed) {
    u32 h = x * 374761393u + y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

static void build_textures(void) {
    for (int y = 0; y < TEXTURE_SIZE; y++)
        for (int x = 0; x < TEXTURE_SIZE; x++) {
            int i = y * TEXTURE_SIZE + x, grain = (int)(noise((u32)x, (u32)y, 1) & 31) - 16;

            int slab = ((x >> 5) + (y >> 5)) & 1, seam = (x & 31) == 0 || (y & 31) == 0;
            textures[TEXTURE_GROUND][i] = seam ? pack_color(62, 70, 56)
                : pack_color(108 + slab * 14 + grain, 120 + slab * 10 + grain, 90 + grain);

            int row = y >> 4, shifted = x + (row & 1) * 16;
            int brick_tint = (int)(noise((u32)shifted >> 5, (u32)row, 2) & 31);
            textures[TEXTURE_BRICK][i] = (shifted & 31) < 2 || (y & 15) < 2
                ? pack_color(172 + grain / 2, 166 + grain / 2, 156 + grain / 2)
                : pack_color(140 + brick_tint + grain, 66 + grain, 48 + grain);

            int frame = x < 5 || y < 5 || x > 58 || y > 58 || (x - y < 4 && y - x < 4);
            int plank = (int)(noise((u32)y >> 3, 0, 3) & 15);
            textures[TEXTURE_CRATE][i] = frame ? pack_color(96 + grain, 62 + grain, 32 + grain)
                : pack_color(160 + plank + grain, 112 + plank + grain, 62 + grain);

            int dx = x - 32, dy = y - 32, glow = 64 - (dx * dx + dy * dy) / 16;
            if (glow < 0) glow = 0;
            textures[TEXTURE_GEM][i] = x < 3 || y < 3 || x > 60 || y > 60 ? pack_color(230, 250, 255)
                : pack_color(40 + glow, 170 + glow, 225 + glow);
        }
}

/* ======================================================================
   Frame building: the scene becomes one vertex list every backend draws
   ====================================================================== */

static Frame frame;
static u32 vertex_total;

static void emit_vertex(Vertex vertex) {
    if (vertex_total < MAX_VERTICES) frame.vertex[vertex_total++] = vertex;   /* ponytail: the scene stays far below the cap */
}

/* Screen-space rectangle in render pixels; depth 1 is the far plane (sky), 0 the near (HUD). */
static void emit_rectangle(int left, int top, int width, int height, float depth, u32 color) {
    float x0 = (float)left, y0 = (float)top, x1 = (float)(left + width), y1 = (float)(top + height);
    Vertex corner[4] = { { x0, y1, depth, 0, 0, 0, KIND_SOLID, color }, { x1, y1, depth, 0, 0, 0, KIND_SOLID, color },
                         { x1, y0, depth, 0, 0, 0, KIND_SOLID, color }, { x0, y0, depth, 0, 0, 0, KIND_SOLID, color } };
    static const int order[6] = { 0, 1, 2, 0, 2, 3 };
    for (int i = 0; i < 6; i++) emit_vertex(corner[order[i]]);
}

static float view_depth(Vec3 point) {
    float dx = point.x - frame.camera_x, dy = point.y - frame.camera_y, dz = point.z - frame.camera_z;
    float z = dx * frame.sin_yaw + dz * frame.cos_yaw;
    return dy * frame.sin_pitch + z * frame.cos_pitch;
}

/* Corners run bottom-left, bottom-right, top-right, top-left as seen from the front. */
static void emit_quad(const Vec3 corner[4], float u_repeat, float v_repeat, const float light[4], u32 texture) {
    static const float u_of[4] = { 0, 1, 1, 0 }, v_of[4] = { 1, 1, 0, 0 };
    static const int order[6] = { 0, 1, 2, 0, 2, 3 };
    int behind = 0, beyond = 0;
    for (int k = 0; k < 4; k++) {
        float z = view_depth(corner[k]);
        behind += z < NEAR_PLANE;
        beyond += z > FOG_END;
    }
    if (behind == 4 || beyond == 4) return;
    for (int i = 0; i < 6; i++) {
        int k = order[i];
        emit_vertex((Vertex){ corner[k].x, corner[k].y, corner[k].z, u_of[k] * u_repeat, v_of[k] * v_repeat, light[k], texture, 0 });
    }
}

/* Corner i of a cuboid is (x bit 1, y bit 2, z bit 4). */
static const int CUBE_FACE[6][4] = { { 0, 1, 3, 2 }, { 5, 4, 6, 7 }, { 4, 0, 2, 6 },
                                     { 1, 5, 7, 3 }, { 2, 3, 7, 6 }, { 4, 5, 1, 0 } };
static const Vec3 CUBE_NORMAL[6] = { { 0, 0, -1 }, { 0, 0, 1 }, { -1, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 } };

static void emit_cuboid(const Vec3 corner[8], const Vec3 normal[6], u32 texture, float texture_size, float glow) {
    Vec3 camera = { frame.camera_x, frame.camera_y, frame.camera_z };
    for (int f = 0; f < 6; f++) {
        Vec3 quad[4];
        for (int k = 0; k < 4; k++) quad[k] = corner[CUBE_FACE[f][k]];
        if (dot(normal[f], subtract(camera, quad[0])) <= 0) continue;   /* faces away */

        float sunlight = dot(normal[f], SUN), light[4];
        float face_light = 0.38f + 0.62f * (sunlight > 0 ? sunlight : 0) + glow;
        for (int k = 0; k < 4; k++) light[k] = quad[k].y < 0.01f ? face_light * 0.55f : face_light;   /* darker where it meets the ground */
        emit_quad(quad, length(subtract(quad[1], quad[0])) / texture_size,
                  length(subtract(quad[3], quad[0])) / texture_size, light, texture);
    }
}

static void emit_sky(void) {
    for (int y = 0; y < RENDER_H; y++) {
        float ray_y = (RENDER_H * 0.5f - (y + 0.5f)) / FOCAL;
        float up = (ray_y * frame.cos_pitch + frame.sin_pitch) / square_root(ray_y * ray_y + 1);
        float t = up * 2.0f;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        emit_rectangle(0, y, RENDER_W, 1, 1.0f,
                       pack_color((int)(HORIZON[0] + (ZENITH[0] - HORIZON[0]) * t),
                                  (int)(HORIZON[1] + (ZENITH[1] - HORIZON[1]) * t),
                                  (int)(HORIZON[2] + (ZENITH[2] - HORIZON[2]) * t)));
    }
}

/* A 3x5 pixel font for digits and '/', one bit per dot. */
static const u16 GLYPH[11] = { 0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF, 0x12A4 };

static void emit_text(int left, int top, const char *text, u32 color) {
    const int dot_size = 2;
    for (; *text; text++, left += 4 * dot_size) {
        int glyph = *text == '/' ? 10 : *text - '0';
        if (glyph < 0 || glyph > 10) continue;
        for (int pass = 0; pass < 2; pass++)   /* shadow first, then the dots */
            for (int row = 0; row < 5; row++)
                for (int column = 0; column < 3; column++)
                    if (GLYPH[glyph] >> (14 - (row * 3 + column)) & 1)
                        emit_rectangle(left + column * dot_size + (pass ? 0 : 1), top + row * dot_size + (pass ? 0 : 1),
                                       dot_size, dot_size, 0.0f, pass ? color : 0);
    }
}

/* ======================================================================
   Software backend: near-plane clipping, perspective-correct textured
   triangles, depth buffer, distance fog
   ====================================================================== */

typedef struct { float x, y, z, u, v, light; } ViewVertex;
typedef struct { float x, y, inverse_z, u_over_z, v_over_z, light_over_z; } ScreenVertex;

static u32 *target;
static float depth_buffer[RENDER_W * RENDER_H];   /* stores 1/z: bigger is closer */

static u32 shade(u32 texel, float light, float fog) {
    float keep = (1 - fog) * light;
    return pack_color((int)((float)(texel >> 16 & 255) * keep + (float)HORIZON[0] * fog),
                      (int)((float)(texel >> 8 & 255) * keep + (float)HORIZON[1] * fog),
                      (int)((float)(texel & 255) * keep + (float)HORIZON[2] * fog));
}

static void raster_triangle(const ScreenVertex *p[3], u32 kind, u32 color) {
    float area = (p[1]->x - p[0]->x) * (p[2]->y - p[0]->y) - (p[1]->y - p[0]->y) * (p[2]->x - p[0]->x);
    if (area >= 0) return;   /* facing away, or edge-on */

    float left = p[0]->x, right = p[0]->x, top = p[0]->y, bottom = p[0]->y;
    for (int k = 1; k < 3; k++) {
        if (p[k]->x < left) left = p[k]->x;
        if (p[k]->x > right) right = p[k]->x;
        if (p[k]->y < top) top = p[k]->y;
        if (p[k]->y > bottom) bottom = p[k]->y;
    }
    int x0 = left < 0 ? 0 : (int)left, x1 = right > RENDER_W - 1 ? RENDER_W - 1 : (int)right;
    int y0 = top < 0 ? 0 : (int)top, y1 = bottom > RENDER_H - 1 ? RENDER_H - 1 : (int)bottom;
    if (x0 > x1 || y0 > y1) return;

    /* Barycentric weights from edge functions, stepped incrementally across the box. */
    float inverse_area = 1.0f / area, step_x[3], step_y[3], row[3];
    for (int k = 0; k < 3; k++) {
        const ScreenVertex *a = p[(k + 1) % 3], *b = p[(k + 2) % 3];
        step_x[k] = (a->y - b->y) * inverse_area;
        step_y[k] = (b->x - a->x) * inverse_area;
        row[k] = ((b->x - a->x) * (y0 + 0.5f - a->y) - (b->y - a->y) * (x0 + 0.5f - a->x)) * inverse_area;
    }
    const float edge_tolerance = -1e-5f;   /* closes hairline cracks between neighbouring triangles */
    const u32 *texture = textures[kind & 3];

    for (int y = y0; y <= y1; y++) {
        float w0 = row[0], w1 = row[1], w2 = row[2];
        u32 *pixel = target + y * RENDER_W;
        float *depth = depth_buffer + y * RENDER_W;
        for (int x = x0; x <= x1; x++, w0 += step_x[0], w1 += step_x[1], w2 += step_x[2]) {
            if (w0 < edge_tolerance || w1 < edge_tolerance || w2 < edge_tolerance) continue;
            float inverse_z = w0 * p[0]->inverse_z + w1 * p[1]->inverse_z + w2 * p[2]->inverse_z;
            if (inverse_z < depth[x]) continue;   /* equal passes, like the GPUs' less-or-equal */
            depth[x] = inverse_z;
            if (kind == KIND_SOLID) {
                pixel[x] = color;
                continue;
            }
            float z = 1.0f / inverse_z;   /* attributes divided by z interpolate linearly on screen */
            int tu = (int)((w0 * p[0]->u_over_z + w1 * p[1]->u_over_z + w2 * p[2]->u_over_z) * z * TEXTURE_SIZE) & (TEXTURE_SIZE - 1);
            int tv = (int)((w0 * p[0]->v_over_z + w1 * p[1]->v_over_z + w2 * p[2]->v_over_z) * z * TEXTURE_SIZE) & (TEXTURE_SIZE - 1);
            float light = (w0 * p[0]->light_over_z + w1 * p[1]->light_over_z + w2 * p[2]->light_over_z) * z;
            float fog = (z - FOG_START) * (1.0f / (FOG_END - FOG_START));
            fog = fog < 0 ? 0 : fog > 1 ? 1 : fog;
            pixel[x] = shade(texture[tv << TEXTURE_BITS | tu], light, fog);
        }
        for (int k = 0; k < 3; k++) row[k] += step_y[k];
    }
}

static ScreenVertex project(const ViewVertex *v) {
    float iz = 1.0f / v->z;
    return (ScreenVertex){ RENDER_W * 0.5f + v->x * iz * FOCAL, RENDER_H * 0.5f - v->y * iz * FOCAL,
                           iz, v->u * iz, v->v * iz, v->light * iz };
}

static ViewVertex lerp_vertex(const ViewVertex *a, const ViewVertex *b, float t) {
    return (ViewVertex){ a->x + (b->x - a->x) * t, a->y + (b->y - a->y) * t, a->z + (b->z - a->z) * t,
                         a->u + (b->u - a->u) * t, a->v + (b->v - a->v) * t,
                         a->light + (b->light - a->light) * t };
}

static ViewVertex to_view(const Frame *f, const Vertex *vertex) {
    float dx = vertex->x - f->camera_x, dy = vertex->y - f->camera_y, dz = vertex->z - f->camera_z;
    float x = dx * f->cos_yaw - dz * f->sin_yaw;
    float z = dx * f->sin_yaw + dz * f->cos_yaw;
    return (ViewVertex){ x, dy * f->cos_pitch - z * f->sin_pitch, dy * f->sin_pitch + z * f->cos_pitch,
                         vertex->u, vertex->v, vertex->light };
}

/* Cut away the part of the triangle behind the camera; what remains is up to a quad. */
static void draw_world_triangle(const Frame *f, const Vertex *triangle) {
    ViewVertex in[3], polygon[4];
    for (int k = 0; k < 3; k++) in[k] = to_view(f, &triangle[k]);
    int count = 0;
    for (int i = 0; i < 3; i++) {
        const ViewVertex *current = &in[i], *next = &in[(i + 1) % 3];
        int current_inside = current->z >= NEAR_PLANE, next_inside = next->z >= NEAR_PLANE;
        if (current_inside) polygon[count++] = *current;
        if (current_inside != next_inside)
            polygon[count++] = lerp_vertex(current, next, (NEAR_PLANE - current->z) / (next->z - current->z));
    }
    for (int i = 1; i + 1 < count; i++) {
        ScreenVertex a = project(&polygon[0]), b = project(&polygon[i]), c = project(&polygon[i + 1]);
        const ScreenVertex *points[3] = { &a, &b, &c };
        raster_triangle(points, triangle[0].kind, 0);
    }
}

static void draw_screen_triangles(const Vertex *vertex, u32 count) {
    for (u32 i = 0; i + 2 < count; i += 3) {
        ScreenVertex s[3];
        for (int k = 0; k < 3; k++)   /* depth 1 (sky) sits behind everything, depth 0 (HUD) in front */
            s[k] = (ScreenVertex){ vertex[i + k].x, vertex[i + k].y, (1 - vertex[i + k].z) * 1e30f, 0, 0, 0 };
        const ScreenVertex *points[3] = { &s[0], &s[1], &s[2] };
        raster_triangle(points, KIND_SOLID, vertex[i].color);
    }
}

static int software_start(int validate) { (void)validate; return 1; }
static u32 software_stop(void) { return 0; }

static void software_draw(const Frame *f, u32 *pixels) {
    target = pixels;
    for (int i = 0; i < RENDER_W * RENDER_H; i++) depth_buffer[i] = -1;
    draw_screen_triangles(f->vertex, f->sky_count);
    const Vertex *world = f->vertex + f->sky_count;
    for (u32 i = 0; i + 2 < f->world_count; i += 3) draw_world_triangle(f, world + i);
    draw_screen_triangles(world + f->world_count, f->hud_count);
}

static const Backend software_backend = { "Software", software_start, software_draw, software_stop };

#ifdef GPU_BACKENDS
extern const Backend vulkan_backend, opengl_backend;
static const Backend *const backends[] = { &software_backend, &vulkan_backend, &opengl_backend };
#else
static const Backend *const backends[] = { &software_backend };
#endif
#define BACKEND_COUNT (int)(sizeof backends / sizeof backends[0])

/* The GPU backends use the same camera as to_view, expressed as matrices. */
void frame_matrices(const Frame *f, ClipConvention convention, float world[16], float screen[16]) {
    float cy = f->cos_yaw, sy = f->sin_yaw, cp = f->cos_pitch, sp = f->sin_pitch;
    float rotation[3][3] = { { cy, 0, -sy }, { -sy * sp, cp, -cy * sp }, { sy * cp, sp, cy * cp } };
    float camera[3] = { f->camera_x, f->camera_y, f->camera_z }, view[3][4];
    for (int r = 0; r < 3; r++) {
        view[r][3] = 0;
        for (int c = 0; c < 3; c++) {
            view[r][c] = rotation[r][c];
            view[r][3] -= rotation[r][c] * camera[c];
        }
    }
    int vulkan = convention == CLIP_VULKAN;
    float scale_x = 2 * FOCAL / RENDER_W, scale_y = (vulkan ? -2 : 2) * FOCAL / RENDER_H;
    float near = vulkan ? NEAR_PLANE : 2 * NEAR_PLANE;   /* depth 0 or -1 lands exactly on the near plane */
    for (int c = 0; c < 4; c++) {
        world[c * 4 + 0] = view[0][c] * scale_x;
        world[c * 4 + 1] = view[1][c] * scale_y;
        world[c * 4 + 2] = view[2][c] - (c == 3 ? near : 0);
        world[c * 4 + 3] = view[2][c];
    }
    for (int i = 0; i < 16; i++) screen[i] = 0;
    screen[0] = 2.0f / RENDER_W;
    screen[5] = (vulkan ? 2.0f : -2.0f) / RENDER_H;
    screen[10] = vulkan ? 1 : 2;
    screen[12] = -1;
    screen[13] = vulkan ? -1 : 1;
    screen[14] = vulkan ? 0 : -1;
    screen[15] = 1;
}

/* ======================================================================
   PNG files: CRC32, Adler-32 and uncompressed deflate blocks by hand
   ====================================================================== */

#define PNG_RAW_SIZE (RENDER_H * (1 + RENDER_W * 3))
static u8 png_raw[PNG_RAW_SIZE];
static u8 png_idat[2 + PNG_RAW_SIZE + (PNG_RAW_SIZE / 65535 + 1) * 5 + 4];

static u32 crc_update(u32 crc, const u8 *bytes, u64 count) {
    for (u64 i = 0; i < count; i++) {
        crc ^= bytes[i];
        for (int bit = 0; bit < 8; bit++) crc = crc & 1 ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
    }
    return crc;
}

static void put_big_endian(u8 *out, u32 value) {
    out[0] = (u8)(value >> 24);
    out[1] = (u8)(value >> 16);
    out[2] = (u8)(value >> 8);
    out[3] = (u8)value;
}

static int write_all(int fd, const u8 *bytes, u64 count) {
    while (count) {
        i64 written = SYSCALL(SYS_WRITE, fd, bytes, count);
        if (written <= 0) return 0;
        bytes += written;
        count -= (u64)written;
    }
    return 1;
}

static int write_chunk(int fd, const char *type, const u8 *data, u32 size) {
    u8 header[8], footer[4];
    put_big_endian(header, size);
    memcpy(header + 4, type, 4);
    put_big_endian(footer, crc_update(crc_update(0xFFFFFFFFu, header + 4, 4), data, size) ^ 0xFFFFFFFFu);
    return write_all(fd, header, 8) && write_all(fd, data, size) && write_all(fd, footer, 4);
}

static void save_png(const char *path, const u32 *pixels) {
    u32 r = 0;
    for (int i = 0; i < RENDER_W * RENDER_H; i++) {
        if (i % RENDER_W == 0) png_raw[r++] = 0;   /* filter: none */
        png_raw[r++] = (u8)(pixels[i] >> 16);
        png_raw[r++] = (u8)(pixels[i] >> 8);
        png_raw[r++] = (u8)pixels[i];
    }

    u32 i = 0, adler_low = 1, adler_high = 0;
    png_idat[i++] = 0x78;   /* zlib header */
    png_idat[i++] = 0x01;
    for (u32 done = 0; done < PNG_RAW_SIZE;) {
        u32 block = PNG_RAW_SIZE - done > 65535 ? 65535 : PNG_RAW_SIZE - done;
        png_idat[i++] = done + block == PNG_RAW_SIZE;   /* last-block flag; type 0 = stored */
        png_idat[i++] = (u8)block;
        png_idat[i++] = (u8)(block >> 8);
        png_idat[i++] = (u8)~block;
        png_idat[i++] = (u8)(~block >> 8);
        for (u32 k = 0; k < block; k++) {
            u8 byte = png_raw[done + k];
            png_idat[i++] = byte;
            adler_low = (adler_low + byte) % 65521;
            adler_high = (adler_high + adler_low) % 65521;
        }
        done += block;
    }
    put_big_endian(png_idat + i, adler_high << 16 | adler_low);
    i += 4;

    u8 header[13] = { 0 };
    put_big_endian(header, RENDER_W);
    put_big_endian(header + 4, RENDER_H);
    header[8] = 8;   /* bits per channel */
    header[9] = 2;   /* RGB */

    int fd = (int)system_call(SYS_OPENAT, -100 /* current directory */, (i64)path,
                              01 | 0100 | 01000 | 02000000 /* write, create, truncate, cloexec */, 0644, 0, 0);
    int saved = fd >= 0 && write_all(fd, (const u8 *)"\x89PNG\r\n\x1a\n", 8) && write_chunk(fd, "IHDR", header, 13) &&
                write_chunk(fd, "IDAT", png_idat, i) && write_chunk(fd, "IEND", header, 0);
    if (fd >= 0) SYSCALL(SYS_CLOSE, fd, 0, 0);
    print(saved ? "Saved " : "Could not save ");
    print(path);
    print("\n");
}

static void save_screenshot(const Backend *backend, const u32 *pixels) {
    char path[64];
    append_text(append_text(append_text(path, "Screenshot "), backend->name), ".png");
    save_png(path, pixels);
}

/* ======================================================================
   Game: a walled yard of pillars, crates and a platform, with gems to find
   ====================================================================== */

#define PLAYER_RADIUS 0.35f
#define PLAYER_HEIGHT 1.7f
#define EYE_HEIGHT 1.55f
#define CRATE 1.2f

typedef struct { Vec3 min, max; u32 texture; float texture_size; } Box;
typedef struct { Vec3 position; float phase; int collected; } Gem;

static Box boxes[48];
static int box_count;
static Gem gems[16];
static int gem_count, gems_collected;
static struct { Vec3 position; float velocity_y, yaw, pitch; int grounded; } player;

static void add_box(float x, float y, float z, float width, float height, float depth, u32 texture, float texture_size) {
    boxes[box_count++] = (Box){ { x, y, z }, { x + width, y + height, z + depth }, texture, texture_size };
}

static void add_crate(float x, int level, float z) { add_box(x, level * CRATE, z, CRATE, CRATE, CRATE, TEXTURE_CRATE, CRATE); }

static void add_gem(float x, float y, float z) {
    gems[gem_count] = (Gem){ { x, y, z }, (float)gem_count * 1.7f, 0 };
    gem_count++;
}

static void build_level(void) {
    add_box(-41, 0, -41, 82, 4, 1, TEXTURE_BRICK, 2);   /* outer walls */
    add_box(-41, 0, 40, 82, 4, 1, TEXTURE_BRICK, 2);
    add_box(-41, 0, -40, 1, 4, 80, TEXTURE_BRICK, 2);
    add_box(40, 0, -40, 1, 4, 80, TEXTURE_BRICK, 2);

    static const float pillar[7][2] = { { -14, -14 }, { 14, -14 }, { -14, 14 }, { 14, 14 }, { 0, 24 }, { -28, 0 }, { 28, 0 } };
    for (int i = 0; i < 7; i++) add_box(pillar[i][0] - 1, 0, pillar[i][1] - 1, 2, 6, 2, TEXTURE_BRICK, 2);

    add_box(-24, 0, 14, 8, 2.4f, 8, TEXTURE_BRICK, 2);   /* raised platform, reached from a crate */
    add_crate(-16, 0, 17);

    add_crate(6, 0, -4);   /* staircase */
    add_crate(7.2f, 0, -4);
    add_crate(7.2f, 1, -4);
    add_crate(8.4f, 0, -4);
    add_crate(8.4f, 1, -4);
    add_crate(8.4f, 2, -4);

    add_crate(-4, 0, -18);
    add_crate(-2.8f, 0, -18);
    add_crate(-3.4f, 1, -18);
    add_crate(18, 0, 8);
    add_crate(20, 0, -20);
    add_crate(20, 1, -20);
    add_crate(-22, 0, -26);

    add_gem(0, 1, -22);
    add_gem(-9, 1, -6);
    add_gem(9.0f, 4.6f, -3.4f);
    add_gem(-20, 3.4f, 18);
    add_gem(-2.8f, 3.4f, -17.4f);
    add_gem(20.6f, 3.4f, -19.4f);
    add_gem(32, 1, 32);
    add_gem(-32, 1, -32);
    add_gem(33, 1, -30);
    add_gem(0, 1, 32);

    player.position = (Vec3){ 0, 0, -30 };
}

static int player_touches(const Box *box) {
    Vec3 p = player.position;
    return p.x + PLAYER_RADIUS > box->min.x && p.x - PLAYER_RADIUS < box->max.x &&
           p.z + PLAYER_RADIUS > box->min.z && p.z - PLAYER_RADIUS < box->max.z &&
           p.y + PLAYER_HEIGHT > box->min.y && p.y < box->max.y;
}

/* Move along one axis at a time, so a blocked axis doesn't stop the others (sliding along walls). */
static void move_player(int axis, float amount) {
    float *coordinate = axis == 0 ? &player.position.x : axis == 1 ? &player.position.y : &player.position.z;
    *coordinate += amount;
    for (int i = 0; i < box_count; i++) {
        const Box *box = &boxes[i];
        if (!player_touches(box)) continue;
        if (axis == 1) {
            player.grounded |= amount < 0;
            *coordinate = amount < 0 ? box->max.y : box->min.y - PLAYER_HEIGHT;
            player.velocity_y = 0;
        } else {
            float low = axis == 0 ? box->min.x : box->min.z, high = axis == 0 ? box->max.x : box->max.z;
            *coordinate = amount > 0 ? low - PLAYER_RADIUS - 0.001f : high + PLAYER_RADIUS + 0.001f;
        }
    }
}

static void update_game(float dt) {
    const u8 *down = input.down;
    player.yaw += input.look_x * 0.0035f + (float)(down[KEY_RIGHT] - down[KEY_LEFT]) * 2.2f * dt;
    player.pitch += -input.look_y * 0.0035f + (float)(down[KEY_UP] - down[KEY_DOWN]) * 1.6f * dt;
    player.pitch = player.pitch < -1.45f ? -1.45f : player.pitch > 1.45f ? 1.45f : player.pitch;
    input.look_x = input.look_y = 0;

    float forward = (float)(down[KEY_W] - down[KEY_S]), strafe = (float)(down[KEY_D] - down[KEY_A]);
    if (forward != 0 && strafe != 0) forward *= 0.7071f, strafe *= 0.7071f;
    float step = (down[KEY_SHIFT] ? 9.0f : 5.0f) * dt, sy = sine(player.yaw), cy = cosine(player.yaw);
    move_player(0, (forward * sy + strafe * cy) * step);
    move_player(2, (forward * cy - strafe * sy) * step);

    if (down[KEY_SPACE] && player.grounded) player.velocity_y = 7.5f;
    player.velocity_y -= 20.0f * dt;
    player.grounded = 0;
    move_player(1, player.velocity_y * dt);
    if (player.position.y < 0) {
        player.position.y = 0;
        player.velocity_y = 0;
        player.grounded = 1;
    }

    Vec3 chest = add(player.position, (Vec3){ 0, 0.9f, 0 });
    for (int i = 0; i < gem_count; i++) {
        Vec3 offset = subtract(gems[i].position, chest);
        if (gems[i].collected || dot(offset, offset) > 1.2f * 1.2f) continue;
        gems[i].collected = 1;
        char line[64], *end = append_text(line, "Gem collected: ");
        end = append_number(end, (u64)++gems_collected);
        end = append_text(end, "/");
        end = append_number(end, (u64)gem_count);
        append_text(end, gems_collected == gem_count ? "  -- all found!\n" : "\n");
        print(line);
    }
}

static void build_frame(float time, int fps) {
    frame.camera_x = player.position.x;
    frame.camera_y = player.position.y + EYE_HEIGHT;
    frame.camera_z = player.position.z;
    frame.cos_yaw = cosine(player.yaw);
    frame.sin_yaw = sine(player.yaw);
    frame.cos_pitch = cosine(player.pitch);
    frame.sin_pitch = sine(player.pitch);
    vertex_total = 0;

    emit_sky();
    frame.sky_count = vertex_total;

    static const float ground_light[4] = { 0.88f, 0.88f, 0.88f, 0.88f };
    for (int tx = -10; tx < 10; tx++)
        for (int tz = -10; tz < 10; tz++) {
            float x = (float)tx * 4, z = (float)tz * 4;
            Vec3 tile[4] = { { x, 0, z }, { x + 4, 0, z }, { x + 4, 0, z + 4 }, { x, 0, z + 4 } };
            emit_quad(tile, 2, 2, ground_light, TEXTURE_GROUND);
        }

    for (int i = 0; i < box_count; i++) {
        Vec3 corner[8];
        for (int c = 0; c < 8; c++)
            corner[c] = (Vec3){ c & 1 ? boxes[i].max.x : boxes[i].min.x, c & 2 ? boxes[i].max.y : boxes[i].min.y,
                                c & 4 ? boxes[i].max.z : boxes[i].min.z };
        emit_cuboid(corner, CUBE_NORMAL, boxes[i].texture, boxes[i].texture_size, 0);
    }

    for (int i = 0; i < gem_count; i++) {
        if (gems[i].collected) continue;
        float spin = time * 2 + gems[i].phase, tilt = 0.6f;
        Vec3 centre = add(gems[i].position, (Vec3){ 0, 0.15f * sine(time * 3 + gems[i].phase), 0 });
        Vec3 corner[8], normal[6];
        for (int c = 0; c < 8; c++)
            corner[c] = add(centre, turn((Vec3){ c & 1 ? 0.25f : -0.25f, c & 2 ? 0.25f : -0.25f, c & 4 ? 0.25f : -0.25f }, spin, tilt));
        for (int f = 0; f < 6; f++) normal[f] = turn(CUBE_NORMAL[f], spin, tilt);
        emit_cuboid(corner, normal, TEXTURE_GEM, 0.5f, 0.45f);
    }
    frame.world_count = vertex_total - frame.sky_count;

    emit_rectangle(RENDER_W / 2 - 4, RENDER_H / 2, 9, 1, 0.0f, 0xFFFFFF);   /* crosshair */
    emit_rectangle(RENDER_W / 2, RENDER_H / 2 - 4, 1, 9, 0.0f, 0xFFFFFF);
    char text[32], *end = append_number(text, (u64)gems_collected);
    append_number(append_text(end, "/"), (u64)gem_count);
    emit_rectangle(8, 9, 7, 7, 0.0f, textures[TEXTURE_GEM][32 * TEXTURE_SIZE + 32]);
    emit_text(20, 8, text, gems_collected == gem_count ? 0xFFD040 : 0xFFFFFF);
    append_number(text, (u64)fps);
    emit_text(8, 24, text, 0xB0B0B0);
    frame.hud_count = vertex_total - frame.sky_count - frame.world_count;
}

/* The fixed view used for screenshots and backend comparison. */
static void build_reference_frame(void) {
    player.position = (Vec3){ -7, 0, -29 };
    player.yaw = 0.35f;
    player.pitch = 0;
    build_frame(0.7f, 60);
}

/* ======================================================================
   Backend comparison: same frame on every backend, diffed against software
   ====================================================================== */

static u32 pixels[RENDER_W * RENDER_H], reference_pixels[RENDER_W * RENDER_H], difference_pixels[RENDER_W * RENDER_H];

#define CLOSE_ENOUGH 2   /* channel levels; edge pixels may differ more, see the report */

static int compare_backends(void) {
    build_reference_frame();
    software_draw(&frame, reference_pixels);
    save_screenshot(&software_backend, reference_pixels);
    if (BACKEND_COUNT == 1) {
        print("This build has no GPU backends. Build with ./build.sh gpu\n");
        return 1;
    }

    int all_passed = 1;
    for (int b = 1; b < BACKEND_COUNT; b++) {
        const Backend *backend = backends[b];
        print("\n== ");
        print(backend->name);
        print(" ==\n");
        if (!backend->start(1)) {
            print("FAIL: backend could not start\n");
            all_passed = 0;
            continue;
        }
        backend->draw(&frame, pixels);
        u32 messages = backend->stop();
        save_screenshot(backend, pixels);

        u32 identical = 0, close = 0, largest = 0;
        for (int i = 0; i < RENDER_W * RENDER_H; i++) {
            u32 worst = 0;
            for (int shift = 0; shift <= 16; shift += 8) {
                int a = (int)(pixels[i] >> shift & 255), r = (int)(reference_pixels[i] >> shift & 255);
                u32 gap = (u32)(a > r ? a - r : r - a);
                if (gap > worst) worst = gap;
            }
            identical += worst == 0;
            close += worst <= CLOSE_ENOUGH;
            if (worst > largest) largest = worst;
            u32 dim = (reference_pixels[i] >> 2) & 0x3F3F3F;   /* the reference, darkened, with differences in red */
            difference_pixels[i] = worst > CLOSE_ENOUGH ? 0xFF2020 : dim;
        }
        char path[64];
        append_text(append_text(append_text(path, "Difference "), backend->name), ".png");
        save_png(path, difference_pixels);

        u64 total = RENDER_W * RENDER_H;
        u64 close_hundredths = (u64)close * 10000 / total;
        int passed = messages == 0 && close_hundredths >= 9900;
        all_passed &= passed;
        print("validation messages: ");
        print_number(messages);
        print("\nidentical pixels:    ");
        print_number((u64)identical * 100 / total);
        print("%\nwithin 2 levels:     ");
        print_number(close_hundredths / 100);
        print(".");
        if (close_hundredths % 100 < 10) print("0");
        print_number(close_hundredths % 100);
        print("%\nlargest difference:  ");
        print_number(largest);
        print(passed ? "\nPASS\n" : "\nFAIL (needs zero validation messages and 99% of pixels within 2 levels)\n");
    }
    return all_passed ? 0 : 1;
}

/* ======================================================================
   Entry point: there is no C runtime, so we start at _start ourselves
   ====================================================================== */

static int play(const Backend *backend, int validate) {
    if (!backend->start(validate)) fail("this backend could not start");
    char title[64];
    append_text(append_text(title, "Scratch Engine - "), backend->name);
    open_window(title);
    print("Scratch Engine running on ");
    print(backend->name);
    print(". WASD move, Shift run, Space jump, drag mouse to look, F12 screenshot, Esc quit.\n");

    double start = now_seconds(), last = start, fps_timer = start;
    int frames = 0, fps = 0;
    while (wl.running) {
        int free_buffer = !window_buffer[0].busy ? 0 : !window_buffer[1].busy ? 1 : -1;
        int can_draw = wl.frame_ready && free_buffer >= 0;
        pump_events(can_draw ? 0 : 1000);
        if (!can_draw || !wl.running) continue;

        double time = now_seconds();
        float dt = (float)(time - last);
        last = time;
        update_game(dt > 0.05f ? 0.05f : dt);
        build_frame((float)(time - start), fps);
        backend->draw(&frame, pixels);
        if (input.screenshot_requested) {
            input.screenshot_requested = 0;
            save_screenshot(backend, pixels);
        }
        present(pixels, free_buffer);

        frames++;
        if (time - fps_timer >= 1) {
            char line[32];
            append_text(append_number(append_text(line, "fps "), (u64)frames), "\n");
            print(line);
            fps = frames;
            frames = 0;
            fps_timer = time;
        }
    }
    u32 messages = backend->stop();
    if (validate) {
        print_number(messages);
        print(" validation messages\n");
    }
    return 0;
}

static int run(int argument_count, char **arguments) {
    const Backend *backend = &software_backend;
    int validate = 0, screenshot = 0, compare = 0;
    for (int i = 1; i < argument_count; i++) {
        if (text_equal(arguments[i], "--validate")) validate = 1;
        else if (text_equal(arguments[i], "--screenshot")) screenshot = 1;
        else if (text_equal(arguments[i], "--compare")) compare = 1;
        else if (text_equal(arguments[i], "--backend") && i + 1 < argument_count) {
            backend = 0;
            for (int b = 0; b < BACKEND_COUNT; b++)
                if (name_matches(arguments[i + 1], backends[b]->name)) backend = backends[b];
            if (!backend) fail("unknown backend; this build has: software"
#ifdef GPU_BACKENDS
                               ", vulkan, opengl"
#endif
            );
            i++;
        } else {
            fail("usage: scratch-engine [--backend name] [--validate] [--screenshot | --compare]");
        }
    }

    build_textures();
    build_level();
    if (compare) return compare_backends();
    if (screenshot) {   /* render one frame with no window */
        if (!backend->start(validate)) fail("this backend could not start");
        build_reference_frame();
        backend->draw(&frame, pixels);
        u32 messages = backend->stop();
        save_screenshot(backend, pixels);
        return validate && messages;
    }
    return play(backend, validate);
}

__attribute__((used, noreturn)) void start_program(i64 *stack) {
    int argument_count = (int)stack[0];
    char **arguments = (char **)(stack + 1);
    environment = arguments + argument_count + 1;
    exit_program(run(argument_count, arguments));
}

__asm__(".text\n"
        ".global _start\n"
        "_start:\n"
        "    xor %ebp, %ebp\n"
        "    mov %rsp, %rdi\n"      /* the kernel left argc, argv, envp on the stack */
        "    and $-16, %rsp\n"
        "    call start_program\n"
        "    hlt\n");
