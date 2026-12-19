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

GPU backends render off-screen and read the frame back, so every backend
presents through the same hand-written window code.
