#!/bin/sh
# Runs mass_boot over the user's NES and FDS sets.
#   tools/mass_boot_all.sh <exe> <outdir> [threads]
EXE=$1; OUT=$2; T=${3:-6}
NES="roms/NES"
FDS="roms/Nintendo - Family Computer Disk System (FDS) (20220720-111152) [unheadered]"
"$EXE" --threads $T --out "$OUT" --name nes "$NES" > "$OUT.nes.log" 2>&1
"$EXE" --threads $T --out "$OUT" --name fds "$FDS" > "$OUT.fds.log" 2>&1
