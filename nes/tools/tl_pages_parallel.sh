#!/bin/bash
# Run AccuracyCoin pages on the transistor-level NES as independent processes,
# at most J at a time, each starting from the same menu savestate.
#   tools/tl_pages_parallel.sh [-j J] [-e tl_page.exe] [-m max_frames] <boot.state> <outdir> [pages...]
# Defaults: exe = build/sim/tl_page.exe, all 22 pages. Run from the repo root.
# Default J: the number of physical P-cores (8 on the i9-12900KS), or $TL_JOBS.
# Measured 2026-12-09 (switch_bench, menu.state): 1/2/4 concurrent jobs run at
# 100/99/97% of single-job speed each, so the simulator is not memory-bandwidth
# bound at that scale; going past the physical P-core count puts two jobs on one
# core (SMT) or on E-cores, which roughly halves each of them. Lower J when the
# machine is busy with other work.
# Writes <outdir>/pageN.log per page, then results.txt (RESULT lines) and a summary.
set -u
J=${TL_JOBS:-8}; EXE=build/sim/tl_page.exe; MAXF=""
while getopts "j:e:m:" o; do
  case $o in j) J=$OPTARG ;; e) EXE=$OPTARG ;; m) MAXF="--max-frames $OPTARG" ;; *) exit 2 ;; esac
done
shift $((OPTIND - 1))
[ $# -ge 2 ] || { echo "usage: $0 [-j J] [-e exe] [-m max_frames] <boot.state> <outdir> [pages...]"; exit 2; }
STATE=$1; OUT=$2; shift 2
PAGES=${@:-$(seq 0 21)}
mkdir -p "$OUT"
running=0
for p in $PAGES; do
  if [ "$running" -ge "$J" ]; then wait -n; running=$((running - 1)); fi
  echo "start page $p"
  "$EXE" roms/AccuracyCoin.nes "$STATE" "$p" $MAXF --out "$OUT/page$p" > "$OUT/page$p.log" 2>&1 &
  running=$((running + 1))
done
wait
grep -h "^RESULT" "$OUT"/page*.log | sort -k3n > "$OUT/results.txt"
grep -h "^SUMMARY" "$OUT"/page*.log | sort -k3n
awk '$0 ~ /^RESULT/ && $0 !~ /DRAW/ {t++; if ($0 ~ / PASS /) p++} END {printf "TOTAL: %d/%d passed\n", p, t}' "$OUT/results.txt"
