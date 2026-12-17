#!/bin/sh
# Build the PPU differential test (fast PPU + netlist harness).
cd "$(dirname "$0")/.." || exit 1
clang++ -O2 -std=c++20 -o build/${OUT:-diff_ppu}.exe tests/diff_ppu.cpp tests/ppu_fast_shim.cpp src/fast/ppu2c02.cpp src/switch/chip.cpp src/common/cart.cpp
