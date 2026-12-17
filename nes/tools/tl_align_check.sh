#!/bin/bash
# Compare the transistor board with the fast core, cycle by cycle and pixel by
# pixel, at all four CPU/PPU alignments. Run from the repo root.
#   tools/tl_align_check.sh <tl_lockstep.exe> [rom] [cpu_cycles]
EXE=${1:?usage: tools/tl_align_check.sh <tl_lockstep.exe> [rom] [cycles]}; ROM=${2:-roms/AccuracyCoin.nes}; N=${3:-1200000}
run() { r=$("$EXE" "$ROM" "$N" --tl-align $1 --fast-align $2 $3 2>/dev/null | grep -E "^DIVERGENCE|^OK:"); echo "alignment $2: $r"; }
run 0 0 & run 11 1 & run 10 2 & run 9 3 & wait
