/* Front-end check, run with ./build.sh test: every stage of viewer.glsl must compile through our
   own GLSL front end. The C library supplies file reading and printf here only. */
#include "shader.h"
int printf(const char *, ...);
void *calloc(unsigned long count, unsigned long size);
typedef struct FILE FILE;
FILE *fopen(const char *path, const char *mode);
unsigned long fread(void *data, unsigned long size, unsigned long count, FILE *file);
unsigned long fwrite(const void *data, unsigned long size, unsigned long count, FILE *file);
int fclose(FILE *file);

void *allocate_memory(u64 size) { return calloc(1, size); }
u64 text_length(const char *text) { u64 n = 0; while (text[n]) n++; return n; }
int text_equal(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
char *append_text(char *out, const char *text) { while (*text) *out++ = *text++; return out; }
char *append_number(char *out, u64 value) {
    char digits[20];
    int n = 0;
    do digits[n++] = (char)('0' + value % 10), value /= 10; while (value);
    while (n) *out++ = digits[--n];
    return out;
}

static int ends_with(const char *name, u32 length, const char *suffix) {
    u32 n = (u32)text_length(suffix);
    if (length < n) return 0;
    for (u32 i = 0; i < n; i++) if (name[length - n + i] != suffix[i]) return 0;
    return 1;
}

/* Each of these must be refused, with the reason given. */
static u32 refusals(void) {
    static const struct { const char *source, *reason; } BAD[] = {
        { "void main() { float x = vec2(1.0); }", "cannot become" },
        { "const float A = 1.0; void main() { A = 2.0; }", "may write" },
        { "void main() { vec3 v = vec3(1.0, 2.0); }", "exactly as many" },
        { "void main() { float x = unknown(1.0); }", "unknown function" },
        { "void main() { vec2 v = vec2(1.0); float x = v.z; }", "not a swizzle" },
        { "void main() { int i = 1; if (i) { } }", "must be a bool" },
        { "void main() { float x = max(vec2(1.0), vec3(1.0)); }", "no version" },
        { "void main() { mat3 m; vec4 v = m * vec4(1.0); }", "shapes" },
        { "void main() { break; }", "belong in loops" },
        { "float f() { } void main() { f(); return 1.0; }", "void function" },
        { "void main() { vec4 v = vec4(1.0); v.xx = vec2(2.0); }", "may write" },
        { "#ifdef OTHER\nvoid main() {}\n#endif\n", "no main" },
    };
    u32 wrong = 0;
    for (u32 i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        char error[256];
        const Shader *s = shader_compile(BAD[i].source, "TEST_FRAGMENT", STAGE_FRAGMENT, error, sizeof error);
        const char *found = 0;
        for (const char *at = error; *at && !found; at++) {
            u32 k = 0;
            while (BAD[i].reason[k] && at[k] == BAD[i].reason[k]) k++;
            if (!BAD[i].reason[k]) found = at;
        }
        if (s || !found) {
            printf("refusal %u FAIL  %s: %s\n", i, BAD[i].source, s ? "accepted" : error);
            wrong++;
        }
    }
    printf("%u of %u bad shaders refused for the right reason\n", (u32)(sizeof BAD / sizeof BAD[0]) - wrong, (u32)(sizeof BAD / sizeof BAD[0]));
    return wrong;
}

int main(void) {
    static char source[1 << 20];
    FILE *file = fopen("src/renderer/viewer.glsl", "rb");
    if (!file) return printf("viewer.glsl not found: run from the engine's folder\n"), 1;
    source[fread(source, 1, sizeof source - 1, file)] = 0;
    /* every name in the file ending _VERTEX, _FRAGMENT or _COMPUTE is a stage */
    static char names[64][48];
    u32 count = 0, failed = 0;
    for (const char *at = source; *at;) {
        int letter = (*at >= 'A' && *at <= 'Z') || *at == '_';
        if (!letter || (at > source && ((at[-1] >= 'a' && at[-1] <= 'z') || (at[-1] >= '0' && at[-1] <= '9')))) { at++; continue; }
        const char *start = at;
        while ((*at >= 'A' && *at <= 'Z') || *at == '_' || (*at >= '0' && *at <= '9')) at++;
        if ((*at >= 'a' && *at <= 'z')) continue;
        u32 length = (u32)(at - start);
        if (length >= 48 || !(ends_with(start, length, "_VERTEX") || ends_with(start, length, "_FRAGMENT") || ends_with(start, length, "_COMPUTE"))) continue;
        char name[48];
        for (u32 i = 0; i < length; i++) name[i] = start[i];
        name[length] = 0;
        u32 seen = 0;
        while (seen < count && !text_equal(names[seen], name)) seen++;
        if (seen == count && count < 64) append_text(names[count++], name)[0] = 0;
    }
    for (u32 i = 0; i < count; i++) {
        u32 length = (u32)text_length(names[i]);
        ShaderStage stage = ends_with(names[i], length, "_VERTEX") ? STAGE_VERTEX : ends_with(names[i], length, "_FRAGMENT") ? STAGE_FRAGMENT : STAGE_COMPUTE;
        char error[256];
        const Shader *shader = shader_compile(source, names[i], stage, error, sizeof error);
        if (!shader) {
            printf("%-28s FAIL  %s\n", names[i], error);
            failed++;
            continue;
        }
        u32 functions = 0, globals = 0;
        for (u32 f = 0; f < shader->function_count; f++) functions += shader->functions[f]->used;
        for (u32 g = 0; g < shader->global_count; g++) globals += shader->globals[g]->used;
        static char msl[1 << 20];
        u64 length_msl = shader_msl(shader, msl, sizeof msl, error, sizeof error);
        if (!length_msl) {
            printf("%-28s FAIL  MSL: %s\n", names[i], error);
            failed++;
            continue;
        }
        char path[96];
        *append_text(append_text(append_text(path, "build/msl/"), names[i]), ".metal") = 0;
        FILE *metal = fopen(path, "wb");
        if (!metal) return printf("cannot write %s\n", path), 1;
        fwrite(msl, 1, length_msl, metal);
        fclose(metal);
        printf("%-28s PASS  %u functions, %u globals reached\n", names[i], functions, globals);
    }
    printf("%u of %u stages compiled\n", count - failed, count);
    return (failed + refusals()) != 0;
}
