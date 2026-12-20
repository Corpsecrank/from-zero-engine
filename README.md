# FZEngine

A game engine and real-time 3D renderer written from zero: no C library, no
graphics library, no window or audio library, no image or font library, no
shader compiler, no SDK headers. It talks straight to the operating system and
the GPU drivers. Every file format it reads, every protocol it speaks and every
shader it runs goes through code in this repository.

It was built in an 8-hour challenge window. `First 8 Hours Overview.md` covers
what was built in that time, what works and what doesn't yet.

**Status: early.** Developed and tested on Linux (x86-64, Wayland, AMD RX 580,
Mesa drivers). The Windows (Direct3D 12) and macOS (Metal) backends compile and
draw a simple test scene, but the full renderer hasn't run on them yet; testing
on real Windows and Apple hardware is next.

## Build and run (Linux)

Needs a C compiler (gcc or clang), a Wayland desktop, and Vulkan or OpenGL 4.6
drivers. The tests also need `clang++`.

    ./build.sh                  # software engine: no outside symbols at all
    ./build.sh gpu              # adds Vulkan and OpenGL, the scene viewer and the demo game
    ./build.sh test             # physics checks; the shader compiler on every stage; MSL through clang
    ./fzengine                  # the small software-rendered game: collect the ten gems
    ./fzengine-gpu --compare    # one frame on every backend, validated and diffed against software

### The scene and models

The demo plays in Crytek Sponza and uses three small models, all from the
Khronos glTF Sample Assets. They aren't included here; fetch them into
`materials/` with:

    git clone --depth 1 --filter=blob:none --sparse https://github.com/KhronosGroup/glTF-Sample-Assets.git khronos
    git -C khronos sparse-checkout set Models/Sponza/glTF Models/BoomBox/glTF Models/WaterBottle/glTF Models/Avocado/glTF
    mkdir -p materials
    cp -r khronos/Models/Sponza/glTF materials/Sponza
    cp -r khronos/Models/BoomBox/glTF "materials/Boom Box"
    cp -r khronos/Models/WaterBottle/glTF "materials/Water Bottle"
    cp -r khronos/Models/Avocado/glTF materials/Avocado

About 77 MB. Sponza is CC-BY 4.0; the other three are CC0.

### The demo

Run it from `materials/`, since it loads its models from there:

    cd materials
    ../fzengine-gpu --scene Sponza/Sponza.gltf                      # OpenGL, 1080p fullscreen
    ../fzengine-gpu --scene Sponza/Sponza.gltf --backend vulkan     # the same renderer on Vulkan
    ../fzengine-gpu --scene Sponza/Sponza.gltf --screenshot         # fixed views as PNGs, with GPU time per pass

| Keys | |
|---|---|
| WASD, Q / E | move, down / up; Shift faster |
| Drag with the mouse | look |
| Arrow keys | move the sun |
| 1 - 8, or Tab for a menu | switch shadows, ambient occlusion, bounce light, bloom, anti-aliasing, fog, reflections, depth of field and motion blur |
| F, G, H | throw a ball, a crate, an avocado |
| F1 | hide the controls |
| F12 | screenshot |
| Esc | quit |

A boom box on the floor plays a tune it synthesises itself; you hear it from
where it sits.

## Writing a game

A game is one C file that includes `game.h` and supplies two functions:

    #include "game.h"

    void game_start(void) { /* load models, images and sounds; place things */ }
    void game_update(float dt) { /* read input, move things, draw the 2D layer */ }

`demo.c` is the example: it uses nothing but `game.h`. What a game can call:

| | |
|---|---|
| Input | keys held and just pressed; mouse movement, position and buttons |
| Camera and sun | place them and read them back |
| Objects | load glTF models, place copies in the world, move them, or throw them into the physics |
| Physics | balls and crates that tumble, collide with the scene and each other, and float |
| Sound | WAV files or sound made in code, positioned in the world: quieter with distance, panned as the camera turns |
| 2D | text, rounded rectangles, images (PNG, JPEG), clickable buttons, drawn over the frame |
| Effects | switch each part of the renderer on or off |

To make your own game, replace `demo.c` in the `gpu` line of `build.sh`.

## The renderer

Each frame, all built from published work (cited in `viewer.glsl`):

| Effect | Method |
|---|---|
| Materials | metal/roughness PBR, GGX, Smith, Schlick (Karis, "Real Shading in Unreal Engine 4", 2013) |
| Normal maps | tangent frames from screen derivatives (Schüler 2013) |
| Sun shadows | 4096 shadow map, soft with distance from the caster (Fernando, PCSS, 2005) |
| Sky | physically based atmosphere, Rayleigh, Mie and ozone (Nishita 1993, Bruneton 2008, Hillaire 2020) |
| Reflections | screen-space ray march (McGuire and Mara 2014), rays through our own BVH where the screen can't see, light probes for rough surfaces, pre-filtered sky beyond |
| Local lights | a lantern and four fire bowls, each with a soft, flickering cube shadow map |
| Bounce light | 2,940 light probes updated by rays traced on the GPU through our BVH (Majercik et al., DDGI, 2019) |
| Ambient occlusion | Scalable Ambient Obscurance (McGuire 2012) with multi-bounce (Jimenez 2016) |
| Volumetric fog | ray-marched through the shadow map, height falloff, fires glowing in the haze (Hillaire 2015) |
| Anti-aliasing | temporal, jittered, variance clipping (Karis 2014); also upscales from 75% resolution |
| Lens | depth of field and motion blur (Jimenez 2014) |
| Bloom | 13-tap down, tent up (Jimenez 2014) |
| Water | a fountain with GPU droplets, a simulated wave equation over the pool, splashes, foam and bubbles |
| Exposure, tone | metered auto exposure; ACES filmic (Hill's fit) |

About 10-17 ms of GPU work a frame at 1080p on an RX 580, with zero messages
from the OpenGL debug context and the Vulkan validation layer.

## Our own shader compiler

A preprocessor, lexer and type-checking parser (`shader.c`) turn `viewer.glsl`
into a typed tree. Three back ends write it out again:

- `glsl.c`: GLSL, which the renderer runs on pixel for pixel
- `spirv.c`: SPIR-V 1.3, which the whole renderer runs on under Vulkan
- `msl.c`: Metal Shading Language. It passes clang against a stand-in for
  Metal's library (`metal_check.h`), but hasn't met Apple's compiler yet

On Vulkan, `vkgl.c` implements the slice of OpenGL the renderer uses, so one
renderer runs on both APIs.

    ./fzengine-gpu --check-shaders                                      # every stage as our SPIR-V, under the validation layer
    ./fzengine-gpu --scene materials/Sponza/Sponza.gltf --own-shaders   # OpenGL on GLSL regenerated by our compiler

## Proof it uses no libraries

    nm fzengine | grep ' U '                   # nothing at all
    nm -D --undefined-only fzengine-gpu        # only driver entry points: vkGetInstanceProcAddr and egl* calls

## Where each backend stands

| Backend | Built here | Runs | Validation |
|---|---|---|---|
| Software | yes | yes | it is the reference |
| OpenGL | yes | full renderer, RX 580 | GL debug context: 0 messages |
| Vulkan | yes | full renderer, RX 580 | Khronos validation layer: 0 messages |
| DX12 | `./build.sh windows` (needs `lld`) | test scene, under Wine | needs real Windows |
| Metal | `./build.sh macos` compiles only | needs a Mac | needs a Mac |

## Files

- `engine.c`: portable core, the software rasterizer, the PNG writer, the gem game, backend comparison
- `linux.c`: raw system calls, a Wayland client and a PulseAudio client written against their wire protocols
- `windows.c`, `macos.c`: the same platform layer over kernel32 and libSystem
- `vulkan.c`, `opengl.c`, `d3d12.c`, `metal.c`: the backends for the test scene
- `viewer.c`, `viewer.glsl`: the renderer and all its shaders; `vkgl.c` runs it on Vulkan
- `game.h`: everything a game sees; `demo.c`: the demo game
- `audio.c`: the sound mixer and WAV reader
- `loaders.c`: JSON, glTF, PNG and JPEG readers; `bvh.c`: the ray-tracing BVH builder
- `physics.c`: balls and crates against the scene's triangles; `physics_test.c`: its checks
- `shader.h`, `shader.c`, `glsl.c`, `spirv.c`, `msl.c`: the shader compiler; `shader_test.c`: its checks
- `font_bake.py`, `font.sdf`: the text font, baked once from Noto Sans into a signed distance field

## Licenses

FZEngine is under the MIT license (`LICENSE`). The font in `font.sdf` is made
from Noto Sans, under the SIL Open Font License 1.1 (`Noto Sans License.txt`).
The test assets aren't part of this repository; each comes with its own license.
