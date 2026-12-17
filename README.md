# Triforce Emulator

**Aiming to be the most accurate NES, SNES and N64 emulator to date.**

That is the goal, not a claim already proven. What sets the project apart is how accuracy is checked: where the real chips have been traced, the emulator is compared with a simulation of their actual transistors, not just with other emulators.

| System | Status |
|---|---|
| NES / Famicom / Famicom Disk System | Playable |
| SNES / Super Famicom (with Super Game Boy and BS-X) | Playable |
| Nintendo 64 | Planned. No code yet |

## How it works

Each console has two versions of its core:

1. **A transistor-level reference.** The chips' netlists run switch by switch. It is thousands of times too slow to play, but it behaves like the traced silicon.
2. **A fast core** for playing, compared with the reference automatically, down to the single dot or half pixel.

| Part | Checked against |
|---|---|
| NES CPU + sound (2A03), picture chip (2C02) | Transistor netlists |
| SNES picture chips (S-PPU1 5C77, S-PPU2 5C78) | Transistor netlists, extracted from traced layer images |
| SNES CPU, sound, cartridge chips | Test programs and public documentation; no netlists exist |
| PAL/Dendy NES chips, disk system, cartridge boards, VRC7 sound | Test programs and public documentation |

## NES: checks passed

Test programs re-run on 2026-12-16 with this source; library and simulator runs are from 2026-12-15/16.

| Check | Result |
|---|---|
| [AccuracyCoin](https://github.com/100thCoin/AccuracyCoin), transistor-level simulation | **147 / 147** |
| AccuracyCoin, fast core | **147 / 147** at CPU/PPU clock alignments 0, 1 and 2; 142 / 147 at alignment 3, where the simulated chips fail the same five tests |
| CPU instructions: `instr_test-v3`, `instr_test-v5`, `nes_instr_test`, `blargg_nes_cpu_test5`, `instr_misc` | All pass |
| CPU timing: `instr_timing`, `cpu_timing_test6`, `branch_timing_tests` | All pass |
| `cpu_interrupts_v2`, `cpu_reset`, `cpu_dummy_reads`, `cpu_exec_space` | All pass |
| Picture: `ppu_vbl_nmi`, `vbl_nmi_timing`, `ppu_open_bus`, `ppu_read_buffer` | All pass |
| Sprites: `sprite_hit_tests`, `sprite_overflow_tests` | All pass |
| Sound: `apu_test`, `apu_reset`, `blargg_apu_2005` | All pass |
| DMA: `sprdma_and_dmc_dma` | All pass |
| Sound on a PAL console: `pal_apu_tests` | 9 of 10 pass |
| Fast core against the simulated 2A03 + 2C02, cycle by cycle: 3 programs at all 4 clock alignments, 900,000 CPU cycles each | Every address, data byte and read/write identical in all 12 runs. Pictures identical from frame 4 to frame 30. Before that: frame 1 shows a different power-on colour, and 2 to 8 single pixels differ in frame 2 or 3 of 9 of the runs |
| Disk system, cartridge board, Zapper and controller self-tests | All pass |
| Speed optimisations: 1,024 fingerprints of picture and sound, before and after | All identical |
| Commercial and homebrew library, started and watched automatically | 3,820 of 3,915 dumps run normally in an automatic run without button presses; 62 showed a still picture (some only wait for a button), 18 stayed blank, 15 hung |
| PAL and Dendy games on their own console timing | 448 of 454 run normally |

**Known failures**

- In the comparison with the simulated chips, the top-left 2 to 8 pixels have a different colour in one start-up frame. Not explained yet.
- `mmc3_test` 4 (scanline timing) passes at clock alignment 3 only.
- `oam_read`, `oam_stress` and `cpu_dummy_writes_oam` pass at some alignments and fail at others. The author of `oam_stress` documents that a real NTSC console also passes at only one of four.
- The tests for different MMC3 revisions contradict each other, so the ones for the revisions not emulated (`MMC3_rev_A`, `MMC3_alt`, `MMC6`) fail.

## SNES: checks passed

| Check | Result |
|---|---|
| Full mode 1 frame, 3 backgrounds and 128 sprites, simulated chips against a plain rendering | 57,344 of 57,344 pixels equal |
| Fast picture core against both PPU netlists, every half pixel, random scenes in modes 0-7 with windows, colour math, mosaic and hi-res, no sprites | 153 of 160 scenes identical (59 of the 160 were a single flat colour). The other 7: 3 from a shortcut in the test, 4 from the left edge, fixed afterwards |
| The same with sprites, whole natural frames | 46 of 48 identical (14 flat); the other 2 from the left edge, fixed afterwards. A further 23 of 23 identical |
| Left edge in hi-res, after the fix | 18 recorded and 17 new scenes identical |
| Overscan | 2 scenes of 239 lines identical |
| Interlace | 41 of 48 identical; the other 7 from the left edge (since fixed) or the test shortcut |
| Field timing against the netlists: NTSC, PAL, interlace, overscan | Same line counts, line lengths and vertical blank |
| [SingleStepTests](https://github.com/SingleStepTests) 65C816, every bus cycle | **0 of 5,080,136 wrong** (264 further cases not compared: the emulator deliberately follows bsnes and gilyon's tests there, which disagree with this set) |
| SingleStepTests SPC700 | **0 of 256,000 wrong** |
| [gilyon/snes-tests](https://github.com/gilyon/snes-tests): `cputest-basic`, `cputest-full`, `spctest` | All pass |
| blargg's `spc_dsp6`, `spc_smp`, `spc_timer`, `spc_mem_access_times` | All pass |
| Nintendo's Burn-in Test Cartridge | All 19 tests pass |
| [PeterLemon/SNES](https://github.com/PeterLemon/SNES) picture tests | 115 of 150 equal the reference picture exactly. Many of those pictures are older than the program or come from other emulators |
| Nintendo's Control Deck Tester, page 1 | All pass (page 2 needs a factory rig) |
| SPC7110 chip check built into its three games | All OK in modes 1 and 2 |
| DSP-1B running its real program against a version written by function | 41,139 commands, only small rounding differences |
| Sound chip: 16 self-made checks of envelopes, noise, decoding and echo | All pass (expected values from documentation, not hardware) |
| Five-player adapter | All five pads arrive in seven games |
| Cx4 constant table against the dumped chip | 1,024 of 1,024 |
| Save states: 28 games, saved and reloaded every 3 and every 37 frames | Every frame and sound sample identical |
| Speed optimisations: every frame and sound sample of the library, before and after | 3,996 of 3,996 loadable files identical |
| Library, started and played automatically | 3,962 of 3,998 dumps show a picture; the rest are mostly pirate cartridges, cheat devices and broken betas |

Cartridge chips: Super FX, SA-1, S-DD1, SPC7110, OBC1, S-RTC, Cx4, DSP-1 to DSP-4, ST010, ST011, ST018. These, unlike the picture chips, have **not** been checked against hardware.

**Not done:** Sufami Turbo, XBAND, SFC Box, the PowerFest 94 and Campus Challenge boards, pirate protections, MSU-1, EXTBG outside mode 7. Gun aim is within about 3 dots, not measured. Register writes in the middle of a line are only partly checked against the netlists. More detail: [snes/NOTES.md](snes/NOTES.md).

A picture on the screen does not prove that a game is emulated perfectly, so the library runs are the weakest evidence here.

## Features

- Windows programs with a game library, composite/RGB television picture, gamepads and keyboard
- NES: Famicom Disk System, Zapper with the mouse, NTSC, PAL and Dendy
- SNES: ten save-state slots, mouse, five-player adapter, Super Scope, Justifier, Super Game Boy, BS-X (no satellite broadcasts)
- Not yet tried by hand: real gamepads on the SNES side and sound by ear
- Speed on the development PC, one core: SNES games about 720-1,300 frames per second (Super Mario RPG to Super Mario World)

## Building

Windows, with [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw) (clang++), CMake and Ninja on the path. `-march` settings expect a CPU with AVX2.

```sh
# NES -> nes/build/cm/nes.exe
cd nes && cmake -S . -B build/cm -G Ninja && cmake --build build/cm

# SNES -> snes/build/window/snes.exe (Git Bash)
cd snes && bash scripts/window.sh
```

## Files you must supply

No games, BIOS files, chip programs or test programs are included. Use dumps of your own hardware:

- Famicom Disk System: `bios/disksys.rom` next to `nes.exe`
- SNES: `data/spc700.rom` (64-byte sound boot program) next to `snes.exe`
- SNES games with DSP, ST or Super Game Boy chips: the chip's program next to the game, named `... (Enhancement Chip).bin`, or in `data/`

Some test scripts expect games in `roms/`.

## Credits

- NES netlists: [Visual 2A03 and Visual 2C02](https://www.qmtpro.com/~nes/chipimages/) by Quietust and contributors, based on [Visual6502](http://www.visual6502.org/). The switch simulator follows their `chipsim.js` (Copyright (c) 2010 Brian Silverman, Barry Silverman; MIT).
- SNES PPU layer tracings: [snes-ppu-docs](https://github.com/SCSR-is-too-short-username/snes-ppu-docs); 5C78 cross-check with Quietust's Visual 5C78
- Test programs: 100thCoin, blargg, Bisqwit, gilyon, PeterLemon, SingleStepTests and the NESdev community
- Documentation: [NESdev](https://www.nesdev.org/), fullsnes, bsnes, andete/ym2413 and others
- Game lists: [libretro-database](https://github.com/libretro/libretro-database) (No-Intro names) and Wikipedia
- Written with Claude Code

No licence has been chosen for this project yet. The netlists in `nes/data` and `snes/data` derive from the work credited above and stay subject to its authors' terms.

Not affiliated with Nintendo. NES, SNES and Nintendo 64 are trademarks of Nintendo.
