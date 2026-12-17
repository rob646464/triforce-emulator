#!/bin/bash
# scripts/check.sh <tag>: random scenes, all games identical, speed
mkdir -p build
clang++ -O2 -march=native -std=c++20 -w tests/diff_line.cpp -o build/diff_line.exe && build/diff_line.exe 0 3000 | cut -d'|' -f1
clang++ -O2 -march=native -std=c++20 -w $X tests/golden.cpp -o build/golden_$1.exe && build/golden_$1.exe scripts/gold.lst 2400 12 > build/gold_new.txt; diff <(grep -v ^total scripts/gold_ref.txt | cut -c1-34) <(grep -v ^total build/gold_new.txt| cut -c1-34) && echo "all games identical"; build/golden_$1.exe scripts/gold8.lst 1500 1 | cut -c35-
