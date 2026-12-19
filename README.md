# Scratch Engine

A real-time 3D game renderer written from nothing: no C library, no graphics
library, no window library, no shader compiler, no SDK headers. The game
describes each frame once as a list of vertices, and five backends draw it:
software, Vulkan, OpenGL, DX12 and Metal.

## Build and run (Linux)

    ./build.sh                  # software engine: zero outside symbols
    ./build.sh gpu              # adds Vulkan and OpenGL
    ./scratch-engine            # play in a window (software)
    ./scratch-engine-gpu --backend vulkan     # or opengl, software
    ./scratch-engine-gpu --compare            # same frame on every backend, validated and diffed

WASD move, Shift run, Space jump, drag with the left mouse button (or arrow keys)
to look, F12 screenshot, Esc quit. Collect the ten gems.

`--compare` renders a fixed view with the software renderer as the reference,
then on each GPU backend with its validation layer on, and writes
`Screenshot <Backend>.png` and `Difference <Backend>.png` (differing pixels in red).
A backend passes with zero validation messages and 99% of pixels within 2 colour
levels of the reference.

## Scene viewer: Unreal 4-class rendering (OpenGL)

    ./build.sh gpu
    ./scratch-engine-gpu --scene materials/Sponza/Sponza.gltf               # live, 1600x900
    ./scratch-engine-gpu --scene materials/Sponza/Sponza.gltf --screenshot  # seven 1080p views and comparisons

The test scene is the Khronos glTF Sample Assets version of Crytek Sponza
(CC-BY), downloaded into `materials/` and not committed. Everything that reads
it is written here: JSON, glTF, PNG (with its own inflate) and baseline JPEG.

WASD move, Q/E down/up, Shift faster, drag to look, arrow keys move the sun,
1-7 switch shadows, ambient occlusion, bounce light, bloom, anti-aliasing,
fog and reflections to see what each adds, F12 screenshot.

Each frame, all built from published work (cited in `viewer.glsl`):

| Effect | Method |
|---|---|
| Materials | metal/roughness PBR, GGX, Smith, Schlick (Karis, "Real Shading in Unreal Engine 4", 2013) |
| Normal maps | tangent frames from screen derivatives (Schüler 2013) |
| Sun shadows | 4096 shadow map, soft with distance from the caster (Fernando, PCSS, 2005), re-drawn only when the sun moves |
| Sky | physically based atmosphere, Rayleigh, Mie and ozone (Nishita 1993, Bruneton 2008, Hillaire 2020) |
| Reflections | screen-space ray march on smooth surfaces (McGuire and Mara 2014), the light probes for rough ones, pre-filtered sky beyond (split-sum) |
| Bounce light | 2,940 light probes updated by rays traced on the GPU through our own BVH (Majercik et al., DDGI, 2019) |
| Ambient occlusion | Scalable Ambient Obscurance (McGuire 2012) with multi-bounce (Jimenez 2016) |
| Volumetric fog | ray-marched through the shadow map, height falloff (Hillaire 2015) |
| Anti-aliasing | temporal, jittered, variance clipping, sample reconstruction (Karis 2014) |
| Bloom | 13-tap down, tent up (Jimenez 2014) |
| Water | a stone fountain the viewer adds to the courtyard: 3,000 GPU droplets on ballistic paths, rings where they land, ripples from summed travelling waves, mirrored by the reflections above |
| Exposure, tone | metered auto exposure; ACES filmic (Hill's fit) |

About 10 ms a frame at 1080p on an RX 580, zero OpenGL debug messages.
Not done yet: the scene viewer runs on OpenGL only; Vulkan, DX12 and Metal
need a shader compiler of our own first. No local lights, no skinned or moving meshes.

## Proof it uses no libraries

    nm scratch-engine | grep ' U '                 # nothing at all
    nm -D --undefined-only scratch-engine-gpu      # only the driver entry points:
                                                   # vkGetInstanceProcAddr and 8 egl* calls

## Where each backend stands

| Backend  | Built here | Run here | Validation |
|----------|------------|----------|------------|
| Software | yes | yes | not applicable (it is the reference) |
| Vulkan   | yes | yes, RX 580 | Khronos validation layer: 0 messages |
| OpenGL   | yes | yes, RX 580 | GL debug context: 0 messages |
| DX12     | `./build.sh windows` (needs `lld`) | under Wine: image matches (99.67%) | D3D12 debug layer exists only on Windows: unvalidated |
| Metal    | compiles only (`./build.sh macos`) | needs a Mac | run with `MTL_DEBUG_LAYER=1 MTL_SHADER_VALIDATION=1` |

## Files

- `engine.c` portable core: scene, frame building, software rasterizer, PNG
  writer (CRC32, Adler-32, deflate blocks by hand), game, backend comparison
- `linux.c` raw system calls and a Wayland client written against the wire protocol
- `windows.c`, `macos.c` the same platform layer over kernel32 and libSystem
- `vulkan.c` Vulkan with hand-declared API types and SPIR-V emitted word by word
- `opengl.c` OpenGL 4.3 through a headless EGL context, GLSL compiled by the driver
- `d3d12.c` D3D12 through COM vtables, DXBC shaders assembled token by token,
  container checksum (MD5 variant) by hand
- `metal.c` Metal through `objc_msgSend` in plain C, MSL compiled by the driver
- `gl.h` OpenGL declarations shared by `opengl.c` and the scene viewer
- `loaders.c` JSON, glTF, PNG and JPEG readers; `bvh.c` the ray-tracing BVH builder
- `viewer.c`, `viewer.glsl` the scene viewer and all its shaders

GPU backends render off-screen and read the frame back, so every backend
presents through the same hand-written window code.
