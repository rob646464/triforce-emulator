#!/bin/bash
# Regenerates tools/pgo/fastcore.profdata, the execution profile that the fast
# core is optimized with (about 1.3x faster; results are identical either way).
#   tools/core_pgo.sh <clang++> <rom> [rom...]
# Run it after larger changes to src/fast, with a few games on different mappers.
set -e
cd "$(dirname "$0")/.."; CXX=$1; shift
T=build/pgo_tmp; mkdir -p $T tools/pgo
"$CXX" -std=c++20 -O3 -march=native -DNDEBUG -fprofile-instr-generate -static src/tools/core_hash.cpp src/fast/*.cpp src/common/*.cpp -o $T/gen.exe
i=0; for r in "$@"; do
  # as in the app (the PPU runs in bursts), plus a short traced run for the per-cycle path
  LLVM_PROFILE_FILE=$T/$i.profraw $T/gen.exe "$r" 400 --align $((i % 4)) --no-hook
  LLVM_PROFILE_FILE=$T/${i}h.profraw $T/gen.exe "$r" 100 --align $((i % 4)); i=$((i + 1))
done
"$(dirname "$CXX")/llvm-profdata" merge -o tools/pgo/fastcore.profdata $T/*.profraw
rm -r $T
