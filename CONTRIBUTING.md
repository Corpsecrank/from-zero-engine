# Contributing to FZEngine

Thanks for wanting to help. FZEngine has one rule that sets it apart from
almost every other engine, and most of this guide follows from it:

> **Everything is written here.** No outside code: no libraries, no SDKs, no
> vendored sources, no generated bindings, no tools in the build beyond a C
> compiler and a linker.

If you are an AI coding agent, read [`AGENTS.md`](AGENTS.md) too. It explains
how the code fits together in much more detail.

## Contents

- [What the "from zero" rule allows](#what-the-from-zero-rule-allows)
- [Ways to help](#ways-to-help)
- [Setting up](#setting-up)
- [The checks every change must pass](#the-checks-every-change-must-pass)
- [Code style](#code-style)
- [Commits](#commits)
- [Pull requests](#pull-requests)
- [Reporting bugs](#reporting-bugs)
- [Assets and licenses](#assets-and-licenses)

## What the "from zero" rule allows

| Allowed | Not allowed |
|---|---|
| Calling the kernel directly (Linux system calls) | The C library (`libc`, `printf`, `malloc`, `<math.h>`, `<string.h>` ...) in the engine |
| The operating system's own API where there is no stable system-call interface: `kernel32.dll` on Windows, `libSystem` on macOS | Any window, input or audio library (`libwayland`, SDL, GLFW, `libpulse` ...) |
| GPU driver entry points: `vkGetInstanceProcAddr`, the `egl*` calls, `D3D12CreateDevice`, `objc_msgSend` for Metal | Graphics SDK headers (`vulkan.h`, `GL/gl.h`, the Windows SDK, Apple's frameworks) or loaders (glad, volk) |
| Implementing a published specification or paper yourself (cite it) | Image, font, model or audio libraries (stb, libpng, FreeType, cgltf, dr_wav ...) |
| The C library in the **test programs** (`tests/`) and in `tools/font_bake.py`, which runs once and is not part of the engine | Shader compilers (glslang, shaderc, DXC, SPIRV-Cross) |
| Compiler built-ins (`__builtin_setjmp` and similar) | Copying or porting code from another engine or library, even a small function |

When in doubt, ask in an issue before writing the code.

`nm` is the referee. After your change these must still hold:

```sh
nm fzengine | grep ' U '                # prints nothing
nm -D --undefined-only fzengine-gpu     # only vkGetInstanceProcAddr and egl* calls
```

A new driver entry point is a big decision. Explain why it is needed in the
pull request.

## Ways to help

Good places to start, roughly in order of value:

1. **Test on hardware the authors don't have**, and report what you see:
   NVIDIA and Intel GPUs, other Wayland compositors, real Windows machines for
   the Direct3D 12 backend, Macs for Metal.
2. **Live-test the second day's features**: game objects, the boom box tune,
   text, panels and buttons, and the Vulkan live view. They pass the automated
   checks but haven't had much time in a live window.
3. **Fill in what is missing** (see [`docs/first-8-hours-overview.md`](docs/first-8-hours-overview.md)):
   animation, scenes chosen by the game, saving and loading, packaging, more
   of the font (accents, other scripts), sprite sheets.
4. **The DX12 and Metal hosts for the full renderer**: a DXBC back end for the
   shader compiler, and host layers for both APIs. These need real hardware to
   write and test, so coordinate in an issue first.
5. **Lift the `ponytail:` shortcuts.** Comments marked `ponytail:` record a
   known simplification and usually its upgrade path. Find them with
   `grep -rn ponytail src`.

An editor, visual scripting and networking are not planned: FZEngine is a
framework a game calls into, not an Unreal-sized tool.

## Setting up

You need Linux, a Wayland desktop, a C compiler (gcc or clang), Vulkan or
OpenGL 4.6 drivers and `clang++` for the tests. The Khronos validation layer
(`vulkan-validation-layers` on most distributions) makes `--validate` useful on
Vulkan.

```sh
./build.sh          # software engine
./build.sh gpu      # GPU engine with the scene viewer and demo
./build.sh test     # physics, shader compiler and MSL checks
```

For anything touching the renderer, fetch the Sponza assets into `materials/`
as described in the [README](README.md#fetching-the-demo-scene).

## The checks every change must pass

Run all of these before opening a pull request. Paste the summary lines into
the pull request description.

```sh
./build.sh && ./build.sh gpu              # both builds, with no warnings (-Wall -Wextra)
./build.sh test                           # every line PASS; "39 of 39 stages compiled",
                                          # "12 of 12 bad shaders refused", "39 stages of MSL checked"
nm fzengine | grep ' U '                  # nothing
nm -D --undefined-only fzengine-gpu       # only vkGetInstanceProcAddr and egl*
./fzengine-gpu --compare --validate       # PASS for Vulkan and OpenGL, 0 validation messages
./fzengine-gpu --check-shaders            # 0 validation messages
```

If you touched the renderer, the shaders, the shader compiler, `vkgl.c`, the
loaders or the game API, also run the scene on both APIs, from `materials/`:

```sh
cd materials
../fzengine-gpu --scene Sponza/Sponza.gltf --screenshot --validate                  # "0 OpenGL validation messages"
../fzengine-gpu --scene Sponza/Sponza.gltf --screenshot --validate --backend vulkan # "0 Vulkan validation messages"
../fzengine-gpu --scene Sponza/Sponza.gltf --screenshot --own-shaders               # OpenGL on our compiler's GLSL
```

Look at the saved `Scene View *.png` images, compare them with the ones from
before your change, and attach before/after images to the pull request when
something visible changed. Mention the GPU time per pass if your change could
affect speed.

If you touched `build.sh windows` or `build.sh macos` paths, run those builds
too (`lld` and clang's cross targets are needed).

If you changed what a game can do, try it live: run the demo, and play with
what you changed.

## Code style

Match the code around you. The main points:

**Language and build**
- C in the GNU dialect gcc and clang use by default, plus GLSL 4.60 in `viewer.glsl`.
- No system headers in engine code. Types come from `engine.h` (`u8`, `u32`, `i64`, `u64` ...).
- Builds must stay free of warnings under `-Wall -Wextra`.
- Remember the build flags: `-ffreestanding -nostdlib -fno-tree-loop-distribute-patterns`.
  The compiler may still emit calls to `memcpy`, `memset` and `memmove`; `engine.c` supplies them.
- Math goes through the engine's own helpers (`sine`, `cosine`, `square_root` in `engine.c`), not `<math.h>`.

**Formatting**
- 4 spaces, no tabs. Opening braces on the same line.
- Long lines are fine where they read better than a broken line, but stay readable.

**Names**
- Functions and variables: `snake_case`, full words (`sound_device_write`, `exposure_adaptation`), no abbreviations a newcomer would have to guess.
- Types: `PascalCase` (`Scene`, `BvhNode`, `GpuBuffer`).
- Constants, macros and enum values: `UPPER_CASE` (`MAX_OBJECTS`, `KEY_ESC`, `STAGE_VERTEX`).
- Shader stages in `viewer.glsl`: `NAME_VERTEX`, `NAME_FRAGMENT`, `NAME_COMPUTE`.

**Functions and files**
- `static` for everything that doesn't need to leave its file.
- Put new files in the folder of their part (`src/core`, `src/platform`, `src/backends`, `src/renderer`, `src/shader`, `src/game`, `tests`) and add them to `build.sh`.
- Every file starts with a comment that says what it is and what it relies on.
- Anything the platform layer, a backend or the game must provide is declared in a header (`engine.h`, `scene.h`, `game.h`, `shader.h`) with a comment explaining the contract.

**Comments**
- Plain English sentences that explain *why*, and the units of every number (`/* seconds */`, `/* in window pixels */`).
- Cite the paper or specification behind a technique, with authors and year, next to the code that implements it.
- Mark a known shortcut with `ponytail:` and, where you can, say what the proper version would be.
- Explain magic numbers: `0x80000 /* SOCK_CLOEXEC */`.

**Input is untrusted.** Every offset and size read from a file or the
network is checked before use, as `loaders.c` does. Fail with a clear message
(`fail("...")`) rather than read out of bounds.

**Correctness before speed**, but don't regress speed without saying so.

## Commits

- One logical change per commit, and a build that passes the checks at every commit.
- The subject line names the area, then says what changed in plain words:

  ```
  Sound: a PulseAudio client by hand, a mixer, and game.h sounds
  Shader compiler phase 6: Metal Shading Language back end (msl.c)
  Fog: 16 jittered steps instead of 24 and two shadow taps per light
  ```

- The body, when needed, explains why, and lists the touched files with what happened in each.
- If an AI tool wrote part of the change, add a `Co-Authored-By:` line for it, as the history does.

## Pull requests

1. For anything larger than a fix, open an issue first and describe the plan.
2. Branch from `main`, keep the pull request focused on one thing.
3. In the description: what changed and why; which checks you ran, with their summary lines; the GPU, driver and desktop you tested on; before/after screenshots for visible changes.
4. Update the docs in the same pull request: `README.md` for anything user-facing, `game.h` comments for API changes, `AGENTS.md` when the architecture or the workflow changes.
5. Don't commit build outputs, `materials/` or screenshots outside `docs/screenshots/`. `.gitignore` already keeps most of them out (it ignores `*.png`; README screenshots are `.jpg` for that reason).

## Reporting bugs

Please include:

- your GPU, driver version, distribution and Wayland compositor
- the exact command you ran, and whether you started it from `materials/`
- the full terminal output
- the output of `./fzengine-gpu --compare --validate`
- a screenshot (F12 in the live window, or `--screenshot`) if it is visual

## Assets and licenses

- Code you contribute is under the MIT license, like the rest of FZEngine.
- Don't add third-party models, textures or sounds to the repository. Tests and demos fetch them, as the README does for Sponza, and must name their license.
- Fonts or other data derived from third-party work need a compatible license, kept next to the data (see `assets/NotoSans-OFL.txt`).
