/* Metal backend, in plain C. No Apple SDK headers and no Objective-C compiler:
   every Metal call is an Objective-C message sent through objc_msgSend, cast to
   the exact signature of the method. The shaders are Metal Shading Language
   source, compiled by the driver at start-up as Metal allows. It renders
   off-screen and reads the frame back.

   Never run: this machine has no Mac. Validation on a Mac means running with
   MTL_DEBUG_LAYER=1 MTL_SHADER_VALIDATION=1, which stop the program on any error;
   the layer reports nothing back to the program, so stop() cannot count. */

#include "engine.h"

typedef void *id;
typedef void *SEL;
typedef struct { double red, green, blue, alpha; } ClearColor;
typedef struct { u64 x, y, z, width, height, depth; } Region;

extern id objc_getClass(const char *name);
extern SEL sel_registerName(const char *name);
extern void objc_msgSend(void);
extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);
extern id MTLCreateSystemDefaultDevice(void);

/* SEND(result, parameter types...)(receiver, "selector:", arguments...) */
#define SEND(result, ...) ((result (*)(id, SEL, ##__VA_ARGS__))objc_msgSend)
#define S(name) sel_registerName(name)
#define CLASS(name) objc_getClass(name)

enum { PIXEL_BGRA8 = 80, PIXEL_DEPTH32 = 252, VERTEX_FLOAT3 = 30, VERTEX_UINT2 = 37 };

#define TEXT(...) #__VA_ARGS__
#define EXPAND(...) TEXT(__VA_ARGS__)

/* The same arithmetic as the software rasterizer's shade() and the other backends' shaders. */
static const char *const shader_source =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct In { float3 position [[attribute(0)]]; float3 surface [[attribute(1)]]; uint2 kind_color [[attribute(2)]]; };\n"
    "struct Out { float4 position [[position]]; float4 surface; uint2 kind_color [[flat]]; };\n"
    "vertex Out vertex_main(In in [[stage_in]], constant float4x4 &transform [[buffer(1)]]) {\n"
    "    Out out;\n"
    "    out.position = transform * float4(in.position, 1.0);\n"
    "    out.surface = float4(in.surface, out.position.w);\n"   /* w carries view depth for fog */
    "    out.kind_color = in.kind_color;\n"
    "    return out;\n"
    "}\n"
    "static float3 rgb(uint c) { return float3((c >> 16) & 255u, (c >> 8) & 255u, c & 255u); }\n"
    "fragment float4 fragment_main(Out in [[stage_in]], device const uint *texels [[buffer(0)]]) {\n"
    "    float fog = clamp((in.surface.w - " EXPAND(FOG_START) ") * (1.0 / (" EXPAND(FOG_END) " - " EXPAND(FOG_START) ")), 0.0, 1.0);\n"
    "    int2 t = int2(in.surface.xy * float(" EXPAND(TEXTURE_SIZE) ")) & (" EXPAND(TEXTURE_SIZE) " - 1);\n"
    "    uint index = (in.kind_color.x & 3u) * uint(" EXPAND(TEXTURE_TEXELS) ") + uint(t.y * " EXPAND(TEXTURE_SIZE) " + t.x);\n"
    "    float3 lit = floor(clamp(rgb(texels[index]) * ((1.0 - fog) * in.surface.z) + float3(" EXPAND(HORIZON_RGB) ") * fog, 0.0, 255.0));\n"
    "    return float4((in.kind_color.x == " EXPAND(KIND_SOLID) "u ? rgb(in.kind_color.y) : lit) * (1.0 / 255.0), 1.0);\n"
    "}\n";

static struct { id device, queue, pipeline, depth_state, color, depth, vertices, texels; } mtl;

static id string(const char *text) { return SEND(id, const char *)(CLASS("NSString"), S("stringWithUTF8String:"), text); }

static void fail_with(const char *what, id error) {
    if (error) {
        print(SEND(const char *)(SEND(id)(error, S("localizedDescription")), S("UTF8String")));
        print("\n");
    }
    fail(what);
}

static id create_object(const char *class_name) {
    return SEND(id)(SEND(id)(CLASS(class_name), S("alloc")), S("init"));
}

static id texture(u32 format, u64 usage, u64 storage) {
    id description = SEND(id, u64, u64, u64, i32)(CLASS("MTLTextureDescriptor"),
                          S("texture2DDescriptorWithPixelFormat:width:height:mipmapped:"), format, RENDER_W, RENDER_H, 0);
    SEND(void, u64)(description, S("setUsage:"), usage);
    SEND(void, u64)(description, S("setStorageMode:"), storage);
    return SEND(id, id)(mtl.device, S("newTextureWithDescriptor:"), description);
}

static void set_attribute(id descriptor, u64 index, u64 format, u64 offset) {
    id attribute = SEND(id, u64)(SEND(id)(descriptor, S("attributes")), S("objectAtIndexedSubscript:"), index);
    SEND(void, u64)(attribute, S("setFormat:"), format);
    SEND(void, u64)(attribute, S("setOffset:"), offset);
    SEND(void, u64)(attribute, S("setBufferIndex:"), 0);
}

static void create_pipeline(void) {
    id error = 0;
    id library = SEND(id, id, id, id *)(mtl.device, S("newLibraryWithSource:options:error:"), string(shader_source), 0, &error);
    if (!library) fail_with("Metal shaders did not compile", error);

    id description = create_object("MTLRenderPipelineDescriptor");
    SEND(void, id)(description, S("setVertexFunction:"), SEND(id, id)(library, S("newFunctionWithName:"), string("vertex_main")));
    SEND(void, id)(description, S("setFragmentFunction:"), SEND(id, id)(library, S("newFunctionWithName:"), string("fragment_main")));
    id attachment = SEND(id, u64)(SEND(id)(description, S("colorAttachments")), S("objectAtIndexedSubscript:"), 0);
    SEND(void, u64)(attachment, S("setPixelFormat:"), PIXEL_BGRA8);
    SEND(void, u64)(description, S("setDepthAttachmentPixelFormat:"), PIXEL_DEPTH32);

    id vertex_descriptor = SEND(id)(CLASS("MTLVertexDescriptor"), S("vertexDescriptor"));
    set_attribute(vertex_descriptor, 0, VERTEX_FLOAT3, 0);    /* x, y, z */
    set_attribute(vertex_descriptor, 1, VERTEX_FLOAT3, 12);   /* u, v, light */
    set_attribute(vertex_descriptor, 2, VERTEX_UINT2, 24);    /* kind, colour */
    id layout = SEND(id, u64)(SEND(id)(vertex_descriptor, S("layouts")), S("objectAtIndexedSubscript:"), 0);
    SEND(void, u64)(layout, S("setStride:"), sizeof(Vertex));
    SEND(void, id)(description, S("setVertexDescriptor:"), vertex_descriptor);

    mtl.pipeline = SEND(id, id, id *)(mtl.device, S("newRenderPipelineStateWithDescriptor:error:"), description, &error);
    if (!mtl.pipeline) fail_with("Metal pipeline could not be created", error);

    id depth = create_object("MTLDepthStencilDescriptor");
    SEND(void, u64)(depth, S("setDepthCompareFunction:"), 4 /* less or equal */);
    SEND(void, i32)(depth, S("setDepthWriteEnabled:"), 1);
    mtl.depth_state = SEND(id, id)(mtl.device, S("newDepthStencilStateWithDescriptor:"), depth);
}

static int metal_start(int validate) {
    (void)validate;   /* validation is switched on from outside, with environment variables */
    void *pool = objc_autoreleasePoolPush();
    mtl.device = MTLCreateSystemDefaultDevice();
    if (!mtl.device) {
        print("Metal: no device available\n");
        objc_autoreleasePoolPop(pool);
        return 0;
    }
    print("Metal device: ");
    print(SEND(const char *)(SEND(id)(mtl.device, S("name")), S("UTF8String")));
    print("\n");
    mtl.queue = SEND(id)(mtl.device, S("newCommandQueue"));
    create_pipeline();
    mtl.color = texture(PIXEL_BGRA8, 4 /* render target */, 0 /* shared, so the CPU can read it */);
    mtl.depth = texture(PIXEL_DEPTH32, 4, 2 /* private */);
    mtl.texels = SEND(id, const void *, u64, u64)(mtl.device, S("newBufferWithBytes:length:options:"), textures, sizeof textures, 0);
    mtl.vertices = SEND(id, u64, u64)(mtl.device, S("newBufferWithLength:options:"), sizeof(Vertex) * MAX_VERTICES, 0);
    objc_autoreleasePoolPop(pool);
    return 1;
}

static void metal_draw(const Frame *frame, u32 *pixels) {
    void *pool = objc_autoreleasePoolPush();
    u32 total = frame->sky_count + frame->world_count + frame->hud_count;
    memcpy(SEND(void *)(mtl.vertices, S("contents")), frame->vertex, total * sizeof(Vertex));
    float world[16], screen[16];
    frame_matrices(frame, CLIP_DIRECT3D, world, screen);   /* Metal's clip space matches Direct3D's */

    id pass = SEND(id)(CLASS("MTLRenderPassDescriptor"), S("renderPassDescriptor"));
    id color = SEND(id, u64)(SEND(id)(pass, S("colorAttachments")), S("objectAtIndexedSubscript:"), 0);
    SEND(void, id)(color, S("setTexture:"), mtl.color);
    SEND(void, u64)(color, S("setLoadAction:"), 2 /* clear */);
    SEND(void, u64)(color, S("setStoreAction:"), 1 /* store */);
    SEND(void, ClearColor)(color, S("setClearColor:"), (ClearColor){ 0, 0, 0, 1 });
    id depth = SEND(id)(pass, S("depthAttachment"));
    SEND(void, id)(depth, S("setTexture:"), mtl.depth);
    SEND(void, u64)(depth, S("setLoadAction:"), 2);
    SEND(void, u64)(depth, S("setStoreAction:"), 0 /* don't care */);
    SEND(void, double)(depth, S("setClearDepth:"), 1.0);

    id commands = SEND(id)(mtl.queue, S("commandBuffer"));
    id encoder = SEND(id, id)(commands, S("renderCommandEncoderWithDescriptor:"), pass);
    SEND(void, id)(encoder, S("setRenderPipelineState:"), mtl.pipeline);
    SEND(void, id)(encoder, S("setDepthStencilState:"), mtl.depth_state);
    SEND(void, u64)(encoder, S("setFrontFacingWinding:"), 1 /* counter-clockwise */);
    SEND(void, u64)(encoder, S("setCullMode:"), 2 /* back */);
    SEND(void, id, u64, u64)(encoder, S("setVertexBuffer:offset:atIndex:"), mtl.vertices, 0, 0);
    SEND(void, id, u64, u64)(encoder, S("setFragmentBuffer:offset:atIndex:"), mtl.texels, 0, 0);
    const float *matrix[3] = { screen, world, screen };
    u32 counts[3] = { frame->sky_count, frame->world_count, frame->hud_count }, first = 0;
    for (int run = 0; run < 3; run++) {   /* sky, world, HUD */
        SEND(void, const void *, u64, u64)(encoder, S("setVertexBytes:length:atIndex:"), matrix[run], 64, 1);
        if (counts[run]) SEND(void, u64, u64, u64)(encoder, S("drawPrimitives:vertexStart:vertexCount:"), 3 /* triangles */, first, counts[run]);
        first += counts[run];
    }
    SEND(void)(encoder, S("endEncoding"));
    SEND(void)(commands, S("commit"));
    SEND(void)(commands, S("waitUntilCompleted"));

    static u32 readback[RENDER_W * RENDER_H];
    SEND(void, void *, u64, Region, u64)(mtl.color, S("getBytes:bytesPerRow:fromRegion:mipmapLevel:"), readback, RENDER_W * 4,
                                         (Region){ 0, 0, 0, RENDER_W, RENDER_H, 1 }, 0);
    for (int i = 0; i < RENDER_W * RENDER_H; i++) pixels[i] = readback[i] & 0xFFFFFF;
    objc_autoreleasePoolPop(pool);
}

static u32 metal_stop(void) {
    id objects[] = { mtl.vertices, mtl.texels, mtl.depth, mtl.color, mtl.depth_state, mtl.pipeline, mtl.queue, mtl.device };
    for (u32 i = 0; i < sizeof objects / sizeof objects[0]; i++) SEND(void)(objects[i], S("release"));
    return VALIDATION_UNAVAILABLE;
}

const Backend metal_backend = { "Metal", metal_start, metal_draw, metal_stop };
