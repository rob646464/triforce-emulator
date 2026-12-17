#!/bin/bash
# Regenerate the PGO profile for the transistor-level simulator and build an
# optimized tree with it.
#   tools/sw_pgo.sh <boot.state> [cpu_cycles] [build_dir]
# Defaults: 3000 CPU cycles of training, build dir build/sim. Run from the repo
# root with the llvm-mingw clang on PATH. Steps:
#   1. configure <build_dir>/pgo-gen with -DSW_PGO=GEN and build switch_bench
#   2. run it from <boot.state> (training workload: menu / rendering frames)
#   3. llvm-profdata merge -> <build_dir>/sw.profdata
#   4. reconfigure <build_dir> with -DSW_PGO=<that file> and build tl_page tl_run
# Rerun after any change to src/switch or src/tlnes (a stale profile is safe,
# only less effective). PGO never changes results.
set -e
STATE=${1:?usage: tools/sw_pgo.sh <boot.state> [cpu_cycles] [build_dir]}
CYC=${2:-3000}; OUT=${3:-build/sim}
ROOT=$(pwd -W 2>/dev/null || pwd)
G=$OUT/pgo-gen
cmake -S . -B "$G" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSW_PGO=GEN > /dev/null
ninja -C "$G" switch_bench
rm -f "$G"/*.profraw
LLVM_PROFILE_FILE="$G/sw-%p.profraw" "$G/switch_bench.exe" roms/AccuracyCoin.nes "$STATE" "$CYC"
llvm-profdata merge -o "$OUT/sw.profdata" "$G"/*.profraw
rm -rf "$G"
cmake -S . -B "$OUT" -DSW_PGO="$ROOT/$OUT/sw.profdata" > /dev/null
ninja -C "$OUT" tl_page tl_run switch_bench
echo "built $OUT with PGO profile $OUT/sw.profdata"
