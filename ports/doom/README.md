# Doom on FZEngine

![Freedoom's first level, running in fzdoom](../../docs/screenshots/fzdoom.jpg)

The original Doom engine, through [doomgeneric](https://github.com/ozkl/doomgeneric)
(itself based on id Software's [GPL source release](https://github.com/id-Software/DOOM)),
running on FZEngine's own Linux platform layer: the window is FZEngine's
hand-written Wayland client, and keyboard, mouse and clock come from its raw
system calls.

**This folder is a port, not part of the engine.** Doom uses the C library,
which the engine itself never does, and Doom is under the GNU GPL v2
([`LICENSE`](LICENSE)), while FZEngine is MIT. Nothing in `src/` depends on
anything here, and the engine builds don't touch this folder.

## Build and run

```sh
./build.sh doom                          # fzdoom, in about 5 seconds
./fzdoom -iwad path/to/freedoom1.wad     # or doom1.wad, doom.wad, doom2.wad ...
```

Doom needs an IWAD (the game's data). None is included. Free choices:

- [Freedoom](https://freedoom.github.io/) (BSD licence): `freedoom1.wad` or `freedoom2.wad`
- the Doom shareware `doom1.wad`, which id allowed to be passed around freely

A WAD you own (Doom, Doom II, Ultimate Doom) works too.

| Keys | |
|---|---|
| Arrows, or W / S | move and turn |
| A / D | strafe |
| Ctrl, or right mouse button | fire |
| Space or E | use (doors, switches) |
| Shift | run |
| Alt + arrows | strafe |
| Drag with the left mouse button | turn |
| 1 – 7 | weapons |
| Esc, Enter, Y / N | menu, confirm, answer |

There is no sound yet. doomgeneric leaves sound to each platform, and this
port doesn't hand it to FZEngine's PulseAudio client yet.

### Checking it without a window

```sh
./fzdoom -iwad freedoom1.wad --headless-frames 600 frame.ppm
```

runs 600 frames with no window, writes the last one as a PPM image and quits.
Frame 60 is the title screen; by frame 600 the attract-mode demo is playing in
the first level (the image above).

## How it works

| File | Role |
|---|---|
| `doomgeneric/` | doomgeneric's portable Doom, as released (commit `e257a09`), minus its other platform files; built with `-w` |
| `doomgeneric_fzengine.c` | doomgeneric's six platform functions (`DG_Init`, `DG_DrawFrame`, `DG_SleepMs`, `DG_GetTicksMs`, `DG_GetKey`, `DG_SetWindowTitle`): evdev keys to Doom keys, mouse drag to turning, the frame to the window, `--headless-frames` |
| `fz_platform.c` | what `linux.c` needs from an engine core (`input`, `fail`, text helpers, `engine_main`) and thin wrappers the Doom side calls. It includes `engine.h` and no C library header, because `engine.h` declares `memcpy` with the engine's own types |

The build (`./build.sh doom`):

1. compiles `src/platform/linux.c` exactly as for the engine
2. makes its `_start` local with `objcopy`, so the C library's start-up runs instead
3. compiles Doom with the C library, and links everything into `fzdoom`

`main` in `fz_platform.c` hands control to `linux.c`'s `start_program` with a
pointer to argc. On Linux x86-64 the kernel leaves argc, argv and the
environment in one block on the stack, and argv still points into it, so
`argv[-1]` is argc. That is how `linux.c` finds `WAYLAND_DISPLAY` and
`XDG_RUNTIME_DIR` without `getenv`.

Doom draws a 640 × 400 frame (its 320 × 200 doubled); the window is twice that,
1280 × 800, since `window_present` scales by whole multiples.

## Status

- Builds with no conflicts between Doom and `linux.c`.
- Headless runs with Freedoom: title screen and demo playback render correctly.
- Not yet checked: playing in the live window (keyboard, mouse and window path).
- Not yet done: sound and music, fullscreen, mouse look without holding a button.

## Licence

The code in this folder is under the GNU General Public License v2 (see
[`LICENSE`](LICENSE)): doomgeneric's Doom sources unchanged, and the two
`fz*` / `*_fzengine` files written for this port. A program built from it
(`fzdoom`) is a GPL program. FZEngine itself, everything outside `ports/`,
stays under the MIT licence.
