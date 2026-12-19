#!/bin/sh
# No C library, no startup files, no dynamic linker: the binary is only our code.
cc -O2 -Wall -Wextra -ffreestanding -nostdlib -static -no-pie -fno-pie \
   -fno-stack-protector -fno-tree-loop-distribute-patterns -fno-asynchronous-unwind-tables \
   -o scratch-engine engine.c
