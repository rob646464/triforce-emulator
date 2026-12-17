#!/bin/bash
# Builds build/sim/switch_equiv.exe: the current tl::Board on the current
# sw::Chip versus the same board source on the frozen reference engine
# (tests/switch_base, namespace sw_base). The board source is copied fresh
# and compiled a second time with sw->sw_base, tl->tl_base.
set -e
ROOT=$(cd "$(dirname "$0")/.." && (pwd -W 2>/dev/null || pwd))
cd "$ROOT"
# needs an LLVM-MinGW clang++ on PATH
OUT=${OUT:-build/sim}
E=$OUT/eqsrc
rm -rf "$E"; mkdir -p "$E/tlnes" "$E/switch" "$E/common"
cp src/tlnes/board.h src/tlnes/board.cpp "$E/tlnes/"
echo "#pragma once
#include \"$ROOT/tests/switch_base/chip_base.h\"" > "$E/switch/chip.h"
for h in src/common/*.h; do echo "#pragma once
#include \"$ROOT/$h\"" > "$E/common/$(basename $h)"; done
F="-std=c++20 -O3 -march=native -DNDEBUG ${EXTRA:-}"
pids=()
clang++ $F -c "$E/tlnes/board.cpp" -Dsw=sw_base -Dtl=tl_base -o "$E/board_base.o" & pids+=($!)
clang++ $F -c tests/switch_base/chip_base.cpp -o "$E/chip_base.o" & pids+=($!)
clang++ $F -c src/tlnes/board.cpp -o "$E/board.o" & pids+=($!)
clang++ $F -c src/switch/chip.cpp -o "$E/chip.o" & pids+=($!)
clang++ $F -c src/common/cart.cpp -o "$E/cart.o" & pids+=($!)
clang++ $F -c tests/switch_equiv.cpp -I"$E/.." -o "$E/main.o" & pids+=($!)
for p in "${pids[@]}"; do wait $p; done
clang++ $F "$E"/*.o -o "$OUT/switch_equiv.exe"
echo built "$OUT/switch_equiv.exe"
