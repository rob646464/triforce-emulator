#!/bin/bash
# scripts/pgo.sh <source.cpp> <out.exe>: compile with a profile from the training games (scripts/train.lst)
set -e; mkdir -p build
F="-O3 -march=native -std=c++20 -w -flto"
rm -f build/pgo_raw_0.profraw; clang++ $F -fprofile-generate tests/golden.cpp -o build/golden_gen.exe
LLVM_PROFILE_FILE=build/pgo_raw_0.profraw build/golden_gen.exe scripts/train.lst 1500 1 > /dev/null
llvm-profdata merge -o scripts/snes.profdata build/pgo_raw_0.profraw
clang++ $F -fprofile-use=scripts/snes.profdata "$1" -o "$2"
