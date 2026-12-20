# AGENTS.md: a guide to FZEngine for AI coding agents

This file is for AI coding agents (and humans new to the code). It explains
what FZEngine is, the rules that must never be broken, how every part fits
together, how to verify a change, and the traps that are easy to fall into.

Read [`README.md`](README.md) for what the engine does and
[`CONTRIBUTING.md`](CONTRIBUTING.md) for the contribution rules and code style.
This file goes deeper.

## Contents

1. [The project in one paragraph](#1-the-project-in-one-paragraph)
2. [Hard rules](#2-hard-rules)
3. [Build, run and verify](#3-build-run-and-verify)
4. [Repository map](#4-repository-map)
5. [Architecture](#5-architecture)
6. [The two programs](#6-the-two-programs)
7. [The platform layer](#7-the-platform-layer)
8. [The test-scene backends](#8-the-test-scene-backends)
9. [The scene renderer](#9-the-scene-renderer)
10. [The shader compiler](#10-the-shader-compiler)
11. [OpenGL on Vulkan (`vkgl.c`)](#11-opengl-on-vulkan-vkglc)
12. [The game API](#12-the-game-api)
13. [Physics, audio, loaders, BVH, font](#13-physics-audio-loaders-bvh-font)
14. [Recipes for common tasks](#14-recipes-for-common-tasks)
15. [Pitfalls](#15-pitfalls)
16. [Conventions](#16-conventions)
17. [Known issues and open work](#17-known-issues-and-open-work)

## 1. The project in one paragraph

FZEngine is a game engine and real-time 3D renderer in C, written with **no
outside code at all**: no C library, no graphics, window, audio, image or font
library, no shader compiler and no SDK headers. On Linux it starts at its own
`_start`, makes raw system calls, speaks the Wayland and PulseAudio wire
protocols itself, reads glTF, PNG and JPEG itself, compiles its own GLSL into
GLSL, SPIR-V and MSL, and renders a deferred, physically based scene (Crytek
Sponza in the demo) on OpenGL 4.6 or Vulkan. A game is one C file written
against `game.h`. About 15,000 lines in 30 files, built in an 8-hour window.

## 2. Hard rules

These are the project's identity. A change that breaks one will be rejected,
however good it is otherwise.

1. **No outside code.** Never add a library, SDK header, vendored source,
   generated binding, or code copied or ported from another project. Allowed
   outside symbols are: Linux system calls; `kernel32.dll` on Windows;
   `libSystem` on macOS; GPU driver entry points (`vkGetInstanceProcAddr`,
   `egl*`, the D3D12 exports, `objc_msgSend`). The C library is allowed only in
   `tests/` and `tools/font_bake.py`, and in `ports/doom`, a separate GPL v2 port
   of Doom that is not part of the engine (see below).
2. **`nm` must stay clean.** `nm fzengine | grep ' U '` prints nothing.
   `nm -D --undefined-only fzengine-gpu` lists only `vkGetInstanceProcAddr`
   and the `egl*` functions. Adding a new one needs a stated reason.
3. **No system headers in engine code.** No `#include <...>`. Types come from
   `engine.h`; API types are hand-declared in `vk.h` and `gl.h`.
4. **Zero validation messages.** The OpenGL debug context and the Khronos
   Vulkan validation layer must report 0 messages for every mode.
5. **OpenGL and Vulkan must match.** The same renderer runs on both; `--compare`
   must PASS and Sponza screenshots must look the same on both.
6. **Techniques come from papers, not code.** Cite the paper (authors, year)
   next to the code. No engine's source code was read; keep it that way.
7. **No warnings** under `-Wall -Wextra`.
8. **Don't commit** build outputs, `materials/`, or screenshots outside
   `docs/screenshots/`.

## 3. Build, run and verify

### Requirements

Linux x86-64, a Wayland compositor, gcc or clang, Vulkan or OpenGL 4.6
drivers, `clang++` for the tests, and optionally the Khronos validation layer.
There is no configure step, no Makefile and no package manager: `build.sh` is
the whole build.

### Commands

| Command | Produces | Notes |
|---|---|---|
| `./build.sh` | `fzengine` (~40 KB, static) | `engine.c linux.c` only; no outside symbols |
| `./build.sh gpu` | `fzengine-gpu` (~730 KB) | all Linux sources + `demo.c`, links `libvulkan.so.1` and `libEGL.so.1` by soname |
| `./build.sh test` | `build/physics-test`, `build/shader-test`, `build/msl/*.metal` | runs them; uses the C library and `clang++` |
| `./build.sh windows` | `fzengine-dx12.exe` | cross build with clang + `lld-link` + `llvm-dlltool` |
| `./build.sh macos` | `build/macos/*.o` | compiles only; linking needs a Mac |
| `./build.sh doom` | `fzdoom` | Doom (doomgeneric) on `linux.c`; links the C library; see `ports/doom/README.md` |

Each build takes a few seconds. `build.sh` changes to the repository root
itself, because every path in it is relative to the root, and so are the
`.incbin` paths in `src/renderer/viewer.c` (`src/renderer/viewer.glsl`,
`assets/font.sdf`). The include folders are passed as `-I` flags, so sources
write `#include "engine.h"` without a folder.

### The verification ladder

Run every step that applies to your change, in this order. Expected output is
on the right.

```sh
./build.sh && ./build.sh gpu              # no output from the compiler (no warnings)
./build.sh test                           # all PASS; "39 of 39 stages compiled";
                                          # "12 of 12 bad shaders refused for the right reason";
                                          # "39 stages of MSL checked"
nm fzengine | grep ' U '                  # empty
nm -D --undefined-only fzengine-gpu       # vkGetInstanceProcAddr + 8 egl* functions
./fzengine-gpu --compare --validate       # Vulkan PASS, OpenGL PASS, "validation messages: 0" each
./fzengine-gpu --check-shaders            # "57 stages created as Vulkan shader modules, 0 validation messages"
```

For the renderer, shaders, compiler, `vkgl.c`, loaders, physics or game API,
also render the scene. Sponza must be in `materials/` (see the README), and
**the scene viewer must be started from `materials/`**, because `demo.c`
loads `Boom Box/BoomBox.gltf` and the other models by relative paths:

```sh
cd materials
../fzengine-gpu --scene Sponza/Sponza.gltf --screenshot --validate                  # "0 OpenGL validation messages"
../fzengine-gpu --scene Sponza/Sponza.gltf --screenshot --validate --backend vulkan # "0 Vulkan validation messages"
../fzengine-gpu --scene Sponza/Sponza.gltf --screenshot --own-shaders               # OpenGL on our compiler's GLSL
```

`--screenshot` renders headless (no window) and writes `Scene View 1.png` to
`Scene View 10.png`, plus effect variants and dusk variants, into the current
folder, and prints the GPU time of every pass. Look at the images: compare
them with the same images from before your change. If you can view images,
do; a passing run can still render something wrong.

`--compare` and `--check-shaders` are headless too. Only a run without
`--screenshot`, `--compare` or `--check-shaders` opens a window (fullscreen
for the scene viewer). Don't start the live window on a user's machine unless
they ask.

## 4. Repository map

```
src/core/      engine.c engine.h
src/platform/  linux.c windows.c macos.c
src/backends/  vulkan.c vk.h opengl.c gl.h d3d12.c metal.c
src/renderer/  viewer.c viewer.glsl scene.h vkgl.c bvh.c loaders.c physics.c audio.c
src/shader/    shader.c shader.h glsl.c spirv.c msl.c metal_check.h
src/game/      game.h demo.c
tests/         physics_test.c shader_test.c
assets/        font.sdf avocado-icon.png NotoSans-OFL.txt
tools/         font_bake.py
ports/doom/    Doom port: doomgeneric/ (GPL v2), doomgeneric_fzengine.c, fz_platform.c
docs/          overview, water physics notes, screenshots
```

Line counts are approximate.

### Core and platform (`src/core`, `src/platform`)

| File | Lines | Role |
|---|---:|---|
| `engine.h` | 120 | shared types (`u8`..`u64`), the `Vertex`/`Frame` of the test scene, the `Backend` interface, key codes, `Input`, and every function the platform layer and the core supply to each other |
| `engine.c` | 920 | portable core: `memcpy`/`memset`/`memmove`, text and number helpers, `sine`/`cosine`/`square_root`, the PNG writer, the software rasterizer, the gem game, `--compare`, and `engine_main` (argument parsing) |
| `linux.c` | 680 | raw system calls, the Wayland client (xdg-shell, linux-dmabuf, input), the PulseAudio client, file reading, memory, and `_start` |
| `windows.c` | 90 | the platform layer over `kernel32.dll`; headless only |
| `macos.c` | 50 | the platform layer over `libSystem`; headless only |

### Test-scene backends (`src/backends`; draw `Frame`, used by the gem game and `--compare`)

| File | Lines | Role |
|---|---:|---|
| `vulkan.c`, `vk.h` | 690 | Vulkan, shaders emitted as SPIR-V words by hand; `vk.h` declares the API types by hand (also used by `vkgl.c`) |
| `opengl.c`, `gl.h` | 250 | OpenGL through EGL (surfaceless); `gl.h` declares the GL functions as the `GL_FUNCTIONS` X-macro and the `gl` function table |
| `d3d12.c` | 565 | Direct3D 12 through COM vtables by index; DXBC shaders assembled by hand, with a hand-computed container checksum |
| `metal.c` | 190 | Metal through `objc_msgSend` |

### The scene renderer and game layer (`src/renderer`, `src/game`; GPU build only, Linux only)

| File | Lines | Role |
|---|---:|---|
| `scene.h` | 85 | `Scene`, `Image`, `Material`, `Primitive`, the BVH types, physics bodies, and prototypes for loaders, physics, audio and the viewer |
| `viewer.c` | 1730 | the renderer: resources, passes, the frame loop, screenshots, and the implementation of most of `game.h` (input, camera, sun, objects, bodies, 2D layer, effects) |
| `viewer.glsl` | 1765 | every shader stage, each selected by a `#ifdef NAME_STAGE` block |
| `vkgl.c` | 1000 | the slice of OpenGL that `viewer.c` uses, implemented on Vulkan |
| `game.h` | 85 | the whole game-facing API |
| `demo.c` | 195 | the demo game; uses only `game.h` |
| `audio.c` | 150 | the mixer and WAV reader behind the sound functions in `game.h` |
| `physics.c` | 560 | balls and crates against the scene's BVH and each other, with buoyancy |
| `bvh.c` | 200 | SAH BVH builder over the scene's triangles, for GPU ray tracing and physics |
| `loaders.c` | 900 | JSON, glTF 2.0, PNG (with inflate) and baseline JPEG |

### Shader compiler (`src/shader`)

| File | Lines | Role |
|---|---:|---|
| `shader.h` | 280 | types, symbols, the typed tree, the builtin function table (`BUILTIN_FUNCTIONS` X-macro) and the back-end entry points |
| `shader.c` | 1700 | preprocessor, lexer, type-checking recursive-descent parser, constant folding |
| `glsl.c` | 300 | tree → GLSL 4.60 |
| `spirv.c` | 1180 | tree → SPIR-V 1.3 |
| `msl.c` | 665 | tree → Metal Shading Language 2.1 |
| `metal_check.h` | — | a stand-in for Metal's standard library so `clang++` can check our MSL |

### Tests, tools, data and docs

| Path | Role |
|---|---|
| `tests/physics_test.c` | crate physics checks (uses the C library) |
| `tests/shader_test.c` | compiles every stage of `viewer.glsl` (every name ending `_VERTEX`, `_FRAGMENT` or `_COMPUTE`), checks 12 bad shaders fail for the right reason, writes MSL for the clang check |
| `tools/font_bake.py`, `assets/font.sdf` | the font baker (run once, needs Python; writes `font.sdf` into the current folder, so run it inside `assets/`) and its output, a signed-distance-field atlas of printable ASCII from Noto Sans |
| `assets/avocado-icon.png` | HUD icon; `demo.c` loads it as `../assets/avocado-icon.png` (relative to `materials/`) |
| `assets/NotoSans-OFL.txt` | the font's license |
| `build.sh` | every build and the tests |
| `docs/first-8-hours-overview.md` | what was built, what works, what is missing |
| `docs/water-physics-reference.md` | the published measurements the fountain's water is based on |
| `docs/screenshots/` | README images (`.jpg`, because `.gitignore` ignores `*.png`) |

## 5. Architecture

```
                         ┌──────────────────────── game.h ────────────────────────┐
  demo.c (the game) ───► │ input · camera · sun · objects · bodies · sound · 2D · effects │
                         └────────────┬───────────────────────────────┬───────────┘
                                      │                               │
                              viewer.c (renderer)                 audio.c (mixer)
                              ├─ loaders.c  glTF/PNG/JPEG              │
                              ├─ bvh.c      ray-tracing BVH            │
                              ├─ physics.c  balls, crates              │
                              ├─ viewer.glsl  all shader stages        │
                              │     │                                  │
                              │     └─ shader.c → glsl.c / spirv.c / msl.c
                              │                                        │
                    ┌─────────┴──────────┐                             │
                    │ gl function table  │                             │
                    ├────────────────────┤                             │
               OpenGL driver (EGL)   vkgl.c → Vulkan driver            │
                    └─────────┬──────────┘                             │
                              ▼                                        ▼
                     linux.c: Wayland (dmabuf), input, files, memory, PulseAudio, _start
                              ▼
                         Linux kernel (raw system calls)
```

Key ideas:

- **The platform layer is a contract.** `engine.h` lists what `linux.c`,
  `windows.c` and `macos.c` must supply (output, files, time, window, sound,
  memory) and what `engine.c` supplies back.
- **One renderer, two APIs.** `viewer.c` only ever calls OpenGL, through the
  `gl` table of function pointers declared in `gl.h`. On OpenGL the table is
  filled from `eglGetProcAddress`; on Vulkan, `vkgl_start` fills it with
  `vkgl.c`'s own implementations.
- **One shader source, three outputs.** `viewer.glsl` holds every stage. The
  driver compiles it directly on OpenGL (unless `--own-shaders`); on Vulkan it
  always goes through `shader.c` + `spirv.c`.
- **The game never sees the renderer.** `demo.c` includes only `game.h`.

## 6. The two programs

### `fzengine`: the software engine

`engine.c` + `linux.c`. `engine_main` builds four procedural textures and a
small level, then plays a gem-collecting game. Each frame the game fills a
`Frame` (an array of 32-byte `Vertex` records in three runs: sky, world, HUD)
and hands it to a `Backend`. The software backend rasterizes it on the CPU at
640 × 360 and the window shows it scaled up. Controls: WASD, Shift, Space,
mouse drag or arrows, F12, Esc.

### `fzengine-gpu`: everything

The same, plus the Vulkan and OpenGL test-scene backends (`--backend`,
`--compare`) and, with `--scene`, the scene viewer and the game in `demo.c`.
`engine_main` hands `--scene` straight to `viewer_main` in `viewer.c`.

### Command line

```
fzengine [--backend name | --scene file.gltf [--own-shaders | --backend vulkan] | --check-shaders] [--validate] [--screenshot | --compare]
```

Backend names are matched without regard to case: `software`, `vulkan`,
`opengl`.

## 7. The platform layer

`linux.c` in order:

1. **System calls**: a `SYSCALL` macro over `system_call`, which issues the `syscall` instruction; numbers
   are written out (`SYS_SENDMSG`, `SYS_SOCKET` ...).
2. **Wayland client**: connects to `$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY`, builds
   and parses wire messages by hand (`sendmsg`/`recvmsg` with file descriptors
   in control messages), binds `wl_compositor`, `xdg_wm_base`, `wl_shm`,
   `zwp_linux_dmabuf_v1` and the seat. Object ids are never reused
   (`ponytail:`).
3. **Presenting**: `window_present` copies CPU pixels into shared memory;
   `window_add_gpu_buffer` / `window_present_gpu` show GPU images directly
   through linux-dmabuf. The scene viewer exports its final images
   (`gl_export_texture` / `vkgl_export_texture`) and cycles through them.
4. **Input**: keyboard (evdev codes, see `KEY_*` in `engine.h`), pointer motion
   while dragging, pointer position and buttons, into the global `Input input`.
5. **PulseAudio client**: the native protocol over the Unix socket, enough to
   create one playback stream (PipeWire's pulse server answers it too).
   `sound_device_open`, `sound_device_wanted`, `sound_device_write`.
6. **Files and memory**: `read_file`, `write_file`, `allocate_memory` (mmap,
   zeroed), `release_memory`.
7. **`_start`**: assembly that takes `argc`/`argv` off the stack and calls
   `engine_main`, then `exit_program`.

`windows.c` (entry `start`, via `/entry:start`) and `macos.c` (`main`) supply
only output, files, time and exit; windowed play isn't written for them.

## 8. The test-scene backends

The `Backend` struct in `engine.h`:

```c
typedef struct {
    const char *name;
    int (*start)(int validate);                      /* 0 when this API or GPU is unavailable */
    void (*draw)(const Frame *frame, u32 *pixels);   /* RENDER_W x RENDER_H, 0xRRGGBB */
    u32 (*stop)(void);                               /* validation messages, or VALIDATION_UNAVAILABLE */
} Backend;
```

Every GPU backend renders the `Frame` off-screen and reads it back, so all of
them present through the same Wayland path and can be diffed against the
software reference. `frame_matrices` in `engine.c` builds the clip matrices for
each API's convention (`ClipConvention`). Their shaders are hand-written per
API (SPIR-V words in `vulkan.c`, GLSL text in `opengl.c`, DXBC tokens in
`d3d12.c`, MSL text in `metal.c`), not produced by the shader compiler.

`--compare` renders one frame on every backend in the build and reports
identical pixels, pixels within 2 levels and the largest difference; it writes
`Screenshot <Backend>.png` and `Difference <Backend>.png`.

## 9. The scene renderer

`viewer_main(scene_path, screenshot, validate, own_shaders, vulkan)`:

1. `load_gltf` the scene, `add_pool` (adds the fountain's water and lantern as
   extra materials), set defaults (all effects on, sun position).
2. `read_font`, then **`game_start()`**: the game loads models here, before
   anything goes to the GPU.
3. Start OpenGL 4.6 via EGL or `vkgl_start`, upload the scene, create render
   targets and shader programs, render the local lights' cube shadows, create
   the probes (DDGI), place the sun.
4. Headless (`--screenshot`): drop some balls and crates, then for each of 10
   viewpoints run 60 frames (400 for the first, so probes settle), time the
   last one and save it; then effect variants of view 1 and dusk variants.
5. Live: open a fullscreen window, export the final images as dmabufs, start
   audio, then loop: `window_wait` → `game_update(smoothed dt)` → render →
   `audio_mix` → present.

### Passes in a frame (`render_frame`)

In order, as `--screenshot` prints them:

| Pass | What happens |
|---|---|
| sun, sky and shadow map | sky cube and 4096² sun shadow map, only when the sun moved |
| physics | `simulate_bodies`: balls and crates, fixed 1/240 s steps |
| moving shadows | shadows of bodies and objects |
| probe rays | DDGI: rays traced on the GPU through the BVH, irradiance and distance atlases updated |
| water | wave equation over the pool, droplet impacts |
| g-buffer | scene, bodies and objects into albedo, normal, depth, motion |
| ambient occlusion | SAO with multi-bounce |
| fog | volumetric, half resolution, through the shadow map and the local lights |
| ray-traced reflections | screen-space first, BVH rays where the screen can't see |
| lighting | PBR with sun, local lights, probes, reflections, fog |
| spray and flames | fountain droplets and fire cards |
| depth of field | before anti-aliasing, at render resolution |
| anti-aliasing | TAA with variance clipping; upscales from 75 % (`RENDER_SCALE`) to 1920 × 1080 |
| motion blur, bloom, exposure | then the final tone mapping (ACES) |
| 2D layer | `SCREEN_VERTEX`/`SCREEN_FRAGMENT`: text, rectangles, sprites, buttons |

Each effect in the table under `effects_set` (`SHADOWS`, `AMBIENT_OCCLUSION`,
`INDIRECT`, `BLOOM`, `ANTI_ALIASING`, `FOG`, `REFLECTIONS`, `LENS`) is one bit
in `v.features`.

### Shader stages

`viewer.glsl` is one file. Each stage is a `#ifdef NAME_STAGE` block; shared
code sits under `#if defined(A) || defined(B)`. `viewer.c` makes programs by
naming stages:

```c
v.gbuffer_program = program("SCENE_VERTEX", "GBUFFER_FRAGMENT");
```

`program(vertex, fragment)` with a null fragment stage makes a compute
program. How a program is built depends on the mode:

- OpenGL (default): the driver compiles `viewer.glsl` with `#define NAME`.
- OpenGL with `--own-shaders`: each stage goes through `shader_compile` and
  `shader_glsl`, and the driver compiles our regenerated GLSL.
- Vulkan: each stage goes through `shader_compile` and `shader_spirv`, then
  `vkgl_stage`. **The vertex stage must be compiled before its fragment
  stage**, because the fragment stage takes its input locations from it.
- `--check-shaders`: every stage as SPIR-V into a Vulkan shader module under
  validation.

### Limits (in `viewer.c` and `audio.c`)

`MAX_LIGHTS 8`, `MAX_BALLS 32`, `MAX_CRATES 16`, `MAX_MODELS 16`,
`MAX_OBJECTS 64`, `MAX_QUADS 4096`, `MAX_IMAGES 64`, `MAX_SOUNDS 32`,
`MAX_VOICES 32`. The output is fixed at 1920 × 1080. Some limits are mirrored in
`viewer.glsl` (comments say so); change both together.

## 10. The shader compiler

```c
const Shader *shader_compile(const char *source, const char *stage_name, ShaderStage stage,
                             char *error, u32 error_size);   /* null on error: "line N: what" */
u64 shader_glsl(const Shader *shader, char *out, u64 room);
int shader_spirv(const Shader *shader, Spirv *out, char *error, u32 error_size);
/* and the MSL entry point in msl.c */
```

- **Front end (`shader.c`)**: preprocessor (with the stage name defined),
  lexer, recursive-descent parser that type-checks as it goes. The tree is
  fully typed: implicit conversions become `NODE_CONVERT`, constructors are
  normalised, scalar constants are folded. Errors unwind with
  `__builtin_setjmp`/`__builtin_longjmp` (`UNWIND_SET`/`UNWIND_JUMP`). Types are
  interned: two types are equal exactly when their pointers are equal. Results
  live until the next call.
- **Scope**: only the GLSL that `viewer.glsl` uses. Anything else is reported
  as an error with its line. It is not a general GLSL compiler.
- **Builtin functions**: one X-macro table, `BUILTIN_FUNCTIONS` in `shader.h`,
  with compact signature strings (`fn` = float vector of n components, `s2` =
  sampler2D, `|` separates overloads; the comment above the table explains
  the notation).
- **SPIR-V (`spirv.c`)**: SPIR-V 1.3 for Vulkan 1.1. Descriptor sets by kind:
  0 uniform blocks, 1 samplers, 2 images, 3 buffer blocks, each keeping its GL
  binding number. Loose uniforms become one std430 push-constant block in
  location order. Structured control flow maps from GLSL directly; `&&`, `||`,
  `?:` become branches with `OpPhi` when a side has effects.
- **GLSL (`glsl.c`)**: fully bracketed expressions, floats with nine
  significant digits (exact bits). Its purpose is to check the front end by
  running the renderer on it.
- **MSL (`msl.c`)**: each stage becomes a `Stage` struct with globals as
  members and functions as member functions; the entry point fills it. Checked
  with `clang++` against `metal_check.h`, never yet with Apple's compiler.

`shader_test.c` is the regression net: all 39 stages must compile, and 12
deliberately bad snippets must fail with the expected message.

## 11. OpenGL on Vulkan (`vkgl.c`)

`vkgl_start` sets every entry of the `gl` table to `unsupported` first, then
fills in the ones it implements. So:

- **If `viewer.c` starts calling a GL function that `vkgl.c` doesn't
  implement, the Vulkan path fails at run time.** Implement it in `vkgl.c` and
  assign it in `vkgl_start`.
- A render pass starts when a draw's framebuffer differs from the current one.
- Descriptor sets and push constants are read from each program's SPIR-V.
- Pipelines are created the first time a program meets a new combination of
  state, then cached; GL sampling parameters become cached Vulkan samplers.
- `ponytail:` correctness first. Every image stays in `GENERAL` layout, a full
  memory barrier precedes every pass, dispatch and copy, and every submission
  is waited for. The upgrade path (barriers only where needed, two frames in
  flight) is written at the top of the file.

## 12. The game API

`game.h` is the whole contract between a game and the engine. The game
defines `game_start` (once, before the scene is uploaded) and
`game_update(float dt)` (before every frame; `dt` is smoothed). Everything else
the game calls. Implementations live in `viewer.c`, except sound, which lives
in `audio.c`.

Rules a game must respect:

- `model_load` only in `game_start`. Loading later fails.
- The 2D layer is immediate: draw everything you want visible every update.
  Coordinates are window pixels from the top-left; colours are RGBA as seen on
  screen (sRGB).
- Placed objects are lit and cast sun shadows, but are not in the ray-traced
  reflections or the bounce light, and balls and crates pass through placed
  objects (thrown ones collide).
- Bodies are recycled: the oldest ball or crate is reused at the limit.
- Orientation quaternions are `x, y, z, w`. Yaw 0 looks down −z; pitch is
  clamped to ±1.5 rad. Sun elevation is kept within 0.02–1.5 rad.

To make another game: write `mygame.c` with `#include "game.h"`, and replace
`src/game/demo.c` with it in the `gpu` line of `build.sh`. Use only `game.h`.

## 13. Physics, audio, loaders, BVH, font

- **`physics.c`**: spheres and boxes. Collision against the scene uses the
  BVH: a body visits the nodes its box touches and is pushed out of the nearest
  point of each overlapping triangle (Ericson 2005). Fixed steps of 1/240 s so
  fast throws don't tunnel. Buoyancy from the submerged volume in the pool
  (`Pool`). Crates sleep after being still (`still`). `ponytail:` edge-edge
  contacts between crates are missed.
- **`audio.c`**: up to 32 mono clips and 32 voices, mixed to stereo at 48 kHz.
  Placed voices fall off with distance and pan with the listener's right
  vector. 16-bit PCM WAV only.
- **`loaders.c`**: treat every file as untrusted; every offset and size is
  checked before use. glTF: `.gltf` with separate `.bin` and image files (no
  `.glb`), node transforms assume uniform scale (`ponytail:`). PNG: own
  inflate. JPEG: baseline only (no progressive).
- **`bvh.c`**: top-down SAH with 12 bins per axis (Wald 2007); large triangles
  are split first (after Ernst & Greiner). Node and triangle layouts match
  `viewer.glsl`; change both together. Depth limit `BVH_MAX_DEPTH` 40.
- **Font**: `assets/font.sdf` is embedded with `.incbin`. Regenerate it only with
  `tools/font_bake.py`, run inside `assets/` (needs Python and the Noto Sans TTF). Only printable ASCII.

## 14. Recipes for common tasks

### Add a function to `game.h`

1. Declare it in `game.h` with a comment: units, ranges, limits, when it may
   be called.
2. Implement it in `viewer.c` (or `audio.c` for sound) next to its relatives.
3. Use it in `demo.c` if it helps show it, still using only `game.h`.
4. Update the API table in `README.md`.
5. Run the full verification ladder, including a live check if you can.

### Add or change a shader stage

1. Add a `#ifdef NAME_VERTEX` / `NAME_FRAGMENT` / `NAME_COMPUTE` block to
   `viewer.glsl`, using only GLSL the compiler already accepts (or extend it,
   below).
2. Create the program in `viewer.c` with `program("..._VERTEX", "..._FRAGMENT")`.
3. Nothing to register in `shader_test.c`: it compiles every name in `viewer.glsl` that ends
   in `_VERTEX`, `_FRAGMENT` or `_COMPUTE`, so name the stage that way.
4. Run `./build.sh test`, `--check-shaders`, and the Sponza screenshots on
   OpenGL, `--own-shaders` and Vulkan. The `N of N stages` counts in the docs
   change; update them.

### Teach the shader compiler something new

1. Front end in `shader.c` (or the `BUILTIN_FUNCTIONS` table in `shader.h` for
   a builtin function).
2. Every back end: `glsl.c`, `spirv.c`, `msl.c`. A feature missing from one
   back end breaks that API.
3. A bad-shader case in `shader_test.c` if there is a new error to report.
4. `./build.sh test` (which also runs the MSL through `clang++`),
   `--check-shaders`, `--own-shaders`.

### Use a new OpenGL call in the renderer

1. Add it to `GL_FUNCTIONS` in `gl.h` with its exact signature.
2. Implement it in `vkgl.c` and assign it in `vkgl_start`.
3. Run both APIs with `--validate`.

### Add a renderer effect

1. Read the paper; cite it in `viewer.glsl`.
2. Add the pass to `render_frame` with a `mark("name")` so it shows in the
   per-pass timing.
3. If it can be switched off, give it a bit next to `SHADOWS` ... `LENS` in
   `game.h`, a key in `demo.c`, and an entry in the README.
4. Compare GPU time per pass before and after; say what it costs.

### Support a new platform or graphics API

Write the platform layer against `engine.h` first (output, files, time,
exit), then a test-scene `Backend`, and get `--compare` passing. The full
renderer needs the `gl`-table approach (`vkgl.c`) or a new shader back end
(DXBC for Direct3D 12 is the planned one). Coordinate in an issue first.

### The Doom port (`ports/doom`)

A separate program, `fzdoom`: doomgeneric's Doom with its platform functions
implemented on FZEngine's `linux.c`. The rules for it differ from the engine's:
it uses the C library and it is GPL v2. Keep it that way round: **nothing in
`src/` may include or depend on `ports/`**, and GPL code must never move into
`src/`. Vendored files in `ports/doom/doomgeneric/` stay as released; change the
two glue files instead. `linux.c` is linked unmodified, with its `_start` made
local by `objcopy` in `build.sh`. Check changes headless:
`./fzdoom -iwad freedoom1.wad --headless-frames 600 frame.ppm` (frame 60 is the
title screen, frame 600 shows the attract demo in level 1).

## 15. Pitfalls

- **No C library.** `printf`, `malloc`, `strlen`, `sin`, `sqrt` don't exist.
  Use `print`, `print_number`, `allocate_memory`, `text_length`,
  `text_equal`, `append_text`, `append_number`, `sine`, `cosine`,
  `square_root`, `fail` from `engine.h`.
- **The compiler can emit `memcpy`/`memset`/`memmove`** for struct copies and
  zeroing; `engine.c` supplies them (hidden visibility, so the GPU driver keeps
  the system's own). `-fno-tree-loop-distribute-patterns` stops gcc turning
  loops into such calls in other places; keep the flag.
- **No `-lm`.** A call to a math builtin gcc can't inline becomes an
  undefined symbol and breaks the `nm` rule. Check `nm` after every build.
- **Freestanding globals.** There is no constructor support; initialise in
  code, not with anything needing runtime setup.
- **Relative paths everywhere.** `build.sh` works from the repository root
  (it changes there itself; `.incbin` and `tests/shader_test.c` rely on it); the
  scene viewer must start from `materials/` (model paths, and
  `../assets/avocado-icon.png`). Moving a file means updating `build.sh` and
  any of these paths.
- **`*.png` is git-ignored** (screenshots land in the working folder). Only
  `assets/avocado-icon.png` is excepted. Use `.jpg` under `docs/screenshots/` for docs.
- **Layouts shared with the GPU.** `BvhNode`, `BvhTriangle`, uniform blocks and
  several `MAX_*` limits must match `viewer.glsl` exactly.
- **Compile order on Vulkan.** Vertex before fragment for each program.
- **`vkgl.c` defaults to `unsupported`.** A new GL call works on OpenGL and
  then fails on Vulkan until implemented there.
- **Validation layer missing** means `VALIDATION_UNAVAILABLE`, not zero
  messages. Install it before claiming "0 validation messages".
- **Screenshot timing is not a benchmark.** `--screenshot` waits with
  `glFinish` around the timed frame; other GPU load on the machine changes the
  numbers.
- **Don't open the live window** (or play sound) on someone's machine without
  being asked; the headless modes cover verification.

## 16. Conventions

- **Style**: 4 spaces, braces on the same line, `snake_case` functions and
  variables with full words, `PascalCase` types, `UPPER_CASE` constants and enum
  values, `static` unless needed elsewhere. See `CONTRIBUTING.md`.
- **Comments are prose**: they explain why, give units, and cite papers and
  specifications. Each file opens with a comment saying what it is.
- **`ponytail:`** marks a deliberate shortcut, usually with its upgrade path.
  `grep -rn ponytail src` lists them. Add one when you take a shortcut;
  remove it when you lift one.
- **Errors**: `fail("plain sentence")` for unrecoverable problems; it prints
  and exits. Loaders reject bad input with a message instead of reading out of
  bounds.
- **Commits**: `Area: what changed, in plain words`, a body that explains why
  and lists files, one logical change per commit, every commit building and
  passing. AI-written changes carry a `Co-Authored-By:` line.

## 17. Known issues and open work

- **OpenGL on NVIDIA**: in `--screenshot`, `Scene View 1 Plain Sunlight
  Only.png` comes out nearly black on OpenGL (RTX 5080, driver 620.73), while
  the Vulkan image is correct. Not investigated yet.
- **Untested live**: game objects, the boom box tune, text, panels and buttons
  and the Vulkan live view pass the automated checks but have had little time
  in a live window.
- **Direct3D 12 and Metal** draw only the test scene. The full renderer needs a
  DXBC back end and host layers, written on real hardware.
- **Missing**: animation (skinned or keyframed), scenes chosen by the game
  (the fountain and lights are part of the renderer), saving and loading,
  packaging, non-ASCII text, sprite sheets.
- **Not planned**: an editor, visual scripting, networking.

See [`docs/first-8-hours-overview.md`](docs/first-8-hours-overview.md) for the
full picture.
