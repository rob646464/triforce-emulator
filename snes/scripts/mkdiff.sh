#!/bin/bash
mkdir -p build
clang++ -O3 -march=native -std=c++20 -w -fno-access-control tests/diff_ppu.cpp src/switch/chip.cpp -o build/diff_si.exe
