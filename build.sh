#!/usr/bin/env bash
# Cross-compile Mart.exe from Linux with MinGW-w64.
# (On Windows with MSYS2 / MinGW the same g++ line works: drop the x86_64-w64-mingw32- prefix.)
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
PFX=x86_64-w64-mingw32
${PFX}-windres mart.rc -O coff -o build/mart_res.o
${PFX}-g++ -std=c++17 -O2 -Wall -Wextra -mwindows -static -static-libgcc -static-libstdc++ \
    src/main.cpp build/mart_res.o -o build/Mart.exe -luser32 -lgdi32 -lshell32 -lwinmm
${PFX}-strip build/Mart.exe
ls -la build/Mart.exe
