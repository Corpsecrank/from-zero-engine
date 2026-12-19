# Scratch Engine

A real-time 3D game renderer written from nothing. No C library, no graphics
library, no window library. It talks to the Linux kernel with raw system calls
and to the Wayland compositor in its wire protocol, and draws every pixel itself.

## Build and run

    ./build.sh
    ./scratch-engine                 # play in a window
    ./scratch-engine --screenshot    # render one frame to Screenshot.png, no window

WASD move, Shift run, Space jump, drag with the left mouse button (or arrow keys)
to look, F12 screenshot, Esc quit. Collect the ten gems.

## Proof it uses no libraries

    file scratch-engine          # "statically linked"
    nm scratch-engine | grep ' U '   # prints nothing: no outside symbols at all

## What is in engine.c

- Kernel layer: system calls in inline assembly, our own `_start`
- Wayland client: sockets, shared-memory buffers, fd passing, keyboard and mouse
- Renderer: camera, near-plane clipping, perspective-correct texturing,
  depth buffer, back-face culling, baked lighting, distance fog, sky gradient
- Game: player physics with collision, jumping, collectible gems, HUD font
- PNG writer with CRC32 and Adler-32 by hand
