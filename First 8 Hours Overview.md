# FZEngine: the First 8 Hours

FZEngine (From Zero Engine) was called Scratch Engine during the window, so the commit history uses that name.

An overview of what was built in the 8-hour challenge window, 2026-12-19 and 2026-12-20, what works, what doesn't yet, and what comes next.

## The challenge

The goal: a free game engine that people can use the way they use MonoGame, a framework a game calls into for its window, input, sound, content and drawing. Its renderer would be in the class of Unreal Engine 4, and everything would be written from nothing.

**From nothing** means no C library and no graphics, window, audio, image or font libraries. There is also no shader compiler and no vendor SDK. The engine talks straight to the operating system and the GPU drivers. Every file format it reads, every protocol it speaks and every shader it runs goes through code written here.

People said this would take weeks or a year. The window was 8 hours, over two sessions.

## By the numbers

| | |
|---|---|
| Time | 8 hours, two sessions |
| Commits | over 60 |
| Code written | about 15,100 lines, nearly all C and GLSL, in 29 files |
| Outside libraries | none: the Linux build calls the kernel directly |
| Test scene | Sponza: 273,581 triangles, 80 textures |
| Speed | about 10–17 ms of GPU work a frame at 1080p on an AMD RX 580 (2017, mid-range) |
| Validation | 0 errors or warnings from the OpenGL and Vulkan debug layers |

## What is in

### Talking to the computer, by hand
- **Startup:** the program starts with no C runtime and makes Linux system calls directly.
- **Window:** a Wayland client written against the desktop's wire protocol, instead of using libwayland.
- **Display:** frames go from the GPU straight to the screen (linux-dmabuf), with no copy through the CPU.
- **Sound:** a PulseAudio client, also written against its wire protocol. PipeWire answers it too.
- **Input:** keyboard, mouse movement, pointer position and buttons.
- **Other platforms:** Windows and macOS platform layers exist and compile.

### Reading content, by hand
- **File formats:** our own JSON, glTF 2.0, PNG (with its own decompressor) and JPEG decoders.
- **Sound files:** 16-bit WAV.
- **Font:** Noto Sans baked into a signed distance field atlas, so one small image draws sharp text at any size.

### The renderer
- **Shading:** deferred, physically based materials.
- **Light:** sun with soft shadows, a physically based sky, and five local lights with soft cube-map shadows (a lantern and four flickering fire bowls).
- **Bounce light:** 2,940 light probes, updated every frame by rays traced on the GPU through our own BVH (DDGI).
- **Reflections:**
  - screen-space on smooth surfaces
  - ray-traced through the BVH where the screen can't see
  - the probes and the sky beyond that
- **Atmosphere and water:**
  - volumetric fog with sun shafts and fire glow
  - a fountain with simulated waves, splashes and foam
- **Post-processing:**
  - ambient occlusion
  - temporal anti-aliasing, which also upscales from 75% resolution
  - depth of field, motion blur and bloom
  - auto exposure and filmic tone mapping
- **Papers, not code:** every technique comes from published papers, cited in the shader source. No engine's code was read.

### Our own shader compiler
- **Front end:** a GLSL compiler written from nothing, which checks types as it parses.
- **Three back ends:**
  - GLSL again
  - SPIR-V, for Vulkan
  - Metal Shading Language, for Apple
- **Proof:** it compiles every one of the renderer's 39 shader stages. The renderer runs entirely on its output.

### Running on more than one graphics API
- **OpenGL 4.6:** the reference.
- **Vulkan:**
  - The full renderer runs on Vulkan through our compiler's SPIR-V.
  - Its images match OpenGL's to within a few dozen pixels per 1080p frame.
  - It runs at the same speed.
- **Direct3D 12 and Metal:** both draw the engine's simple test scene, through hand-assembled shaders.

### The game-facing engine
Everything a game sees is in one header, `game.h`. A game supplies `game_start` and `game_update`, and calls:

- **Input:** keys held and just pressed; mouse movement, position and buttons.
- **Camera and sun:** place them, read them back.
- **Objects:** load glTF models, place copies in the world, move them, or throw them into the physics, where they tumble and float.
- **Physics:** balls and crates with buoyancy, colliding with the scene and each other.
- **Sound:**
  - load WAV files, or make sound in code
  - play sounds placed in the world, which get quieter with distance and pan as the camera turns
- **2D on screen:**
  - text, rounded rectangles and panels
  - images (PNG and JPEG)
  - clickable buttons
- **Renderer effects:** switch each one on and off.

### The demo game
- **Uses only `game.h`.**
- **The scene:** fly through Sponza, move the sun, and throw balls, crates and avocados into a fountain.
- **Sound:** a boom box plays a tune it makes itself (a plucked-string synthesiser), heard from where it sits.
- **On screen:**
  - frame rate, an avocado counter with its icon, and a crosshair
  - a menu of the renderer's effects as buttons (Tab)
  - the controls (F1 hides them)

## What is not in yet

| Missing | Notes |
|---|---|
| Direct3D 12 for the full renderer | Needs our compiler's DXBC back end and a host layer. Deferred until real Windows hardware is available |
| Metal for the full renderer | The compiler's Metal output is checked by clang against a stand-in for Metal's library. The host layer needs a Mac to write and test |
| Animation | Skinned or keyframed models |
| Scenes a game chooses | The fountain and lights are still part of the renderer |
| Saving and loading game state | |
| Packaging a game for players | |
| Text beyond English letters | The font holds printable ASCII; accents and other scripts are to come |
| Sprite sheets | Drawing part of an image, for 2D animation |
| An editor, visual scripting, networking | Not planned: this is a framework, not an Unreal-sized tool |

## What has been tested, and how

Screenshot mode runs automated checks. It:
- renders 15 fixed views on OpenGL and on Vulkan
- compares the two APIs pixel by pixel
- counts debug-layer messages
- times each GPU pass

The tests (`./build.sh test`) also:
- compile all 39 shader stages through our compiler and check 12 deliberately bad shaders are refused for the right reason
- put every Metal shader through clang
- run the physics checks

Run by hand:
- **Sound:** the hand-written client was checked against the real sound server (a test tone, heard).
- **Live play:** the live window has been played on OpenGL. Everything added on the second day hasn't been tried in a live window yet:
  - game objects
  - the boom box tune
  - text, panels and buttons
  - the Vulkan live view

  Those are the first test after this window.

## What comes next

1. **The first public version on GitHub**, as the engine stands at the end of the window.
2. **Testing on real Windows and Apple hardware:** the Direct3D 12 and Metal hosts, written and checked against the real drivers rather than guessed.
3. **Live testing and fixes** for everything added on the second day.
4. **Then filling in the missing parts:** animation, scenes chosen by the game, saving, packaging, more of the font. Weather (rain, wet surfaces, clouds) is wanted too.
