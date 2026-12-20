# FZEngine

**A game engine and real-time 3D renderer written from zero.** No C library, no
graphics library, no window or audio library, no image or font library, no
shader compiler and no SDK headers. It talks straight to the operating system
and the GPU drivers. Every file format it reads, every protocol it speaks and
every shader it runs goes through code in this repository.

![Crytek Sponza in FZEngine: a sun shaft through the arch, volumetric fog, fire bowls and bounce light](docs/screenshots/sponza-arch.jpg)

It was built in an 8-hour challenge window: about 15,000 lines of C and GLSL.
[`docs/first-8-hours-overview.md`](docs/first-8-hours-overview.md) covers what
was built in that time, what works and what doesn't yet.

> **Status: early.** Developed on Linux (x86-64, Wayland). The full renderer
> runs on OpenGL 4.6 and Vulkan. The Windows (Direct3D 12) and macOS (Metal)
> backends compile and draw a simple test scene, but the full renderer hasn't
> run on them yet.

## Contents

- [Screenshots](#screenshots)
- [Highlights](#highlights)
- [Quick start (Linux)](#quick-start-linux)
- [The demo](#the-demo)
- [Doom on FZEngine](#doom-on-fzengine)
- [Writing a game](#writing-a-game)
- [The renderer](#the-renderer)
- [Our own shader compiler](#our-own-shader-compiler)
- [Proof it uses no libraries](#proof-it-uses-no-libraries)
- [Where each backend stands](#where-each-backend-stands)
- [Tested hardware](#tested-hardware)
- [Repository layout](#repository-layout)
- [Contributing](#contributing)
- [Licenses](#licenses)

## Screenshots

All taken with `--screenshot` at 1920 × 1080 (shown smaller), with no post-editing.

| | |
|---|---|
| ![An avocado and balls floating in the fountain pool at dusk, with foam and spray](docs/screenshots/pool-avocado.jpg) | ![The fountain at dusk, lit by the lantern and fire bowls](docs/screenshots/fountain-dusk.jpg) |
| Thrown objects float in the simulated pool | The fountain at dusk |
| ![A flickering fire bowl between two banners](docs/screenshots/lantern.jpg) | ![The lower colonnade with soft sun shadows](docs/screenshots/colonnade.jpg) |
| A fire bowl with its own soft cube shadow | Soft sun shadows in the colonnade |
| ![The lower arcade, lit by the sun and bounce light](docs/screenshots/gallery.jpg) | ![The software-rendered gem game](docs/screenshots/software-gems.jpg) |
| Bounce light from 2,940 ray-traced probes | The software rasterizer's gem game (`./fzengine`) |

## Highlights

- **Starts with no C runtime.** On Linux the program begins at its own `_start`
  and makes system calls directly.
- **Hand-written clients for Wayland and PulseAudio**, written against their
  wire protocols. Frames go from the GPU straight to the screen (linux-dmabuf).
- **Its own file readers**: JSON, glTF 2.0, PNG (with its own inflate), baseline
  JPEG, 16-bit WAV.
- **Its own GLSL compiler**, with GLSL, SPIR-V and Metal Shading Language back
  ends. The Vulkan renderer runs entirely on its SPIR-V.
- **A deferred, physically based renderer** with DDGI bounce light, ray-traced
  reflections through its own BVH, volumetric fog, TAA, bloom, depth of field and
  motion blur.
- **A one-header game API** (`game.h`): a game is one C file with two functions.
- **Validated**: zero messages from the OpenGL debug context and the Vulkan
  validation layer; every backend is diffed pixel by pixel against the software
  renderer.

## Quick start (Linux)

You need:

- a C compiler (gcc or clang)
- a Wayland desktop
- Vulkan or OpenGL 4.6 drivers
- for the tests: `clang++`
- optional: the Khronos validation layer (`vulkan-validation-layers`) for `--validate`

```sh
./build.sh                  # software engine: no outside symbols at all
./build.sh gpu              # adds Vulkan and OpenGL, the scene viewer and the demo game
./build.sh test             # physics checks; the shader compiler on every stage; MSL through clang
./fzengine                  # the small software-rendered game: collect the ten gems
./fzengine-gpu --compare    # one frame on every backend, validated and diffed against software
```

Both builds take a few seconds. Neither needs anything installed beyond the
compiler and the drivers.

### Fetching the demo scene

The demo plays in Crytek Sponza and uses three small models, all from the
Khronos glTF Sample Assets. They aren't included here. Fetch them into
`materials/` (about 77 MB):

```sh
git clone --depth 1 --filter=blob:none --sparse https://github.com/KhronosGroup/glTF-Sample-Assets.git khronos
git -C khronos sparse-checkout set Models/Sponza/glTF Models/BoomBox/glTF Models/WaterBottle/glTF Models/Avocado/glTF
mkdir -p materials
cp -r khronos/Models/Sponza/glTF materials/Sponza
cp -r khronos/Models/BoomBox/glTF "materials/Boom Box"
cp -r khronos/Models/WaterBottle/glTF "materials/Water Bottle"
cp -r khronos/Models/Avocado/glTF materials/Avocado
```

Sponza is CC-BY 4.0; the other three are CC0. `materials/` is in `.gitignore`.

## The demo

**Run it from `materials/`**, since it loads its models by paths relative to
that folder. Started anywhere else, it stops with `could not read the scene file`.

```sh
cd materials
../fzengine-gpu --scene Sponza/Sponza.gltf                      # OpenGL, 1080p fullscreen
../fzengine-gpu --scene Sponza/Sponza.gltf --backend vulkan     # the same renderer on Vulkan
../fzengine-gpu --scene Sponza/Sponza.gltf --screenshot         # 15 fixed views as PNGs, with GPU time per pass
../fzengine-gpu --scene Sponza/Sponza.gltf --own-shaders        # OpenGL on GLSL regenerated by our compiler
```

Add `--validate` to any of these to count debug-layer messages.

| Keys | |
|---|---|
| WASD, Q / E | move, down / up; Shift faster |
| Drag with the mouse | look |
| Arrow keys | move the sun |
| 1 – 8, or Tab for a menu | switch shadows, ambient occlusion, bounce light, bloom, anti-aliasing, fog, reflections, and depth of field with motion blur |
| F, G, H | throw a ball, a crate, an avocado |
| F1 | hide the controls |
| F12 | screenshot |
| Esc | quit |

A boom box on the floor plays a tune it synthesises itself. You hear it from
where it sits.

### All command-line options

```
fzengine [--backend name | --scene file.gltf [--own-shaders | --backend vulkan] | --check-shaders] [--validate] [--screenshot | --compare]
```

| Option | What it does |
|---|---|
| *(none)* | the software-rendered gem game, in a window |
| `--backend name` | play the gem game on `software`, `vulkan` or `opengl` (GPU build) |
| `--screenshot` | without `--scene`: one frame of the gem game, no window. With `--scene`: 15 fixed views plus effect and dusk variants, no window |
| `--compare` | one frame on every backend in this build, diffed against software, with `Difference *.png` images |
| `--validate` | turn on the debug layers and report their message count |
| `--scene file.gltf` | the GPU scene viewer and the game in `demo.c` (GPU build only) |
| `--own-shaders` | with `--scene` on OpenGL: compile every shader through our compiler and run on its GLSL |
| `--check-shaders` | every shader stage as our SPIR-V, created as Vulkan modules under the validation layer |

## Doom on FZEngine

[`ports/doom`](ports/doom) runs the original Doom engine (through doomgeneric,
GPL v2) on FZEngine's own Wayland window, keyboard, mouse and clock:

```sh
./build.sh doom && ./fzdoom -iwad freedoom1.wad
```

It is a separate port, not part of the engine: Doom uses the C library, and its
GPL licence covers only that folder. See its [README](ports/doom/README.md).

## Writing a game

A game is one C file that includes `game.h` and supplies two functions:

```c
#include "game.h"

void game_start(void) { /* load models, images and sounds; place things */ }
void game_update(float dt) { /* read input, move things, draw the 2D layer */ }
```

`demo.c` is the example: it uses nothing but `game.h`. To make your own game,
replace `src/game/demo.c` in the `gpu` line of `build.sh`.

| Area | What a game can call |
|---|---|
| Input | `key_held`, `key_pressed`, `mouse_moved`, `mouse_position`, `mouse_held`, `mouse_pressed` |
| Camera and sun | `camera_place`, `camera_where`, `camera_axes`, `sun_place`, `sun_where` |
| Objects | `model_load` (glTF), `object_add`, `object_place`, `object_where`, `object_throw` |
| Physics | `ball_throw`, `crate_throw`: bodies that tumble, collide with the scene and each other, and float |
| Sound | `sound_load` (WAV), `sound_create` (made in code), `sound_play`, `sound_move`, `sound_stop`; placed sounds fade with distance and pan as the camera turns |
| 2D | `text_draw`, `text_width`, `rect_draw` (rounded), `image_load` (PNG, JPEG), `sprite_draw`, `button_draw`, `screen_size` |
| Effects | `effects`, `effects_set`: switch each part of the renderer on or off |

Limits to know about: models load only in `game_start`; up to 64 objects, 32
balls, 16 crates, 64 images, 32 sounds and 4096 2D quads a frame. `game.h`
documents every function.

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
| Water | a fountain with GPU droplets, a simulated wave equation over the pool, splashes, foam and bubbles ([physics notes](docs/water-physics-reference.md)) |
| Exposure, tone | metered auto exposure; ACES filmic (Hill's fit) |

About 10–17 ms of GPU work a frame at 1080p on an AMD RX 580.

## Our own shader compiler

A preprocessor, lexer and type-checking parser (`shader.c`) turn `viewer.glsl`
into a typed tree. Three back ends write it out again:

- `glsl.c`: GLSL, which the renderer runs on pixel for pixel
- `spirv.c`: SPIR-V 1.3, which the whole renderer runs on under Vulkan
- `msl.c`: Metal Shading Language. It passes clang against a stand-in for
  Metal's library (`metal_check.h`), but hasn't met Apple's compiler yet

On Vulkan, `vkgl.c` implements the slice of OpenGL the renderer uses, so one
renderer runs on both APIs.

`./build.sh test` compiles all 39 shader stages and checks that 12 deliberately
broken shaders are refused for the right reason.

## Proof it uses no libraries

```sh
nm fzengine | grep ' U '                   # nothing at all
nm -D --undefined-only fzengine-gpu        # only driver entry points: vkGetInstanceProcAddr and egl* calls
```

## Where each backend stands

| Backend | Built here | Runs | Validation |
|---|---|---|---|
| Software | yes | yes | it is the reference |
| OpenGL | yes | full renderer | GL debug context: 0 messages |
| Vulkan | yes | full renderer | Khronos validation layer: 0 messages |
| DX12 | `./build.sh windows` (needs `lld`) | test scene, under Wine | needs real Windows |
| Metal | `./build.sh macos` compiles only | needs a Mac | needs a Mac |

## Tested hardware

| GPU | Driver | Desktop | Result |
|---|---|---|---|
| AMD RX 580 | Mesa | Wayland | everything above; the reference machine |
| NVIDIA RTX 5080 | NVIDIA 620.73 | Hyprland 0.57 | builds, `./build.sh test`, `--compare --validate`, `--check-shaders` and Sponza `--screenshot` on OpenGL and Vulkan all pass with 0 validation messages. Known issue: on OpenGL the "Plain Sunlight Only" screenshot comes out nearly black; on Vulkan it is correct |

Tried it on something else? Please open an issue with the output of
`./fzengine-gpu --compare --validate`.

## Repository layout

```
.
├── src/
│   ├── core/        engine.c, engine.h: portable core, software rasterizer, gem game, --compare
│   ├── platform/    linux.c, windows.c, macos.c: system calls, Wayland, PulseAudio, _start
│   ├── backends/    vulkan.c, opengl.c, d3d12.c, metal.c, vk.h, gl.h: test-scene backends
│   ├── renderer/    viewer.c, viewer.glsl, vkgl.c, scene.h, loaders.c, bvh.c, physics.c, audio.c
│   ├── shader/      shader.c, glsl.c, spirv.c, msl.c, shader.h, metal_check.h: the shader compiler
│   └── game/        game.h, demo.c: the game API and the demo game
├── tests/           physics_test.c, shader_test.c
├── assets/          font.sdf, avocado-icon.png, NotoSans-OFL.txt
├── tools/           font_bake.py
├── ports/doom/      Doom (doomgeneric, GPL v2) on FZEngine's platform layer
├── docs/            the 8-hour overview, water physics notes, screenshots
├── build.sh         every build and the tests
├── AGENTS.md        a full guide to the code, for AI coding agents and new contributors
├── CONTRIBUTING.md  how to contribute
└── LICENSE
```

| Folder | What it is |
|---|---|
| `src/core` | portable core: entry, text and math helpers, the software rasterizer, the PNG writer, the gem game, backend comparison |
| `src/platform` | raw system calls, the Wayland and PulseAudio clients (`linux.c`); the same layer over kernel32 and libSystem |
| `src/backends` | Vulkan, OpenGL, DX12 and Metal backends for the test scene, and hand-written API declarations |
| `src/renderer` | the scene renderer and all its shaders, the OpenGL-on-Vulkan layer, glTF/PNG/JPEG readers, the BVH, physics and the sound mixer |
| `src/shader` | the GLSL front end and its GLSL, SPIR-V and MSL back ends |
| `src/game` | `game.h`, everything a game sees, and `demo.c`, the demo game |
| `tests` | physics checks and shader compiler checks (`./build.sh test`) |
| `assets` | the baked font (embedded into the program), the demo's HUD icon, the font's license |
| `tools` | `font_bake.py`, which baked `font.sdf` once from Noto Sans |
| `ports/doom` | Doom through doomgeneric on FZEngine's Linux platform layer; GPL v2, uses the C library, built only by `./build.sh doom` |
| `docs` | notes and screenshots |

`build.sh` changes to the repository root itself, so it can be run from anywhere.

## Contributing

Contributions are welcome, as long as they keep the one rule: **no outside
code**. See [`CONTRIBUTING.md`](CONTRIBUTING.md) for the rules, the checks a
change must pass and the code style. [`AGENTS.md`](AGENTS.md) explains how the
code fits together.

## Licenses

FZEngine is under the MIT license ([`LICENSE`](LICENSE)). The Doom port in
`ports/doom` is under the GNU GPL v2 ([`ports/doom/LICENSE`](ports/doom/LICENSE)). The font in
`assets/font.sdf` is made from Noto Sans, under the SIL Open Font License 1.1
([`assets/NotoSans-OFL.txt`](assets/NotoSans-OFL.txt)). The test assets aren't
part of this repository; each comes with its own license.
