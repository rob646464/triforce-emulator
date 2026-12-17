# SNES: plan (2026-12-15)

Goal: 100% accurate, then as fast as possible. Same method as the NES: a slow
reference that cannot be wrong where we have the silicon, a fast core compared
with it automatically, and hardware-verified test programs for the rest.

## What can be checked against what

| Part | Ground truth available |
|---|---|
| S-PPU2 (5C78) | own netlist from the traced layer images (snes-ppu-docs), cross-checked transistor by transistor with qmtpro.com visual5c78 |
| S-PPU1 (5C77) | own netlist from the traced layer images (snes-ppu-docs) |
| S-CPU (5A22: 65C816, DMA, HDMA, timers) | none found; test programs |
| S-SMP / S-DSP | none found; test programs |
| Enhancement chips | firmware dumps in the ROM folder: DSP-1, 1B, 2, 3, 4, CX4, ST010, ST011, ST018, SGB, SGB2 |

So "100%" can be proven for the PPUs, but for the CPU and sound side it only
means "passes every known hardware-verified test". That limit has to be stated.

## Steps

1. Import the 5C78 netlist into the existing switch simulator (src/switch).
2. Extract the 5C77 netlist from the layer images; check it by simulation.
3. Fast core: 65C816 + 5A22, SPC700 + S-DSP, PPU1/2, written per master clock.
4. Differential tests PPU netlist vs fast core (as tests/diff_ppu.cpp does now).
5. Test programs: in the ROM folder (Burn-in Test Cartridge, SNSP Aging, Super Famicom Aging, Control Deck Tester, World Class Service Tester, Controller Test Cassette) and public suites. The 64-byte SPC700 boot ROM must be supplied by the user.
6. Enhancement chips: DSP-1..4, SuperFX, SA-1, CX4, S-DD1, SPC7110, OBC1, S-RTC, ST01x.
7. Speed: the techniques that worked on the NES from the start: let the PPU and
   the sound side lag and catch up in bursts (they talk through few registers),
   dot loops specialised per part of the line, profile-guided build.

## ROM set (No-Intro set, not included): 3998 files, about 3700 without an extra chip

## Status (2026-12-15): both PPUs simulate

- `data/5c77.net` 95,023 transistors, `data/5c78.net` 58,746. Rebuild: `tools/ppu_masks.py 5c77|5c78`, then `build_ppu1.sh` / `build_ppu2.sh`.
- Gaps in the drawings, all repaired in `tools/extract_ppu.cpp` (5C77) and `tools/patch_5c78.py` (5C78) with the evidence beside each one. `tools/halfnets.py` and `tools/cmoscheck.py` find such gaps.
- The web netlist of the 5C78 lacks the pull-down of the palette bitline discharge and some other links; do not use it as the reference.
- Simulator rules a CMOS chip needs (`src/switch/chip.cpp`): drive strength decides contention; a load gated by its own drain is weak; a six-transistor RAM cell flips only when one bitline is low and the other high.
- The board needs a video RAM access time (`kAccess`): with zero delay PPU2 latches the next word.
- Board wiring: PPU1's /5MIN is fed by its own /5MOUT, and so is PPU2's. With PPU2's /5MOUT there, sprite data lands one dot off.
- **Mode 1 frame, 3 scrolled backgrounds + 128 sprites: 57,344 of 57,344 pixels equal the plain rendering** (`build/frame.exe 224 s 17`, 7 minutes). All modes: see "Fast PPU against the transistors".
- A sprite with Y = n starts on line n + 1 of the V counter, as documented. An earlier note here said n + 2: that was my extraction error (a carry-in wire at 5923,6651 that the drawing leaves undriven was tied to GND; it belongs to VCC).
- Seven other undriven inputs are still guessed as GND (spare multiplier/scroll-adder bits, sprite tile-base adder); results with several bases agree with the fast PPU.
- A clock and its local inverted copy now switch in the same simulation step (`findPairs()`); before that, flip-flops could lose bits (mode 7 position counter).
- Speed: about 2,500 master clocks/s for both chips. Next speed step: compile the gates to bit-parallel C++.
- Checks: `tests/probe_ppu2.cpp`, `probe_video.cpp`, `probe_mul.cpp`, `probe_regs.cpp`, `probe_obj.cpp`, `frame.cpp` (mode 1 frame against a plain rendering).

The layer masks (`build/5c77`, `build/5c78`, 27 GB) were deleted; the first rebuild step recreates them.

## CPU cores
- `src/core/w65816.h` (65C816) and `src/core/spc700.h` (SPC700): one bus call per cycle, header-only templates.
- `build/cpu65816.exe` / `build/spc700.exe` run SingleStepTests (MIT, in `data/cputests`): registers, memory and every bus cycle. 65C816 0 of 5,080,136 wrong; SPC700 0 of 256,000 wrong. `tests/cpubench.cpp` measures speed.
- Where the 65C816 deliberately differs from the test set (which an emulator made): `(dp,X)` with E=1, DL != 0 and the pointer at the end of a page wraps inside the page, as bsnes and gilyon/snes-tests describe (264 cases not compared); WDM's second cycle is an operand fetch, as in bsnes. Neither source says it was measured on hardware: settle on a console or a die-level model.
- Not covered by these tests: reset, hardware interrupts and their polling moment, WAI wake-up, block moves beyond the length recorded.

## Fast PPU against the transistors
- `tests/diff_ppu.cpp <seed> <mode> <features> <lines>`: the same random scene on both, every half pixel compared. `FULL=1` simulates a whole natural frame first (4-17 minutes); without it the frame is restarted through /EXTSYNC, which cuts the sprite search of line 0 short and shifts priority rotation by one sprite, so sprite-heavy scenes must use `FULL=1`.
- Covered: modes 0-7, windows, colour math, mosaic, 16x16 tiles, sub screen, direct colour, EXTBG in mode 7, pseudo hi-res, sprite interlace, 32/34 sprite limits, priority rotation.
- Found with it and fixed: hi-res colour math of the left half pixel uses the main pixel and settings of the dot before; sprite sizes 6/7 use two size signals at once (extra tiles at the left edge; 8 lines high with sprite interlace for the small size).
- Also found: offset-per-tile in mode 6 steps one BG3 entry per 8-pixel column even when BG3 has 16x16 tiles; mosaic applies to both half pixels in hi-res even at block size 1; at dot -1 the held main colour is the backdrop while the flags (layer, math, sub visible) are real.
- A scene counts only if its picture has 3 or more colours (`COLOURS` line). Runs before 2026-12-16 did not check this: 22 of their 83 "identical" scenes were one flat colour.
- Leftmost half pixel in hi-res / pseudo hi-res (closed 2026-12-16). The dot before the picture is never shown, but colour math of the first half pixel uses it. With fine scroll 0 it consists of: pixels = the last words the sprite reads left on the video memory bus (fixed dots per mode), flip and priority = the background's own map word for column 32, read on the line BEFORE; sprite layer = the sprite pixel of column 1. After its last tile the chip rereads the tiles of list entry 0 until 34 are done, also on lines without sprites (row = 6 bits of line - y, flipped by XOR). Measured by forcing single words on the bus of the simulated chips (`tests/causal/cause.cpp`, `attr.cpp`, `flip.cpp`, `objx.cpp`). Result: 18 recorded scenes (252 lines) and 17 new ones identical.
- Simulator artefact, not hardware: the mosaic latch glitches on line 2 (`tests/probe_mos.cpp`). The test allows for it.
- Screen interlace: 41 of 48 scenes identical, the others were the left edge (then open) or the test shortcut; four with natural frames identical. Overscan: 2 scenes of 239 lines identical.
- Frame timing (`tests/probe_pal.cpp`, both chips): NTSC 262 lines, 263 in field 0 of interlace; PAL 312 / 313; NTSC line 240 of field 1 without interlace has 1360 clocks; PAL line 311 of field 1 with interlace 1368. VBLANK pin at line 225, 240 with overscan. The console code agrees.
- Not covered: register writes inside a line except `probe_fetch`, range/time-over flags, EXTBG outside mode 7 (feeds video memory bus bytes to BG2; not modelled). Hi-res output sits half a dot left of normal output on the chip; the frame buffer does not show that.

## Console (`src/core/snes.h`, `apu.h`, `sdsp.h`)
- 5A22 memory map, DMA/HDMA, timers, multiplier, auto joypad; S-DSP + timers. Timing follows public documentation and my knowledge of bsnes, not a netlist (none exists).
- `tests/massboot.cpp` runs the whole cartridge folder with button presses. 2026-12-16 with the cartridge chips: of 3,998 files 3,957 show a picture (3,857 before), none that worked before got worse (`build/mass5.txt`; the SA-1 demo was fixed and checked on its own afterwards). The other 41: pirate carts with unknown protection, cheat devices, broken betas, Sufami Turbo, XBAND, SFC Box, PowerFest/Campus Challenge, BS-X, and the DSP-3/DSP-4 games. Showing a picture is not proof of correctness: ST010/ST011/ST018 games and Super Game Boy count as "ok" although their chip is missing.
- Nintendo's Burn-in cartridge: all 19 tests PASS. Control Deck Tester page 1: all pass, with 8 KB RAM at 80:8000 that the real cartridge must have had (its test writes and reads there). Page 2 needs a factory rig at $21C0-$21CB; its PASS/FAIL mean nothing here.
- SPC700 port reads sample halfway through the cycle (Kishin Douji Zenki needs it; bsnes documents the same).
- Sound phase at power-on is a free parameter (`apuPhase`). Wolverine - Adamantium Rage (USA) hangs at 3 of 64 phases and in the library run: two separate port writes ($2140, $2141) about 106 clocks apart against one 16-bit read. Looks like a bug in the game, but not confirmed on a console.
- S-DSP: `tests/sdsp.cpp`, 16 self-made checks (interpolation table, all 31 envelope rates, exponential decrease, release, noise period, sample decoding, echo spacing), all pass. Expected values come from public documentation, NOT from hardware recordings.
- Automatic joypad read: 4224 clocks (documented): latch line high 256, pause 128, then a bit every 256 (pulse widths from the pads' documented signals, not measured). It moves the pads' own registers, so a manual read afterwards returns 1s (Panic Bomber W), and extra clocks while the line is high do nothing (Serie A - Ace Striker reads $4016 there). Pad register before the first latch: "no buttons" (undefined on hardware; a few games time their sound by it).
- Controllers (`Snes::plug`): pad, mouse, five-player adapter, Super Scope, Justifier. `tests/padram.cpp`: all five pads arrive in the RAM of seven adapter games. Guns latch the beam position at x + 24 dots: +-3 dots, not measured.

## Cartridge chips (`src/core/chip.h` interface)
None of these was checked against hardware or a netlist. Sources: public documentation and knowledge of bsnes and published reverse engineering. "Checked" means: game started, pictures looked at.
- `gsu.h` Super FX 1/2, `sa1.h` SA-1: own processors, all 58 + 50 files looked at. Extra cost per Super FX RAM load is from memory.
- `chips.h`: S-DD1 (Star Ocean opening, a Street Fighter Alpha 2 fight), SPC7110 + RTC-4513 (the chip check program inside the three games reports ALL OK in modes 1 and 2; all three reach the game), OBC1 (Metal Combat title only; needs a Super Scope to play), S-RTC (Daikaijuu Monogatari II clock page). Decompression is instant, the real chips take time. Clocks run on emulated time from a fixed date.
- `cx4.h`: runs the game's own Cx4 program. The constant ROM is computed; all 1,024 words equal the dump (`tests/cx4rom.cpp`). Cache loading time approximate. Mega Man X2/X3 play.
- `necdsp.h`: DSP-1, 1B, 2, 3, 4, ST010, ST011 run their real programs; `st018.h` runs the ARM program of the ST018. Programs are taken from the folder of the game ("... (Enhancement Chip).bin"), `data/`, or the folders in `Cart::folders`. `dsp.h` (by function) is only the fallback. DSP-1B: 41,139 commands against the function version, only small rounding differences.
- `sgb.h`, `gbcart.h`, `gbapu.h`: Super Game Boy 1/2 with their real boot ROMs, Game Boy cartridge in the slot. `bsx.h`: BS-X with its BIOS and memory pack; no satellite.
- Not done: PowerFest 94 and Campus Challenge boards, Sufami Turbo, XBAND, SFC Box, pirate protections.

- 2026-12-16, final code: 160 sprite-free scenes (10 lines, shortcut): 153 identical, 59 scenes flat; 3 of the 7 others are the line 1 shortcut artefact, 4 the left-edge gap. 48 sprite scenes (natural frames): 46 identical, 14 flat, 2 left-edge gap.

## Next
- N64.

## Speed (2026-12-16)
Rule: a speed change must give the same hash of every frame and every sound sample.
- `src/core/ppu.h` draws whole pieces of a line, layer by layer (AVX2 where it matters), instead of dot by dot. The old dot-by-dot version, the one compared with the netlists, is kept in `tests/ref/ppu_dot.h`; `tests/diff_line.cpp` compares both on random scenes with writes in mid line. Planted errors are caught.
- `Snes::loopEnd()`: short waiting loops that change nothing are skipped in whole passes up to the next event of the line; same for WAI and STP. `noSkip` turns it off.
- One clock instead of four, DMA check only when due, one divider for the sound timers, SA-1 counters updated only when read.
- `scripts/pgo.sh <source> <exe>`: profile-guided build, trained on `scripts/train.lst`. `scripts/check.sh <tag>`: random scenes + 34 games against `scripts/gold_ref.txt` + speed.
- One core, 1,500 frames, before -> after with profile: Super Mario World 420 -> 1,325 fps, Zelda 600 -> 1,364, Mario Kart 380 -> 1,344, Donkey Kong Country 464 -> 1,113, Mega Man X2 384 -> 913, Star Fox 413 -> 748, Mario RPG 333 -> 720.
- Whole library, 900 frames each, old build against new (`build/all_old.txt`, `build/all_new.txt`): 3,996 of 3,996 loadable files identical in every frame and sound sample; 827 s -> 314 s on 14 threads.

## Hardware test programs (2026-12-16)
Downloaded with the user's approval into `hwtests/`: PeterLemon/SNES (GitHub), gilyon/snes-tests v1.4 (GitHub release), blargg's SPC/DSP tests (gitlab.com/higan/snes-test-roms, folder blargg-spc-6).
- blargg: spc_dsp6, spc_smp, spc_timer, spc_mem_access_times: all PASSED. gilyon: cputest-full (0649), cputest-basic, spctest: Success. All on the first run.
- PeterLemon: `scripts/plemon.py` compares each ROM with the picture in the repository (115 of 150 identical as is), `build/fine.py` compares every frame, with buttons. The pictures are screenshots, some from emulators of 2014 and some older than the ROM: InterlaceFont, the three PlotPixel 256x192 (ROM asks for 19 blank lines, picture has 17); InterlaceMoogle and LZ77WRAMGFX show the original drawing (2404 colours). MosaicMode5's picture has blocks half as wide as the chip makes them (check with `FULL=1 diff_ppu <seed> 5 04`).
- Not supported: MSU-1 (not a Nintendo chip), XBAND keyboard.
- Fixed because of them: (1) reset button (`Snes::reset`, `run -b N`): registers kept except 2100 bit 7 (set) and 2133 bits 0, 2, 6, 7 (cleared), from both netlists (`tests/probe_reset*.cpp`); CPUMSC relies on it. (2) Sprites: search and tile fetch now follow the beam (`tests/probe_fetch.cpp`: sprite i at dot 2i, tile k at dots 274+2k/275+2k, a write counts from the next dot; blanking stops both but the sequence goes on). Before, HDMA writes to 2101 came one line late: StarWars line 128, a black line and a garbage line in Mega lo Mania's intro.
- Library, 900 frames: 10 of 3,998 files changed, all on single lines where 2100/2101 change.
- Assumed, not measured: /PAWR is low for the last 4 clocks of a DMA byte; what a sprite tile holds when blanking falls into its fetch (empty here); OAM writes during the search.
- Netlist check after the sprite change, natural frames: 18 scenes with sprites, windows, colour math (modes 1, 3, 7) and 5 with mosaic in mode 5 (sprites on the sub screen): every half pixel identical. They hold no register writes inside a line; that part rests on `probe_fetch` and StarWars.

## Save states and window (2026-12-16)
- `Snes::saveState/loadState`: 28 games (one per chip and more), saved and loaded every 37 and every 3 frames: every frame and sample identical (`scripts/states.py`). `kStateVersion` goes up when a member changes meaning.
- `src/frontend`: window, menus, library, 5 controllers, mouse, guns, 10 state slots, region, composite/RGB picture. Build: `scripts/window.sh`; pictures of it: `scripts/winshot.ps1`. The composite picture is modelled from public data, not a netlist. Not tested by hand: real gamepads, sound by ear, controls dialog, folder import, drag and drop.
- The Super FX's own memory is not saved as battery memory (cartridge types 13, 14).

## Final check of the SNES part (2026-12-16)
- `build/all_fin2.txt` is the new library reference (900 frames; `build/golden_f.exe build/all.lst 900 22`), `scripts/gold_ref.txt` the new short one. Before the joypad timing change 31 files differed from `all_spr.txt`, all explained (real chip programs, left edge, Serie A); after it 874, because games wait for the end of the read.
- `build/massboot.exe`, 1,500 frames: 3,962 of 3,998 show a picture, none worse than before.
- blargg (4) and gilyon (3) all pass; PeterLemon 115 pictures equal, as before.
- Speed, same compiler settings, alternating runs: no difference to the versions before save states and the edge fix (Super Mario World 1,250-1,300 fps, Star Fox 730, Mario RPG 720).
