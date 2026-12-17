// Cartridge image loading (iNES / NES 2.0 / FDS) shared by both cores.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace common {

enum class Mirroring { Horizontal, Vertical, SingleA, SingleB, FourScreen };

struct Cart {
    std::vector<uint8_t> prg, chr;
    bool chrRam = false;
    int mapper = 0;
    int submapper = 0;
    Mirroring mirroring = Mirroring::Horizontal;
    bool battery = false;
    uint32_t prgRamSize = 8192;
    uint32_t chrRamSize = 0;
    uint8_t header[16] = {};   // raw iNES header (for board details the fields above lose)
    bool nes2 = false;
    uint32_t prgNvramSize = 0;     // NES 2.0: battery-backed part of prgRamSize
    uint32_t chrNvramSize = 0;
    int consoleType = 0;           // NES 2.0 byte 13 low nibble when byte 7 bits 0-1 == 3 (VT01/VT02...)
    std::vector<uint8_t> trainer;  // 512 bytes for $7000-$71FF, if present
    std::vector<uint8_t> misc;     // NES 2.0 miscellaneous ROM(s) after CHR-ROM
    uint32_t crc32 = 0;            // CRC32 of PRG+CHR (No-Intro style, header excluded)

    // FDS: raw disk sides (65500 bytes each, fwNES header stripped)
    bool isFds = false;
    std::vector<std::vector<uint8_t>> fdsSides;

    bool load(const std::string& path, std::string* err);
};

uint32_t crc32Of(const uint8_t* p, size_t n, uint32_t crc = 0);

} // namespace common
