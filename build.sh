#!/bin/sh
# ./build.sh          software engine: no C library, no startup files, no dynamic linker
# ./build.sh gpu      adds Vulkan and OpenGL; the only outside symbols are driver entry points
# ./build.sh windows  DX12 build (fzengine-dx12.exe); needs lld-link (sudo apt install lld)
# ./build.sh macos    Metal build, compiled only: linking and running it needs a Mac
# ./build.sh test     crate physics and shader compiler checks
# ./build.sh doom     fzdoom: Doom (doomgeneric, GPL-2.0, in ports/doom) on FZEngine's Linux platform layer
set -e
cd "$(dirname "$0")"   # paths below, and the .incbin paths in viewer.c, are from the repository root
INCLUDES="-Isrc/core -Isrc/platform -Isrc/backends -Isrc/renderer -Isrc/shader -Isrc/game"
FLAGS="-O2 -Wall -Wextra -ffreestanding -fno-stack-protector $INCLUDES"
LINUX_FLAGS="$FLAGS -nostdlib -fno-pie -no-pie -fno-tree-loop-distribute-patterns -fno-asynchronous-unwind-tables"

case "$1" in
gpu)
    cc $LINUX_FLAGS -DGPU_BACKENDS -o fzengine-gpu src/core/engine.c src/platform/linux.c src/backends/vulkan.c src/backends/opengl.c \
       src/renderer/loaders.c src/renderer/bvh.c src/renderer/physics.c src/shader/shader.c src/shader/glsl.c src/shader/spirv.c \
       src/renderer/vkgl.c src/renderer/viewer.c src/renderer/audio.c src/game/demo.c \
       -l:libvulkan.so.1 -l:libEGL.so.1 ;;
windows)
    command -v lld-link >/dev/null || { echo "The Windows build needs lld-link: sudo apt install lld"; exit 1; }
    DLLTOOL=$(command -v llvm-dlltool || ls /usr/lib/llvm-*/bin/llvm-dlltool | tail -n 1)
    mkdir -p build/windows
    # Import libraries generated from our own lists of the DLL functions we call.
    printf 'LIBRARY kernel32.dll\nEXPORTS\n' > build/windows/kernel32.def
    printf '%s\n' CloseHandle CreateEventA CreateFileA ExitProcess GetCommandLineA GetStdHandle \
        QueryPerformanceCounter QueryPerformanceFrequency VirtualAlloc VirtualFree WaitForSingleObject WriteFile >> build/windows/kernel32.def
    printf 'LIBRARY d3d12.dll\nEXPORTS\n' > build/windows/d3d12.def
    printf '%s\n' D3D12CreateDevice D3D12GetDebugInterface D3D12SerializeRootSignature >> build/windows/d3d12.def
    for library in kernel32 d3d12; do
        "$DLLTOOL" -m i386:x86-64 -d build/windows/$library.def -l build/windows/$library.lib
    done
    for source in core/engine platform/windows backends/d3d12; do
        clang --target=x86_64-pc-windows-msvc $FLAGS -DD3D12_BACKEND -c src/$source.c -o build/windows/${source#*/}.o
    done
    lld-link /nologo /entry:start /subsystem:console /nodefaultlib /out:fzengine-dx12.exe \
        build/windows/engine.o build/windows/windows.o build/windows/d3d12.o \
        build/windows/kernel32.lib build/windows/d3d12.lib ;;
macos)
    mkdir -p build/macos
    for source in core/engine platform/macos backends/metal shader/shader shader/glsl shader/msl; do
        clang --target=arm64-apple-macos13 $FLAGS -DMETAL_BACKEND -c src/$source.c -o build/macos/${source#*/}.o
    done
    echo "Compiled build/macos/*.o. Link on a Mac with: cc build/macos/*.o -framework Metal -lobjc -o fzengine-metal" ;;
test)
    mkdir -p build/msl
    rm -f build/msl/*.metal   # this run's stages only, not ones since renamed
    : > build/msl/metal_stdlib   # the real one is Apple's; metal_check.h stands in
    cc -O2 -Wall -Wextra -ffreestanding $INCLUDES -o build/physics-test tests/physics_test.c src/renderer/physics.c -lm && build/physics-test
    cc -O2 -Wall -Wextra -ffreestanding $INCLUDES -o build/shader-test tests/shader_test.c src/shader/shader.c src/shader/glsl.c src/shader/msl.c && build/shader-test
    # Every stage's MSL through clang against a stand-in for Metal's library (metal_check.h): a check of
    # syntax and types only, since Apple's compiler runs only on Apple's systems.
    for stage in build/msl/*.metal; do
        clang++ -std=c++17 -fsyntax-only -fms-extensions -Wno-unknown-attributes -Wno-ignored-attributes -Wno-parentheses-equality -I build/msl -I src/shader -include metal_check.h -x c++ "$stage" \
            || { echo "MSL FAIL  $stage"; exit 1; }
    done
    echo "$(ls build/msl/*.metal | wc -l) stages of MSL checked" ;;
doom)
    # Doom uses the C library, so this is the one build that links it. linux.c is compiled as for the
    # engine, then its _start is made local so the C library's start-up runs; ports/doom/fz_platform.c
    # hands argc, argv and the environment to linux.c from main. The engine builds are unaffected.
    mkdir -p build/doom
    cc $LINUX_FLAGS -c src/platform/linux.c -o build/doom/linux.o
    objcopy --localize-symbol=_start build/doom/linux.o
    cc $FLAGS -fno-pie -fno-tree-loop-distribute-patterns -c ports/doom/fz_platform.c -o build/doom/fz_platform.o
    for source in ports/doom/doomgeneric/*.c ports/doom/doomgeneric_fzengine.c; do
        cc -O2 -w -fno-pie -DNORMALUNIX -DLINUX -D_DEFAULT_SOURCE -Iports/doom/doomgeneric -c "$source" -o "build/doom/$(basename "$source" .c).o"
    done
    cc -no-pie -o fzdoom build/doom/*.o -lm
    echo "Built fzdoom. Run it with a WAD: ./fzdoom -iwad path/to/doom1.wad (or freedoom1.wad)" ;;
*)
    cc $LINUX_FLAGS -static -o fzengine src/core/engine.c src/platform/linux.c ;;
esac
