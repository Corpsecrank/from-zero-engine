/* Linux platform layer: raw system calls instead of a C library, and a Wayland
   client written against the compositor's wire protocol instead of libwayland. */

#include "engine.h"

/* ======================================================================
   Kernel: system calls
   ====================================================================== */

enum {
    SYS_READ = 0, SYS_WRITE = 1, SYS_CLOSE = 3, SYS_LSEEK = 8, SYS_MUNMAP = 11, SYS_POLL = 7, SYS_MMAP = 9, SYS_SOCKET = 41,
    SYS_CONNECT = 42, SYS_SENDTO = 44, SYS_SENDMSG = 46, SYS_RECVMSG = 47, SYS_FTRUNCATE = 77,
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

void __attribute__((noreturn)) exit_program(int code) {
    SYSCALL(SYS_EXIT_GROUP, code, 0, 0);
    for (;;) {}
}

void write_output(int to_error, const char *text, u64 length) { SYSCALL(SYS_WRITE, to_error ? 2 : 1, text, length); }

static int write_all(int fd, const u8 *bytes, u64 count) {
    while (count) {
        i64 written = SYSCALL(SYS_WRITE, fd, bytes, count);
        if (written <= 0) return 0;
        bytes += written;
        count -= (u64)written;
    }
    return 1;
}

int write_file(const char *path, const u8 *bytes, u64 count) {
    int fd = (int)system_call(SYS_OPENAT, -100 /* current directory */, (i64)path,
                              01 | 0100 | 01000 | 02000000 /* write, create, truncate, cloexec */, 0644, 0, 0);
    if (fd < 0) return 0;
    int written = write_all(fd, bytes, count);
    return SYSCALL(SYS_CLOSE, fd, 0, 0) == 0 && written;
}

void *read_file(const char *path, u64 *size) {   /* mapped read-only; never released */
    int fd = (int)system_call(SYS_OPENAT, -100, (i64)path, 02000000 /* read-only, cloexec */, 0, 0, 0);
    if (fd < 0) return 0;
    i64 length = SYSCALL(SYS_LSEEK, fd, 0, 2 /* SEEK_END */);
    void *bytes = length > 0 ? (void *)system_call(SYS_MMAP, 0, length, 1 /* read */, 2 /* private */, fd, 0) : 0;
    SYSCALL(SYS_CLOSE, fd, 0, 0);
    if (length <= 0 || (u64)bytes > (u64)-4096) return 0;
    *size = (u64)length;
    return bytes;
}

void *allocate_memory(u64 size) {
    void *memory = (void *)system_call(SYS_MMAP, 0, (i64)size, 3, 0x22 /* private, anonymous */, -1, 0);
    if ((u64)memory > (u64)-4096) fail("out of memory");
    return memory;
}

void release_memory(void *memory, u64 size) { SYSCALL(SYS_MUNMAP, memory, size, 0); }

double now_seconds(void) {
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
   Wayland: the compositor's wire protocol, by hand
   Every message is: object id, (size << 16 | opcode), then 32-bit arguments.
   ====================================================================== */

static u32 window_width, window_height;

struct io_vector { void *base; u64 length; };
struct message_header {
    void *name; u32 name_length;
    struct io_vector *io; u64 io_count;
    void *control; u64 control_length;
    i32 flags;
};
struct control_header { u64 length; i32 level, type; };

static struct {
    int socket, configured, sync_done, frame_ready;
    u32 next_id;
    u32 registry, compositor, shm, wm_base, seat, decoration_manager, dmabuf;
    u32 surface, xdg_surface, toplevel, keyboard, pointer;
    u32 sync_callback, frame_callback;
} wl = { .next_id = 2 };   /* id 1 is always the display */

static struct { u32 id; u32 *pixels; int busy; } window_buffer[3];
static int window_buffer_count;

static struct { int dragging; float x, y; } pointer;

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

static u32 bind_global(u32 name, const char *interface, u32 version) {
    u32 id = new_id();
    begin_request(wl.registry, 0);
    put_u32(name);
    put_string(interface);
    put_u32(version);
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
    if (text_equal(interface, "wl_compositor")) wl.compositor = bind_global(args[0], interface, 1);
    else if (text_equal(interface, "wl_shm")) wl.shm = bind_global(args[0], interface, 1);
    else if (text_equal(interface, "xdg_wm_base")) wl.wm_base = bind_global(args[0], interface, 1);
    else if (text_equal(interface, "wl_seat") && !wl.seat) wl.seat = bind_global(args[0], interface, 1);
    else if (text_equal(interface, "zxdg_decoration_manager_v1")) wl.decoration_manager = bind_global(args[0], interface, 1);
    else if (text_equal(interface, "zwp_linux_dmabuf_v1")) wl.dmabuf = bind_global(args[0], interface, 3);   /* 3: create_immed with modifiers */
}

static void handle_key(u32 key, u32 pressed) {
    if (key < sizeof input.down) input.down[key] = (u8)pressed;
    if (pressed && key == KEY_ESC) input.quit_requested = 1;
    if (pressed && key == KEY_F12) input.screenshot_requested = 1;
}

static void handle_pointer(u32 opcode, const u32 *args) {
    if (opcode == 0 || opcode == 2) {   /* enter or motion: positions are 24.8 fixed point */
        float x = (float)(i32)args[opcode == 0 ? 2 : 1] / 256.0f;
        float y = (float)(i32)args[opcode == 0 ? 3 : 2] / 256.0f;
        if (opcode == 2 && pointer.dragging) {
            input.look_x += x - pointer.x;
            input.look_y += y - pointer.y;
        }
        pointer.x = input.pointer_x = x;
        pointer.y = input.pointer_y = y;
    } else if (opcode == 1) {
        pointer.dragging = 0;
        input.buttons[0] = input.buttons[1] = input.buttons[2] = 0;
    } else if (opcode == 3 && args[2] >= 0x110 && args[2] <= 0x112) {   /* BTN_LEFT, BTN_RIGHT, BTN_MIDDLE */
        input.buttons[args[2] - 0x110] = args[3] == 1;
        if (args[2] == 0x110) pointer.dragging = args[3] == 1;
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
        input.quit_requested = 1;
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
        for (int i = 0; i < window_buffer_count; i++)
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
    i64 frame_bytes = (i64)window_width * window_height * 4, pool_bytes = frame_bytes * 2;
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
        put_u32(window_width);
        put_u32(window_height);
        put_u32(window_width * 4);
        put_u32(1);   /* XRGB8888 */
        send_request();
    }
    window_buffer_count = 2;
}

void window_open(const char *title, u32 width, u32 height) {
    window_width = width;
    window_height = height;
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
        put_u32(window_width);
        put_u32(window_height);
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

    wl.frame_ready = 1;
}

void window_fullscreen(void) {
    begin_request(wl.toplevel, 11);   /* set_fullscreen, on whichever screen the desktop picks */
    put_u32(0);
    send_request();
    begin_request(wl.surface, 6);
    send_request();
    roundtrip();
}

static void show_buffer(int which) {
    window_buffer[which].busy = 1;
    begin_request(wl.surface, 1);   /* attach */
    put_u32(window_buffer[which].id);
    put_u32(0);
    put_u32(0);
    send_request();
    begin_request(wl.surface, 2);   /* damage */
    put_u32(0);
    put_u32(0);
    put_u32(window_width);
    put_u32(window_height);
    send_request();
    wl.frame_callback = new_id();
    begin_request(wl.surface, 3);   /* ask to be told when to draw the next frame */
    put_u32(wl.frame_callback);
    send_request();
    begin_request(wl.surface, 6);   /* commit */
    send_request();
    wl.frame_ready = 0;
}

static void present(const u32 *pixels, u32 width, u32 height, int which) {
    u32 *out = window_buffer[which].pixels, scale = window_width / width;
    if (scale == 1) memcpy(out, pixels, (u64)width * height * 4);
    else for (u32 y = 0; y < height; y++) {   /* each rendered pixel becomes a scale x scale block */
        const u32 *source = pixels + y * width;
        u32 *first_row = out + y * scale * window_width;
        for (u32 x = 0; x < window_width; x++) first_row[x] = source[x / scale];
        for (u32 copy = 1; copy < scale; copy++)
            for (u32 x = 0; x < window_width; x++) first_row[copy * window_width + x] = first_row[x];
    }
    show_buffer(which);
}

int window_add_gpu_buffer(const GpuBuffer *buffer) {
    if (!wl.dmabuf || window_buffer_count == 3) return -1;
    u32 params = new_id();
    begin_request(wl.dmabuf, 1);   /* create_params */
    put_u32(params);
    send_request();
    begin_request(params, 1);   /* add plane 0; the fd travels beside the message */
    put_u32(0);
    put_u32(buffer->offset);
    put_u32(buffer->stride);
    put_u32((u32)(buffer->modifier >> 32));
    put_u32((u32)buffer->modifier);
    send_request_with_fd(buffer->fd);
    int index = window_buffer_count++;
    window_buffer[index].id = new_id();
    begin_request(params, 3);   /* create_immed */
    put_u32(window_buffer[index].id);
    put_u32(window_width);
    put_u32(window_height);
    put_u32(buffer->fourcc);
    put_u32(0);
    send_request();
    begin_request(params, 0);   /* destroy */
    send_request();
    return index;
}

void window_present_gpu(int index) { show_buffer(index); }


int window_free_buffer(void) {
    if (!window_buffer_count) return 0;   /* the CPU path makes its buffers on first use */
    for (int i = 0; i < window_buffer_count; i++)
        if (!window_buffer[i].busy) return i;
    return -1;
}

int window_wait(void) {
    for (;;) {
        int can_draw = wl.frame_ready && window_free_buffer() >= 0;
        pump_events(can_draw ? 0 : 1000);   /* drain input without waiting when a frame is due */
        if (input.quit_requested) return 0;
        if (can_draw) return 1;
    }
}

void window_present(const u32 *pixels, u32 width, u32 height) {
    if (!window_buffer_count) create_buffers();
    present(pixels, width, height, window_free_buffer());
}

/* ======================================================================
   Sound: a PulseAudio client over its native protocol, by hand (PipeWire speaks it too)
   Every packet is a 20-byte descriptor (length, channel, offset high and low, flags, all
   big-endian), then either a command as tagged values or, on a stream's channel, the samples.
   ====================================================================== */

enum { PULSE_ERROR = 0, PULSE_REPLY = 2, PULSE_CREATE_PLAYBACK_STREAM = 3, PULSE_AUTH = 8, PULSE_SET_CLIENT_NAME = 9, PULSE_REQUEST = 61,
       PULSE_VERSION = 35, PULSE_COMMANDS = 0xFFFFFFFFu };

static struct {
    int socket;
    u32 channel, wanted, tag;   /* wanted: bytes the server has asked for and not yet had */
    u8 out[2048], in[4096];
    u32 out_size;
} pulse;

static void put_be32(u8 *at, u32 value) { at[0] = (u8)(value >> 24), at[1] = (u8)(value >> 16), at[2] = (u8)(value >> 8), at[3] = (u8)value; }
static u32 get_be32(const u8 *at) { return (u32)at[0] << 24 | (u32)at[1] << 16 | (u32)at[2] << 8 | at[3]; }
static void tag_byte(u8 value) { pulse.out[pulse.out_size++] = value; }
static void tag_u32(u32 value) { tag_byte('L'), put_be32(pulse.out + pulse.out_size, value), pulse.out_size += 4; }
static void tag_bool(int value) { tag_byte(value ? '1' : '0'); }
static void tag_bytes(const void *bytes, u32 count) {
    tag_byte('x'), put_be32(pulse.out + pulse.out_size, count), pulse.out_size += 4;
    memcpy(pulse.out + pulse.out_size, bytes, count), pulse.out_size += count;
}
static void tag_proplist(const char *key, const char *value) {   /* one property, as the commands here need */
    tag_byte('P'), tag_byte('t');
    for (const char *c = key; *c; c++) tag_byte((u8)*c);
    tag_byte(0);
    u32 length = (u32)text_length(value) + 1;
    tag_u32(length), tag_bytes(value, length);
    tag_byte('N');
}

static void pulse_begin(u32 command) {
    pulse.out_size = 20;
    tag_u32(command), tag_u32(pulse.tag++);
}

static int send_all(const u8 *bytes, u64 count) {   /* without SIGPIPE: a sound server that went away must not end the game */
    while (count) {
        i64 sent = system_call(SYS_SENDTO, pulse.socket, (i64)bytes, (i64)count, 0x4000 /* MSG_NOSIGNAL */, 0, 0);
        if (sent <= 0) return 0;
        bytes += sent, count -= (u64)sent;
    }
    return 1;
}

static int pulse_write(u32 channel, const void *payload, u32 size) {
    u8 descriptor[20] = { 0 };
    put_be32(descriptor, size), put_be32(descriptor + 4, channel);
    return send_all(descriptor, 20) && send_all(payload, size);
}

static int pulse_send(void) { return pulse_write(PULSE_COMMANDS, pulse.out + 20, pulse.out_size - 20); }

static int read_all(int fd, u8 *bytes, u64 count) {
    while (count) {
        i64 got = SYSCALL(SYS_READ, fd, bytes, count);
        if (got <= 0) return 0;
        bytes += got, count -= (u64)got;
    }
    return 1;
}

/* Reads one packet; returns its command (requests are counted here), or -1 when the connection
   failed. Samples the server sends back, which a playback stream never gets, are skipped. */
static i64 pulse_receive(void) {
    u8 descriptor[20];
    if (!read_all(pulse.socket, descriptor, 20)) return -1;
    u32 size = get_be32(descriptor), kept = size < sizeof pulse.in ? size : sizeof pulse.in;
    if (!read_all(pulse.socket, pulse.in, kept)) return -1;
    for (u32 skipped = kept; skipped < size; skipped++)
        if (!read_all(pulse.socket, descriptor, 1)) return -1;
    if (get_be32(descriptor + 4) != PULSE_COMMANDS || kept < 10) return 0;
    u32 command = get_be32(pulse.in + 1);
    if (command == PULSE_REQUEST && kept >= 20 && get_be32(pulse.in + 11) == pulse.channel) pulse.wanted += get_be32(pulse.in + 16);
    return command;
}

static int pulse_command(void) {   /* sends the command built and waits for its reply */
    if (!pulse_send()) return 0;
    for (;;) {
        i64 command = pulse_receive();
        if (command < 0 || command == PULSE_ERROR) return 0;
        if (command == PULSE_REPLY) return 1;
    }
}

int sound_device_open(u32 rate) {
    const char *runtime = find_environment("XDG_RUNTIME_DIR"), *home = find_environment("HOME");
    if (!runtime || text_length(runtime) + 14 > 108) return 0;
    struct { u16 family; char path[108]; } address = { 1 /* AF_UNIX */, { 0 } };
    append_text(append_text(address.path, runtime), "/pulse/native");
    pulse.socket = (int)SYSCALL(SYS_SOCKET, 1, 1 | 0x80000 /* SOCK_STREAM | SOCK_CLOEXEC */, 0);
    if (pulse.socket < 0 || SYSCALL(SYS_CONNECT, pulse.socket, &address, sizeof address) < 0) return 0;

    u8 cookie[256] = { 0 };   /* PipeWire takes any; PulseAudio itself wants the user's */
    if (home && text_length(home) < 480) {
        char cookie_path[512];
        u64 cookie_size = 0;
        *append_text(append_text(cookie_path, home), "/.config/pulse/cookie") = 0;
        const u8 *file = read_file(cookie_path, &cookie_size);
        if (file && cookie_size >= 256) memcpy(cookie, file, 256);
    }
    pulse_begin(PULSE_AUTH);
    tag_u32(PULSE_VERSION), tag_bytes(cookie, 256);
    if (!pulse_command()) return 0;
    pulse_begin(PULSE_SET_CLIENT_NAME);
    tag_proplist("application.name", "Scratch Engine");
    if (!pulse_command()) return 0;

    u32 frame_bytes = 8, latency_bytes = rate / 1000 * 80 * frame_bytes;   /* 80 ms: frames at 60 a second keep it fed */
    pulse_begin(PULSE_CREATE_PLAYBACK_STREAM);
    tag_byte('a'), tag_byte(5 /* float32le */), tag_byte(2), put_be32(pulse.out + pulse.out_size, rate), pulse.out_size += 4;
    tag_byte('m'), tag_byte(2), tag_byte(1 /* front left */), tag_byte(2 /* front right */);
    tag_u32(0xFFFFFFFFu), tag_byte('N');   /* the default sink */
    tag_u32(0xFFFFFFFFu), tag_bool(0);      /* maximum length: the server's; not corked */
    tag_u32(latency_bytes), tag_u32(0xFFFFFFFFu), tag_u32(0xFFFFFFFFu), tag_u32(0);   /* target length, prebuffer, minimum request, sync group */
    tag_byte('v'), tag_byte(2);
    for (int i = 0; i < 2; i++) put_be32(pulse.out + pulse.out_size, 0x10000 /* full volume */), pulse.out_size += 4;
    for (int i = 0; i < 7; i++) tag_bool(0);   /* no remap, remix, fixed format, rate or channels, no move, variable rate */
    tag_bool(0), tag_bool(1);                 /* not muted; adjust latency */
    tag_proplist("media.name", "Scratch Engine");
    tag_bool(0), tag_bool(0);                 /* volume set, early requests */
    tag_bool(0), tag_bool(0), tag_bool(0);    /* muted set, don't inhibit suspend, fail on suspend */
    tag_bool(0), tag_bool(0);                 /* relative volume, passthrough */
    tag_byte('B'), tag_byte(0);               /* no formats beyond the sample spec */
    if (!pulse_command()) return 0;
    pulse.channel = get_be32(pulse.in + 11);
    pulse.wanted = get_be32(pulse.in + 21);
    return 1;
}

u32 sound_device_wanted(void) {   /* the server's requests come in as it plays */
    struct { i32 fd; i16 events, revents; } watch = { pulse.socket, 1 /* POLLIN */, 0 };
    while (pulse.socket > 0 && SYSCALL(SYS_POLL, &watch, 1, 0) > 0)
        if (pulse_receive() < 0) pulse.socket = 0;
    return pulse.socket > 0 ? pulse.wanted / 8 : 0;
}

void sound_device_write(const float *frames, u32 count) {
    if (pulse.socket <= 0) return;
    if (!pulse_write(pulse.channel, frames, count * 8)) pulse.socket = 0;
    pulse.wanted -= count * 8 < pulse.wanted ? count * 8 : pulse.wanted;
}

/* ======================================================================
   Entry point: there is no C runtime, so we start at _start ourselves
   ====================================================================== */

__attribute__((used, noreturn)) void start_program(i64 *stack) {
    int argument_count = (int)stack[0];
    char **arguments = (char **)(stack + 1);
    environment = arguments + argument_count + 1;
    exit_program(engine_main(argument_count, arguments));
}

__asm__(".text\n"
        ".global _start\n"
        "_start:\n"
        "    xor %ebp, %ebp\n"
        "    mov %rsp, %rdi\n"      /* the kernel left argc, argv, envp on the stack */
        "    and $-16, %rsp\n"
        "    call start_program\n"
        "    hlt\n");
