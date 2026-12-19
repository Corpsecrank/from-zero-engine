#!/bin/sh
# ./build.sh       the software engine: no C library, no startup files, no dynamic linker
# ./build.sh gpu   adds the Vulkan and OpenGL backends; the only outside symbols are the
#                  driver entry points (vkGetInstanceProcAddr and a few EGL calls)
set -e
FLAGS="-O2 -Wall -Wextra -ffreestanding -nostdlib -fno-pie -no-pie -fno-stack-protector \
       -fno-tree-loop-distribute-patterns -fno-asynchronous-unwind-tables"

if [ "$1" = gpu ]; then
    cc $FLAGS -DGPU_BACKENDS -o scratch-engine-gpu engine.c vulkan.c opengl.c \
       -l:libvulkan.so.1 -l:libEGL.so.1
else
    cc $FLAGS -static -o scratch-engine engine.c
fi
