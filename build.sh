#!/bin/sh
# ./build.sh          software engine: no C library, no startup files, no dynamic linker
# ./build.sh gpu      adds Vulkan and OpenGL; the only outside symbols are driver entry points
# ./build.sh windows  DX12 build (scratch-engine-dx12.exe); needs lld-link (sudo apt install lld)
# ./build.sh macos    Metal build, compiled only: linking and running it needs a Mac
# ./build.sh test     crate physics and shader compiler checks
set -e
FLAGS="-O2 -Wall -Wextra -ffreestanding -fno-stack-protector"
LINUX_FLAGS="$FLAGS -nostdlib -fno-pie -no-pie -fno-tree-loop-distribute-patterns -fno-asynchronous-unwind-tables"

case "$1" in
gpu)
    cc $LINUX_FLAGS -DGPU_BACKENDS -o scratch-engine-gpu engine.c linux.c vulkan.c opengl.c loaders.c bvh.c physics.c shader.c glsl.c spirv.c vkgl.c viewer.c audio.c demo.c \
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
    for source in engine windows d3d12; do
        clang --target=x86_64-pc-windows-msvc $FLAGS -DD3D12_BACKEND -c $source.c -o build/windows/$source.o
    done
    lld-link /nologo /entry:start /subsystem:console /nodefaultlib /out:scratch-engine-dx12.exe \
        build/windows/engine.o build/windows/windows.o build/windows/d3d12.o \
        build/windows/kernel32.lib build/windows/d3d12.lib ;;
macos)
    mkdir -p build/macos
    for source in engine macos metal shader glsl msl; do
        clang --target=arm64-apple-macos13 $FLAGS -DMETAL_BACKEND -c $source.c -o build/macos/$source.o
    done
    echo "Compiled build/macos/*.o. Link on a Mac with: cc build/macos/*.o -framework Metal -lobjc -o scratch-engine-metal" ;;
test)
    mkdir -p build/msl
    rm -f build/msl/*.metal   # this run's stages only, not ones since renamed
    : > build/msl/metal_stdlib   # the real one is Apple's; metal_check.h stands in
    cc -O2 -Wall -Wextra -ffreestanding -o build/physics-test physics_test.c physics.c -lm && build/physics-test
    cc -O2 -Wall -Wextra -ffreestanding -o build/shader-test shader_test.c shader.c glsl.c msl.c && build/shader-test
    # Every stage's MSL through clang against a stand-in for Metal's library (metal_check.h): a check of
    # syntax and types only, since Apple's compiler runs only on Apple's systems.
    for stage in build/msl/*.metal; do
        clang++ -std=c++17 -fsyntax-only -fms-extensions -Wno-unknown-attributes -Wno-ignored-attributes -Wno-parentheses-equality -I build/msl -include metal_check.h -x c++ "$stage" \
            || { echo "MSL FAIL  $stage"; exit 1; }
    done
    echo "$(ls build/msl/*.metal | wc -l) stages of MSL checked" ;;
*)
    cc $LINUX_FLAGS -static -o scratch-engine engine.c linux.c ;;
esac
