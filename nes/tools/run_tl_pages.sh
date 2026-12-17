#!/bin/bash
# Run every AccuracyCoin page on the transistor-level NES in parallel.
# usage: tools/run_tl_pages.sh <boot.state> <outdir> [pages...]
set -u
STATE=$1; OUT=$2; shift 2
PAGES=${@:-$(seq 0 21)}
mkdir -p "$OUT"
for p in $PAGES; do
  ./build/cm/tl_page.exe roms/AccuracyCoin.nes "$STATE" "$p" --out "$OUT/page$p" > "$OUT/page$p.log" 2>&1 &
done
wait
grep -h "^RESULT" "$OUT"/page*.log | sort -k3n > "$OUT/results.txt"
grep -h "^SUMMARY" "$OUT"/page*.log | sort -k3n
awk '$0 ~ /^RESULT/ && $0 !~ /DRAW/ {t++; if ($0 ~ / PASS /) p++} END {printf "TOTAL: %d/%d passed\n", p, t}' "$OUT/results.txt"
