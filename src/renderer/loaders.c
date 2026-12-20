/* File loaders for the scene viewer, all written here: a JSON parser, glTF 2.0
   (.gltf with separate .bin and image files), PNG with its own inflate, and
   baseline JPEG. Files are untrusted input: every offset and size read from
   one is checked before use. */

#include "scene.h"

/* ======================================================================
   JSON
   ====================================================================== */

enum { JSON_NULL, JSON_FALSE, JSON_TRUE, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT };

typedef struct JsonValue JsonValue;
struct JsonValue {
    u32 type, count;                     /* count: members of an array or object */
    const char *key, *text;              /* key inside an object; string contents (escapes left as written) */
    u32 key_length, text_length;
    double number;
    JsonValue *first, *next;
};

static struct { const char *at, *end; JsonValue *pool; u32 used, capacity; } json;

static void __attribute__((noreturn)) json_fail(void) { fail("glTF: the JSON is malformed"); }

static void skip_space(void) {
    while (json.at < json.end && (*json.at == ' ' || *json.at == '\n' || *json.at == '\r' || *json.at == '\t')) json.at++;
    if (json.at >= json.end) json_fail();
}

static const char *parse_string(u32 *length) {   /* json.at is on the opening quote */
    const char *start = ++json.at;
    while (json.at < json.end && *json.at != '"') json.at += *json.at == '\\' ? 2 : 1;
    if (json.at >= json.end) json_fail();
    *length = (u32)(json.at++ - start);
    return start;
}

static int is_digit(char c) { return c >= '0' && c <= '9'; }

static double parse_number(void) {
    const char *start = json.at;
    double sign = 1, value = 0, scale = 1;
    int exponent = 0, exponent_negative = 0;
    if (*json.at == '-') sign = -1, json.at++;
    while (json.at < json.end && is_digit(*json.at)) value = value * 10 + (*json.at++ - '0');
    if (json.at < json.end && *json.at == '.')
        for (json.at++; json.at < json.end && is_digit(*json.at);) value += (*json.at++ - '0') * (scale /= 10);
    if (json.at < json.end && (*json.at == 'e' || *json.at == 'E')) {
        json.at++;
        if (json.at < json.end && (*json.at == '+' || *json.at == '-')) exponent_negative = *json.at++ == '-';
        while (json.at < json.end && is_digit(*json.at) && exponent < 400) exponent = exponent * 10 + (*json.at++ - '0');
    }
    if (json.at == start || (json.at == start + 1 && sign < 0)) json_fail();
    while (exponent-- > 0) value = exponent_negative ? value / 10 : value * 10;
    return sign * value;
}

static int literal(const char *word) {
    u64 length = text_length(word);
    if ((u64)(json.end - json.at) < length) return 0;
    for (u64 i = 0; i < length; i++)
        if (json.at[i] != word[i]) return 0;
    json.at += length;
    return 1;
}

static JsonValue *parse_value(int depth) {
    skip_space();
    if (json.used == json.capacity || depth > 64) json_fail();
    JsonValue *value = &json.pool[json.used++];
    char c = *json.at;
    if (c == '{' || c == '[') {
        char close = c == '{' ? '}' : ']';
        value->type = c == '{' ? JSON_OBJECT : JSON_ARRAY;
        JsonValue **link = &value->first;
        json.at++;
        for (skip_space(); *json.at != close;) {
            const char *key = 0;
            u32 key_length = 0;
            if (c == '{') {
                if (*json.at != '"') json_fail();
                key = parse_string(&key_length);
                skip_space();
                if (*json.at++ != ':') json_fail();
            }
            JsonValue *member = parse_value(depth + 1);
            member->key = key;
            member->key_length = key_length;
            *link = member;
            link = &member->next;
            value->count++;
            skip_space();
            if (*json.at == ',') json.at++, skip_space();
            else if (*json.at != close) json_fail();
        }
        json.at++;
    } else if (c == '"') {
        value->type = JSON_STRING;
        value->text = parse_string(&value->text_length);
    } else if (literal("true")) {
        value->type = JSON_TRUE;
    } else if (literal("false")) {
        value->type = JSON_FALSE;
    } else if (literal("null")) {
        value->type = JSON_NULL;
    } else {
        value->type = JSON_NUMBER;
        value->number = parse_number();
    }
    return value;
}

static int same_text(const char *text, u32 length, const char *word) {
    for (u32 i = 0; i < length; i++)
        if (text[i] != word[i]) return 0;
    return word[length] == 0;
}

/* Lookups return 0 for anything missing, so optional glTF fields read naturally. */
static JsonValue *member(const JsonValue *object, const char *key) {
    if (!object || object->type != JSON_OBJECT) return 0;
    for (JsonValue *m = object->first; m; m = m->next)
        if (same_text(m->key, m->key_length, key)) return m;
    return 0;
}

static JsonValue *element(const JsonValue *array, u32 index) {
    if (!array || array->type != JSON_ARRAY) return 0;
    JsonValue *e = array->first;
    while (e && index--) e = e->next;
    return e;
}

static double number_or(const JsonValue *value, double fallback) {
    return value && value->type == JSON_NUMBER ? value->number : fallback;
}

static u32 index_of(const JsonValue *value, const char *what) {   /* a required, non-negative whole number */
    if (!value || value->type != JSON_NUMBER || value->number < 0 || value->number >= 4294967295.0) {
        print("glTF: missing or invalid ");
        print(what);
        fail("");
    }
    return (u32)value->number;
}

/* ======================================================================
   PNG: inflate (RFC 1951) and scanline filters
   ====================================================================== */

typedef struct { u16 count[16], symbol[288]; } Huffman;

typedef struct {
    const u8 *in, *in_end;
    u32 bits, bit_count;
    u8 *out, *out_start, *out_end;
} Inflate;

static void __attribute__((noreturn)) inflate_fail(void) { fail("PNG: the compressed data is corrupt"); }

static u32 get_bits(Inflate *z, u32 count) {
    while (z->bit_count < count) {
        if (z->in >= z->in_end) inflate_fail();
        z->bits |= (u32)*z->in++ << z->bit_count;
        z->bit_count += 8;
    }
    u32 value = z->bits & ((1u << count) - 1);
    z->bits >>= count;
    z->bit_count -= count;
    return value;
}

/* Canonical Huffman codes: codes of each length are consecutive, shorter codes first. */
static void build_huffman(Huffman *h, const u8 *lengths, u32 count) {
    u16 offset[16];
    memset(h->count, 0, sizeof h->count);
    for (u32 i = 0; i < count; i++) h->count[lengths[i]]++;
    h->count[0] = 0;
    offset[1] = 0;
    for (int length = 1; length < 15; length++) offset[length + 1] = offset[length] + h->count[length];
    for (u32 i = 0; i < count; i++)
        if (lengths[i]) h->symbol[offset[lengths[i]]++] = (u16)i;
}

static u32 decode_symbol(Inflate *z, const Huffman *h) {
    i32 code = 0, first = 0, index = 0;
    for (int length = 1; length < 16; length++) {
        code |= (i32)get_bits(z, 1);
        i32 count = h->count[length];
        if (code - first < count) return h->symbol[index + code - first];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    inflate_fail();
}

static const u16 LENGTH_BASE[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
                                     67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const u8 LENGTH_EXTRA[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const u16 DISTANCE_BASE[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                       1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const u8 DISTANCE_EXTRA[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
                                       9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static void inflate_block(Inflate *z, const Huffman *literals, const Huffman *distances) {
    for (;;) {
        u32 symbol = decode_symbol(z, literals);
        if (symbol < 256) {
            if (z->out >= z->out_end) inflate_fail();
            *z->out++ = (u8)symbol;
        } else if (symbol == 256) {
            return;
        } else {
            symbol -= 257;
            if (symbol >= 29) inflate_fail();
            u32 length = LENGTH_BASE[symbol] + get_bits(z, LENGTH_EXTRA[symbol]);
            u32 code = decode_symbol(z, distances);
            if (code >= 30) inflate_fail();
            u32 distance = DISTANCE_BASE[code] + get_bits(z, DISTANCE_EXTRA[code]);
            if (distance > (u64)(z->out - z->out_start) || length > (u64)(z->out_end - z->out)) inflate_fail();
            for (u32 i = 0; i < length; i++, z->out++) *z->out = z->out[-(i64)distance];
        }
    }
}

static void read_dynamic_tables(Inflate *z, Huffman *literals, Huffman *distances) {
    static const u8 ORDER[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    u32 literal_count = get_bits(z, 5) + 257, distance_count = get_bits(z, 5) + 1, length_count = get_bits(z, 4) + 4;
    u8 lengths[320] = { 0 };
    for (u32 i = 0; i < length_count; i++) lengths[ORDER[i]] = (u8)get_bits(z, 3);
    Huffman code_lengths;
    build_huffman(&code_lengths, lengths, 19);
    memset(lengths, 0, sizeof lengths);
    for (u32 i = 0; i < literal_count + distance_count;) {
        u32 symbol = decode_symbol(z, &code_lengths), repeat, value = 0;
        if (symbol < 16) {
            lengths[i++] = (u8)symbol;
            continue;
        }
        if (symbol == 16) {
            if (i == 0) inflate_fail();
            value = lengths[i - 1];
            repeat = 3 + get_bits(z, 2);
        } else {
            repeat = symbol == 17 ? 3 + get_bits(z, 3) : 11 + get_bits(z, 7);
        }
        if (i + repeat > literal_count + distance_count) inflate_fail();
        while (repeat--) lengths[i++] = (u8)value;
    }
    build_huffman(literals, lengths, literal_count);
    build_huffman(distances, lengths + literal_count, distance_count);
}

static void inflate(Inflate *z) {
    u32 last;
    do {
        last = get_bits(z, 1);
        u32 type = get_bits(z, 2);
        if (type == 0) {   /* stored: byte aligned, length and its complement */
            z->bits = z->bit_count = 0;
            if (z->in_end - z->in < 4) inflate_fail();
            u32 length = z->in[0] | (u32)z->in[1] << 8;
            z->in += 4;
            if (length > (u64)(z->in_end - z->in) || length > (u64)(z->out_end - z->out)) inflate_fail();
            memcpy(z->out, z->in, length);
            z->in += length;
            z->out += length;
        } else if (type == 1) {
            u8 lengths[320];
            for (int i = 0; i < 288; i++) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            for (int i = 0; i < 30; i++) lengths[288 + i] = 5;
            Huffman literals, distances;
            build_huffman(&literals, lengths, 288);
            build_huffman(&distances, lengths + 288, 30);
            inflate_block(z, &literals, &distances);
        } else if (type == 2) {
            Huffman literals, distances;
            read_dynamic_tables(z, &literals, &distances);
            inflate_block(z, &literals, &distances);
        } else {
            inflate_fail();
        }
    } while (!last);
}

static u32 big_endian(const u8 *bytes) { return (u32)bytes[0] << 24 | (u32)bytes[1] << 16 | (u32)bytes[2] << 8 | bytes[3]; }

static u8 paeth(u8 left, u8 up, u8 corner) {
    i32 estimate = left + up - corner;
    i32 to_left = estimate > left ? estimate - left : left - estimate;
    i32 to_up = estimate > up ? estimate - up : up - estimate;
    i32 to_corner = estimate > corner ? estimate - corner : corner - estimate;
    return to_left <= to_up && to_left <= to_corner ? left : to_up <= to_corner ? up : corner;
}

/* 8-bit grey, grey+alpha, RGB and RGBA, not interlaced: what glTF assets use. */
int decode_png(const u8 *file, u64 size, Image *image) {
    if (size < 8 + 25 || big_endian(file) != 0x89504E47u) return 0;
    u32 width = big_endian(file + 16), height = big_endian(file + 20), depth = file[24], color = file[25];
    static const u8 CHANNELS[7] = { 1, 0, 3, 0, 2, 0, 4 };
    if (depth != 8 || color > 6 || !CHANNELS[color] || file[28] || width - 1 >= 16384 || height - 1 >= 16384)
        fail("PNG: only 8-bit, non-interlaced grey, RGB or RGBA images are supported");
    u32 channels = CHANNELS[color], row_bytes = width * channels;

    u64 compressed_size = 0;   /* the image data may be split across several IDAT chunks */
    for (u64 at = 8; at + 12 <= size; at += 12 + big_endian(file + at))
        if (big_endian(file + at + 4) == 0x49444154u) compressed_size += big_endian(file + at);
    u8 *compressed = allocate_memory(compressed_size + 1);
    u64 filled = 0;
    for (u64 at = 8; at + 12 <= size; at += 12 + big_endian(file + at)) {
        u32 length = big_endian(file + at);
        if (length > size - at - 12) fail("PNG: a chunk runs past the end of the file");
        if (big_endian(file + at + 4) == 0x49444154u) memcpy(compressed + filled, file + at + 8, length), filled += length;
    }
    if (filled < 2 || (compressed[0] & 15) != 8) fail("PNG: the image data is not zlib deflate");

    u64 raw_size = (u64)height * (row_bytes + 1);
    u8 *raw = allocate_memory(raw_size);
    Inflate z = { compressed + 2, compressed + filled, 0, 0, raw, raw, raw + raw_size };
    inflate(&z);
    if (z.out != z.out_end) fail("PNG: the image data is shorter than the image");

    image->width = width;
    image->height = height;
    image->pixels = allocate_memory((u64)width * height * 4);
    u8 *previous = 0;
    for (u32 y = 0; y < height; y++) {
        u8 *row = raw + (u64)y * (row_bytes + 1), filter = *row++;
        for (u32 x = 0; x < row_bytes; x++) {
            u8 left = x >= channels ? row[x - channels] : 0, up = previous ? previous[x] : 0;
            u8 corner = previous && x >= channels ? previous[x - channels] : 0;
            row[x] += filter == 1 ? left : filter == 2 ? up : filter == 3 ? (u8)((left + up) >> 1)
                    : filter == 4 ? paeth(left, up, corner) : 0;
        }
        for (u32 x = 0; x < width; x++) {
            const u8 *in = row + x * channels;
            u8 *out = image->pixels + ((u64)y * width + x) * 4;
            out[0] = in[0];
            out[1] = channels >= 3 ? in[1] : in[0];
            out[2] = channels >= 3 ? in[2] : in[0];
            out[3] = channels == 4 ? in[3] : channels == 2 ? in[1] : 255;
        }
        previous = row;
    }
    release_memory(raw, raw_size);
    release_memory(compressed, compressed_size + 1);
    return 1;
}

/* ======================================================================
   JPEG: baseline (sequential Huffman) only
   ====================================================================== */

static const u8 ZIGZAG[64 + 16] = {   /* the extra entries absorb run lengths that overshoot in corrupt files */
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55,
    62, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63 };

#define FAST_BITS 9

typedef struct {
    u16 fast[1 << FAST_BITS];   /* next 9 bits -> (length << 8 | symbol), 0 when the code is longer */
    i32 max_code[18];           /* largest code of each length, -1 when none */
    i32 offset[17];             /* symbol index minus code, per length */
    u8 symbols[256];
} JpegHuffman;

typedef struct {
    u32 id, h, v, quant, dc_table, ac_table;
    i32 predictor;
    u32 stride, rows;   /* plane size in pixels: whole blocks */
    u8 *plane;
} Component;

static struct {
    const u8 *at, *end;
    u32 bits, bit_count;
    u16 quant[4][64];
    JpegHuffman dc[4], ac[4];
    Component component[3];
    u32 component_count, width, height, h_max, v_max, restart_interval;
    float idct[8][8];   /* idct[x][u] = C(u)/2 * cos((2x+1) u pi / 16) */
} jpeg;

static void __attribute__((noreturn)) jpeg_fail(void) { fail("JPEG: the file is corrupt"); }

static void build_jpeg_huffman(JpegHuffman *h, const u8 *counts, const u8 *symbols, u32 total) {
    memset(h, 0, sizeof *h);
    memcpy(h->symbols, symbols, total);
    i32 code = 0, index = 0;
    for (int length = 1; length <= 16; length++) {
        h->offset[length] = index - code;
        for (u32 i = 0; i < counts[length - 1]; i++, code++, index++)
            if (length <= FAST_BITS)
                for (i32 fill = code << (FAST_BITS - length); fill < (code + 1) << (FAST_BITS - length); fill++)
                    h->fast[fill] = (u16)(length << 8 | h->symbols[index]);
        h->max_code[length] = counts[length - 1] ? code - 1 : -1;
        code <<= 1;
    }
    h->max_code[17] = 0x7FFFFFFF;
}

/* Entropy-coded bytes: 0xFF is followed by a stuffed 0x00; any other 0xFF xx is a marker, which ends the data. */
static void fill_bits(void) {
    while (jpeg.bit_count <= 24) {
        u32 byte = 0;
        if (jpeg.at < jpeg.end && *jpeg.at != 0xFF) byte = *jpeg.at++;
        else if (jpeg.at + 1 < jpeg.end && jpeg.at[1] == 0) byte = 0xFF, jpeg.at += 2;
        jpeg.bits |= byte << (24 - jpeg.bit_count);
        jpeg.bit_count += 8;
    }
}

static u32 jpeg_bits(u32 count) {
    if (!count) return 0;
    fill_bits();
    u32 value = jpeg.bits >> (32 - count);
    jpeg.bits <<= count;
    jpeg.bit_count -= count;
    return value;
}

static u32 jpeg_symbol(const JpegHuffman *h) {
    fill_bits();
    u32 fast = h->fast[jpeg.bits >> (32 - FAST_BITS)];
    if (fast) {
        jpeg.bits <<= fast >> 8;
        jpeg.bit_count -= fast >> 8;
        return fast & 255;
    }
    int length = FAST_BITS + 1;
    while ((i32)(jpeg.bits >> (32 - length)) > h->max_code[length]) length++;
    if (length > 16) jpeg_fail();
    i32 index = (i32)(jpeg.bits >> (32 - length)) + h->offset[length];
    jpeg.bits <<= length;
    jpeg.bit_count -= (u32)length;
    if (index < 0 || index > 255) jpeg_fail();
    return h->symbols[index];
}

static i32 extend(u32 value, u32 bits) {   /* JPEG's signed magnitude coding */
    return bits && value < 1u << (bits - 1) ? (i32)value - (i32)(1u << bits) + 1 : (i32)value;
}

static u8 clamp_byte(float value) {
    i32 rounded = (i32)(value + 128.5f);
    return (u8)(rounded < 0 ? 0 : rounded > 255 ? 255 : rounded);
}

static void decode_block(Component *c, u8 *out) {
    float coefficient[64] = { 0 }, rows[64];
    const u16 *quant = jpeg.quant[c->quant];
    u32 size = jpeg_symbol(&jpeg.dc[c->dc_table]);
    if (size > 16) jpeg_fail();
    c->predictor += extend(jpeg_bits(size), size);
    coefficient[0] = (float)(c->predictor * quant[0]);
    for (u32 k = 1; k < 64;) {
        u32 run_size = jpeg_symbol(&jpeg.ac[c->ac_table]), run = run_size >> 4;
        size = run_size & 15;
        if (!size) {
            if (run != 15) break;   /* end of block */
            k += 16;
            continue;
        }
        k += run;
        if (k > 63) jpeg_fail();
        coefficient[ZIGZAG[k]] = (float)(extend(jpeg_bits(size), size) * quant[k]);
        k++;
    }
    for (int y = 0; y < 8; y++)   /* rows then columns: the 2-D inverse DCT is separable */
        for (int x = 0; x < 8; x++) {
            float sum = 0;
            for (int u = 0; u < 8; u++) sum += jpeg.idct[x][u] * coefficient[y * 8 + u];
            rows[y * 8 + x] = sum;
        }
    for (int x = 0; x < 8; x++)
        for (int y = 0; y < 8; y++) {
            float sum = 0;
            for (int v = 0; v < 8; v++) sum += jpeg.idct[y][v] * rows[v * 8 + x];
            out[y * c->stride + x] = clamp_byte(sum);
        }
}

static void restart(void) {   /* skip to just past the RSTn marker and start fresh */
    jpeg.bits = jpeg.bit_count = 0;
    while (jpeg.at + 1 < jpeg.end && !(jpeg.at[0] == 0xFF && jpeg.at[1] >= 0xD0 && jpeg.at[1] <= 0xD7)) jpeg.at++;
    jpeg.at += 2;
    for (u32 i = 0; i < jpeg.component_count; i++) jpeg.component[i].predictor = 0;
}

static void decode_scan(void) {
    int single = jpeg.component_count == 1;   /* one component is never interleaved: blocks cover just the image */
    u32 mcu_w = single ? 8 : 8 * jpeg.h_max, mcu_h = single ? 8 : 8 * jpeg.v_max;
    u32 mcus_x = (jpeg.width + mcu_w - 1) / mcu_w, mcus_y = (jpeg.height + mcu_h - 1) / mcu_h, done = 0;
    for (u32 my = 0; my < mcus_y; my++)
        for (u32 mx = 0; mx < mcus_x; mx++) {
            if (jpeg.restart_interval && done && done % jpeg.restart_interval == 0) restart();
            done++;
            for (u32 i = 0; i < jpeg.component_count; i++) {
                Component *c = &jpeg.component[i];
                u32 h = single ? 1 : c->h, v = single ? 1 : c->v;
                for (u32 by = 0; by < v; by++)
                    for (u32 bx = 0; bx < h; bx++)
                        decode_block(c, c->plane + ((my * v + by) * 8) * c->stride + (mx * h + bx) * 8);
            }
        }
}

static float cos_pi(float turns) {   /* cos(turns * pi), by Taylor series after range reduction */
    float x = turns - 2.0f * (float)(i32)(turns * 0.5f);   /* 0 <= x < 2 for the non-negative inputs used here */
    float sign = 1;
    if (x > 1) x = 2 - x;            /* cos is symmetric about pi */
    if (x > 0.5f) x = 1 - x, sign = -1;
    x *= 3.14159265f;
    float x2 = x * x;
    return sign * (1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90)))));
}

int decode_jpeg(const u8 *file, u64 size, Image *image) {
    if (size < 4 || file[0] != 0xFF || file[1] != 0xD8) return 0;
    for (int x = 0; x < 8; x++)
        for (int u = 0; u < 8; u++) jpeg.idct[x][u] = (u ? 0.5f : 0.35355339f) * cos_pi((float)((2 * x + 1) * u) / 16.0f);
    jpeg.restart_interval = jpeg.component_count = 0;
    const u8 *at = file + 2, *end = file + size;
    for (;;) {
        while (at < end && *at == 0xFF) at++;   /* markers may be padded with extra 0xFF bytes */
        if (at + 3 > end) jpeg_fail();
        u32 marker = *at, length = (u32)at[1] << 8 | at[2];
        const u8 *data = at + 3;
        if (length < 2 || length - 2 > (u64)(end - data)) jpeg_fail();
        at = data + length - 2;
        if (marker == 0xD9) jpeg_fail();   /* end of image before any scan */
        if (marker == 0xDB) {   /* quantization tables */
            for (const u8 *q = data; q < at;) {
                u32 precision = *q >> 4, table = *q++ & 3, bytes = precision ? 128 : 64;
                if (bytes > (u64)(at - q)) jpeg_fail();
                for (int k = 0; k < 64; k++) jpeg.quant[table][k] = precision ? (u16)(q[2 * k] << 8 | q[2 * k + 1]) : q[k];
                q += bytes;
            }
        } else if (marker == 0xC4) {   /* Huffman tables */
            for (const u8 *t = data; t < at;) {
                if (at - t < 17) jpeg_fail();
                u32 kind = *t >> 4, table = *t & 3, total = 0;
                for (int i = 1; i <= 16; i++) total += t[i];
                if (total > 256 || total > (u64)(at - t - 17)) jpeg_fail();
                build_jpeg_huffman(kind ? &jpeg.ac[table] : &jpeg.dc[table], t + 1, t + 17, total);
                t += 17 + total;
            }
        } else if (marker == 0xC0 || marker == 0xC1) {   /* baseline or extended sequential frame */
            if (length < 8) jpeg_fail();
            jpeg.height = (u32)data[1] << 8 | data[2];
            jpeg.width = (u32)data[3] << 8 | data[4];
            jpeg.component_count = data[5];
            if (data[0] != 8 || (jpeg.component_count != 1 && jpeg.component_count != 3) || length < 8 + 3 * jpeg.component_count
                || jpeg.width - 1 >= 16384 || jpeg.height - 1 >= 16384)
                fail("JPEG: only 8-bit greyscale or colour images are supported");
            jpeg.h_max = jpeg.v_max = 1;
            for (u32 i = 0; i < jpeg.component_count; i++) {
                Component *c = &jpeg.component[i];
                c->id = data[6 + 3 * i];
                c->h = data[7 + 3 * i] >> 4;
                c->v = data[7 + 3 * i] & 15;
                c->quant = data[8 + 3 * i] & 3;
                if (c->h - 1 > 3 || c->v - 1 > 3) jpeg_fail();
                if (c->h > jpeg.h_max) jpeg.h_max = c->h;
                if (c->v > jpeg.v_max) jpeg.v_max = c->v;
            }
        } else if (marker >= 0xC2 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
            fail("JPEG: progressive and other non-baseline JPEGs are not supported");
        } else if (marker == 0xDD) {
            jpeg.restart_interval = (u32)data[0] << 8 | data[1];
        } else if (marker == 0xDA) {   /* start of scan: the image data follows this header */
            if (!jpeg.component_count || data[0] != jpeg.component_count) fail("JPEG: multi-scan files are not supported");
            for (u32 i = 0; i < jpeg.component_count; i++) {
                Component *c = &jpeg.component[i];
                if (data[1 + 2 * i] != c->id) jpeg_fail();
                c->dc_table = data[2 + 2 * i] >> 4 & 3;
                c->ac_table = data[2 + 2 * i] & 3;
                c->predictor = 0;
                u32 mcus_x = (jpeg.width + 8 * jpeg.h_max - 1) / (8 * jpeg.h_max);
                u32 mcus_y = (jpeg.height + 8 * jpeg.v_max - 1) / (8 * jpeg.v_max);
                c->stride = mcus_x * c->h * 8;
                c->rows = mcus_y * c->v * 8;
                c->plane = allocate_memory((u64)c->stride * c->rows);
            }
            jpeg.at = at;
            jpeg.end = end;
            jpeg.bits = jpeg.bit_count = 0;
            decode_scan();
            break;
        }
    }

    image->width = jpeg.width;
    image->height = jpeg.height;
    image->pixels = allocate_memory((u64)jpeg.width * jpeg.height * 4);
    for (u32 y = 0; y < jpeg.height; y++)
        for (u32 x = 0; x < jpeg.width; x++) {
            u8 *out = image->pixels + ((u64)y * jpeg.width + x) * 4;
            float sample[3];
            for (u32 i = 0; i < jpeg.component_count; i++) {   /* subsampled planes are stretched by repetition */
                Component *c = &jpeg.component[i];
                sample[i] = c->plane[(y * c->v / jpeg.v_max) * c->stride + x * c->h / jpeg.h_max];
            }
            if (jpeg.component_count == 1) {
                out[0] = out[1] = out[2] = (u8)sample[0];
            } else {   /* YCbCr to RGB, as JFIF defines it */
                float cb = sample[1] - 128, cr = sample[2] - 128;
                out[0] = clamp_byte(sample[0] - 128 + 1.402f * cr);
                out[1] = clamp_byte(sample[0] - 128 - 0.344136f * cb - 0.714136f * cr);
                out[2] = clamp_byte(sample[0] - 128 + 1.772f * cb);
            }
            out[3] = 255;
        }
    for (u32 i = 0; i < jpeg.component_count; i++)
        release_memory(jpeg.component[i].plane, (u64)jpeg.component[i].stride * jpeg.component[i].rows);
    return 1;
}

/* ======================================================================
   glTF 2.0
   ====================================================================== */

typedef struct { const u8 *bytes; u64 size; } Buffer;

typedef struct {
    const u8 *data;
    u32 count, component_type, components, stride;
} Accessor;

static struct {
    const JsonValue *root;
    Buffer buffers[16];
    u32 buffer_count;
    Scene *scene;
    int counting;   /* the node tree is walked twice: once to size the arrays, once to fill them */
} gltf;

static Accessor read_accessor(u32 index) {
    const JsonValue *a = element(member(gltf.root, "accessors"), index);
    if (!a) fail("glTF: an accessor index is out of range");
    const JsonValue *view = element(member(gltf.root, "bufferViews"), index_of(member(a, "bufferView"), "accessor bufferView"));
    u32 buffer = index_of(member(view, "buffer"), "bufferView buffer");
    if (buffer >= gltf.buffer_count) fail("glTF: a buffer index is out of range");

    Accessor result = { 0 };
    result.count = index_of(member(a, "count"), "accessor count");
    result.component_type = index_of(member(a, "componentType"), "accessor componentType");
    const JsonValue *type = member(a, "type");
    static const char *const TYPES[] = { "SCALAR", "VEC2", "VEC3", "VEC4" };
    for (u32 i = 0; i < 4; i++)
        if (type && type->type == JSON_STRING && same_text(type->text, type->text_length, TYPES[i])) result.components = i + 1;
    u32 component_size = result.component_type <= 5121 ? 1 : result.component_type <= 5123 ? 2 : 4;
    u32 element_size = component_size * result.components;
    result.stride = (u32)number_or(member(view, "byteStride"), element_size);
    u64 offset = (u64)number_or(member(view, "byteOffset"), 0) + (u64)number_or(member(a, "byteOffset"), 0);
    u64 view_length = index_of(member(view, "byteLength"), "bufferView byteLength");
    u64 needed = result.count ? (u64)(result.count - 1) * result.stride + element_size : 0;
    if (!result.components || result.stride < element_size || (u64)number_or(member(a, "byteOffset"), 0) + needed > view_length
        || offset + needed > gltf.buffers[buffer].size)
        fail("glTF: an accessor reaches outside its buffer");
    result.data = gltf.buffers[buffer].bytes + offset;
    return result;
}

static void read_float(const Accessor *a, u32 index, float *out, u32 components) {
    if (a->component_type != 5126) fail("glTF: only float vertex attributes are supported");
    memcpy(out, a->data + (u64)index * a->stride, components * 4);
}

static u32 read_index(const Accessor *a, u32 index) {
    const u8 *p = a->data + (u64)index * a->stride;
    if (a->component_type == 5121) return p[0];
    if (a->component_type == 5123) return p[0] | (u32)p[1] << 8;
    if (a->component_type == 5125) return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
    fail("glTF: indices must be unsigned bytes, shorts or ints");
}

static void multiply(float out[16], const float a[16], const float b[16]) {   /* column-major */
    float result[16];
    for (int column = 0; column < 4; column++)
        for (int row = 0; row < 4; row++) {
            float sum = 0;
            for (int k = 0; k < 4; k++) sum += a[k * 4 + row] * b[column * 4 + k];
            result[column * 4 + row] = sum;
        }
    memcpy(out, result, sizeof result);
}

static void node_matrix(const JsonValue *node, float out[16]) {
    const JsonValue *matrix = member(node, "matrix");
    if (matrix) {
        for (u32 i = 0; i < 16; i++) out[i] = (float)number_or(element(matrix, i), i % 5 == 0);
        return;
    }
    float t[3], q[4], s[3];
    for (u32 i = 0; i < 3; i++) t[i] = (float)number_or(element(member(node, "translation"), i), 0);
    for (u32 i = 0; i < 4; i++) q[i] = (float)number_or(element(member(node, "rotation"), i), i == 3);
    for (u32 i = 0; i < 3; i++) s[i] = (float)number_or(element(member(node, "scale"), i), 1);
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float r[16] = { 1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0,
                    2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0,
                    2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0,
                    t[0], t[1], t[2], 1 };
    for (int column = 0; column < 3; column++)
        for (int row = 0; row < 3; row++) r[column * 4 + row] *= s[column];
    memcpy(out, r, sizeof r);
}

static float vector_length(const float v[3]) {
    float squared = v[0] * v[0] + v[1] * v[1] + v[2] * v[2], root = squared > 1 ? squared : 1;
    for (int i = 0; i < 20; i++) root = 0.5f * (root + squared / root);   /* Newton's method */
    return root;
}

static void add_mesh(u32 mesh_index, const float world[16]) {
    const JsonValue *mesh = element(member(gltf.root, "meshes"), mesh_index);
    if (!mesh) fail("glTF: a mesh index is out of range");
    Scene *scene = gltf.scene;
    for (const JsonValue *p = member(mesh, "primitives") ? member(mesh, "primitives")->first : 0; p; p = p->next) {
        if ((u32)number_or(member(p, "mode"), 4) != 4) continue;   /* triangles only */
        const JsonValue *attributes = member(p, "attributes");
        Accessor position = read_accessor(index_of(member(attributes, "POSITION"), "POSITION"));
        Accessor normal = read_accessor(index_of(member(attributes, "NORMAL"), "NORMAL"));
        const JsonValue *uv_index = member(attributes, "TEXCOORD_0");
        Accessor uv = uv_index ? read_accessor(index_of(uv_index, "TEXCOORD_0")) : (Accessor){ 0 };
        const JsonValue *indices_index = member(p, "indices");
        Accessor indices = indices_index ? read_accessor(index_of(indices_index, "indices")) : (Accessor){ 0 };
        u32 index_count = indices_index ? indices.count : position.count;
        if (normal.count != position.count || (uv_index && uv.count != position.count) || index_count % 3)
            fail("glTF: a primitive's attributes do not match");

        if (gltf.counting) {
            scene->vertex_count += position.count;
            scene->index_count += index_count;
            scene->primitive_count++;
            continue;
        }
        u32 base = scene->vertex_count;
        Primitive *primitive = &scene->primitives[scene->primitive_count++];
        primitive->first_index = scene->index_count;
        primitive->index_count = index_count;
        primitive->material = (u32)number_or(member(p, "material"), 0);
        if (primitive->material >= scene->material_count) fail("glTF: a material index is out of range");
        for (int axis = 0; axis < 3; axis++) primitive->bounds_min[axis] = 1e30f, primitive->bounds_max[axis] = -1e30f;

        for (u32 i = 0; i < position.count; i++) {
            SceneVertex *v = &scene->vertices[base + i];
            float p3[3], n3[3];
            read_float(&position, i, p3, 3);
            read_float(&normal, i, n3, 3);
            if (uv_index) read_float(&uv, i, v->uv, 2);
            for (int row = 0; row < 3; row++) {
                v->position[row] = world[row] * p3[0] + world[4 + row] * p3[1] + world[8 + row] * p3[2] + world[12 + row];
                v->normal[row] = world[row] * n3[0] + world[4 + row] * n3[1] + world[8 + row] * n3[2];   /* ponytail: assumes uniform scale */
            }
            float n_length = vector_length(v->normal);
            for (int axis = 0; axis < 3; axis++) {
                v->normal[axis] /= n_length > 0 ? n_length : 1;
                if (v->position[axis] < primitive->bounds_min[axis]) primitive->bounds_min[axis] = v->position[axis];
                if (v->position[axis] > primitive->bounds_max[axis]) primitive->bounds_max[axis] = v->position[axis];
            }
        }
        for (u32 i = 0; i < index_count; i++) {
            u32 index = indices_index ? read_index(&indices, i) : i;
            if (index >= position.count) fail("glTF: an index is out of range");
            scene->indices[scene->index_count++] = base + index;
        }
        scene->vertex_count += position.count;
        for (int axis = 0; axis < 3; axis++) {
            if (primitive->bounds_min[axis] < scene->bounds_min[axis]) scene->bounds_min[axis] = primitive->bounds_min[axis];
            if (primitive->bounds_max[axis] > scene->bounds_max[axis]) scene->bounds_max[axis] = primitive->bounds_max[axis];
        }
    }
}

static void add_node(u32 node_index, const float parent[16], int depth) {
    const JsonValue *node = element(member(gltf.root, "nodes"), node_index);
    if (!node || depth > 64) fail("glTF: a node index is out of range, or the node tree loops");
    float local[16], world[16];
    node_matrix(node, local);
    multiply(world, parent, local);
    if (member(node, "mesh")) add_mesh(index_of(member(node, "mesh"), "node mesh"), world);
    for (const JsonValue *child = member(node, "children") ? member(node, "children")->first : 0; child; child = child->next)
        add_node(index_of(child, "node child"), world, depth + 1);
}

static void walk_scene(void) {
    static const float IDENTITY[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    const JsonValue *scene = element(member(gltf.root, "scenes"), (u32)number_or(member(gltf.root, "scene"), 0));
    for (const JsonValue *n = member(scene, "nodes") ? member(scene, "nodes")->first : 0; n; n = n->next)
        add_node(index_of(n, "scene node"), IDENTITY, 0);
}

/* A file path relative to the .gltf file's folder; the URI is used as written (no %20 decoding). */
static void sibling_path(char *out, u64 capacity, const char *gltf_path, const char *uri, u32 uri_length) {
    u64 folder = 0;
    for (u64 i = 0; gltf_path[i]; i++)
        if (gltf_path[i] == '/') folder = i + 1;
    if (folder + uri_length + 1 > capacity) fail("glTF: a file path is too long");
    for (u32 i = 0; i + 1 < uri_length; i++)
        if (uri[i] == '.' && uri[i + 1] == '.') fail("glTF: file references may not leave the scene's folder");
    memcpy(out, gltf_path, folder);
    memcpy(out + folder, uri, uri_length);
    out[folder + uri_length] = 0;
}

static i32 texture_image(const JsonValue *texture_info, u32 srgb) {
    if (!texture_info) return -1;
    const JsonValue *texture = element(member(gltf.root, "textures"), index_of(member(texture_info, "index"), "texture index"));
    u32 image = index_of(member(texture, "source"), "texture source");
    if (image >= gltf.scene->image_count) fail("glTF: an image index is out of range");
    if (srgb) gltf.scene->images[image].srgb = 1;
    return (i32)image;
}

static void load_material(Material *m, const JsonValue *source) {
    const JsonValue *pbr = member(source, "pbrMetallicRoughness");
    for (u32 i = 0; i < 4; i++) m->base_color_factor[i] = (float)number_or(element(member(pbr, "baseColorFactor"), i), 1);
    m->metallic = (float)number_or(member(pbr, "metallicFactor"), 1);
    m->roughness = (float)number_or(member(pbr, "roughnessFactor"), 1);
    m->base_color = texture_image(member(pbr, "baseColorTexture"), 1);
    m->metallic_roughness = texture_image(member(pbr, "metallicRoughnessTexture"), 0);
    m->normal = texture_image(member(source, "normalTexture"), 0);
    const JsonValue *mode = member(source, "alphaMode");
    m->alpha_mask = mode && mode->type == JSON_STRING && same_text(mode->text, mode->text_length, "MASK");
    m->alpha_cutoff = (float)number_or(member(source, "alphaCutoff"), 0.5);
    m->double_sided = member(source, "doubleSided") && member(source, "doubleSided")->type == JSON_TRUE;
}

void load_gltf(const char *path, Scene *scene) {
    u64 size;
    const char *text = read_file(path, &size);
    if (!text) {
        print(path);
        fail(": could not read the scene file");
    }
    json.at = text;
    json.end = text + size;
    json.capacity = (u32)(size / 2 + 16);   /* every value takes at least two characters */
    json.pool = allocate_memory((u64)json.capacity * sizeof(JsonValue));
    json.used = 0;
    gltf.root = parse_value(0);
    gltf.scene = scene;
    gltf.buffer_count = 0;   /* a second file starts its buffers afresh */
    *scene = (Scene){ 0 };

    char file_path[1024];
    for (const JsonValue *b = member(gltf.root, "buffers") ? member(gltf.root, "buffers")->first : 0; b; b = b->next) {
        const JsonValue *uri = member(b, "uri");
        if (!uri || uri->type != JSON_STRING || gltf.buffer_count == 16) fail("glTF: only up to 16 buffers in separate files are supported");
        sibling_path(file_path, sizeof file_path, path, uri->text, uri->text_length);
        Buffer *buffer = &gltf.buffers[gltf.buffer_count++];
        buffer->bytes = read_file(file_path, &buffer->size);
        if (!buffer->bytes) fail("glTF: a buffer file could not be read");
    }

    const JsonValue *images = member(gltf.root, "images"), *materials = member(gltf.root, "materials");
    scene->image_count = images ? images->count : 0;
    scene->material_count = materials && materials->count ? materials->count : 1;
    scene->images = allocate_memory(scene->image_count * sizeof(Image) + 1);
    scene->materials = allocate_memory(scene->material_count * sizeof(Material));
    scene->materials[0] = (Material){ -1, -1, -1, { 1, 1, 1, 1 }, 0, 1, 0.5f, 0, 0, 0, 0 };   /* used when there are none */
    for (u32 i = 0; materials && i < materials->count; i++) load_material(&scene->materials[i], element(materials, i));

    gltf.counting = 1;
    walk_scene();
    scene->vertices = allocate_memory((u64)scene->vertex_count * sizeof(SceneVertex));
    scene->indices = allocate_memory((u64)scene->index_count * 4);
    scene->primitives = allocate_memory(scene->primitive_count * sizeof(Primitive));
    scene->vertex_count = scene->index_count = scene->primitive_count = 0;
    for (int axis = 0; axis < 3; axis++) scene->bounds_min[axis] = 1e30f, scene->bounds_max[axis] = -1e30f;
    gltf.counting = 0;
    walk_scene();

    for (u32 i = 0; i < scene->image_count; i++) {
        const JsonValue *uri = member(element(images, i), "uri");
        if (!uri || uri->type != JSON_STRING) fail("glTF: only images in separate files are supported");
        sibling_path(file_path, sizeof file_path, path, uri->text, uri->text_length);
        u64 image_size;
        const u8 *bytes = read_file(file_path, &image_size);
        if (!bytes) {
            print(file_path);
            fail(": could not read this image");
        }
        if (!decode_png(bytes, image_size, &scene->images[i]) && !decode_jpeg(bytes, image_size, &scene->images[i])) {
            print(file_path);
            fail(": not a PNG or JPEG image");
        }
        release_memory((void *)bytes, image_size);
    }
    release_memory(json.pool, (u64)json.capacity * sizeof(JsonValue));
}
