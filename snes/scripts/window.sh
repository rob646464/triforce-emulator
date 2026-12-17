#!/bin/bash
# scripts/window.sh [out.exe]: the window (with the core profile of scripts/pgo.sh when there is one)
set -e; mkdir -p build; O=${1:-build/window/snes.exe}; mkdir -p build/window/data; cp -n data/spc700.rom build/window/data/ 2>/dev/null || true
P=""; [ -f scripts/snes.profdata ] && P="-fprofile-use=scripts/snes.profdata"
clang++ -O3 -march=x86-64-v3 -std=c++20 -w -flto $P -municode -mwindows -static src/frontend/*.cpp src/video/*.cpp -o "$O" -lgdi32 -lgdiplus -lwinmm -lcomdlg32 -luser32 -lshell32 -lole32 -luuid -lcomctl32 -ldinput8 -ldxguid
