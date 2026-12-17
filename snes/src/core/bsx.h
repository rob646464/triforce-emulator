// Satellaview (BS-X): the cartridge (1 MB BIOS ROM, MCC memory controller, 512 KB PSRAM, 32 KB battery RAM), the flash
// memory pack in its slot, and the registers of the receiver under the console. The broadcasts ended in 2000: the receiver
// here finds no programme data, only the time signal.
// No netlist exists: registers after fullsnes and bsnes, flash commands after the Sharp LH28F800 family.
#pragma once
#include "chip.h"
#include <cstring>
#include <string>
#include <vector>
namespace snes {
struct Bsx final : Chip {
    std::vector<u8>&rom, &ram; std::vector<u8> psram = std::vector<u8>(0x80000, 0xff), pack; bool packDirty = false;
    Bsx(std::vector<u8>& bios, std::vector<u8>& battery, std::vector<u8> memoryPack) : rom(bios), ram(battery), pack(std::move(memoryPack)) {
        if (pack.size() % 0x8000 == 512) pack.erase(pack.begin(), pack.begin() + 512); if (pack.empty()) return; size_t n = 0x40000; while (n < pack.size()) n <<= 1; pack.resize(n, 0xff);
        // Programmes were licensed for a number of starts; a pack with none left is not offered by the BIOS. Such dumps get theirs back.
        for (size_t h = 0x7fc0; h + 32 < pack.size(); h += 0x8000) if (pack[h + 0x14] == 0 && pack[h + 0x15] == 0x80 && (pack[h + 0x1c] ^ pack[h + 0x1e]) == 0xff && (pack[h + 0x1d] ^ pack[h + 0x1f]) == 0xff) pack[h + 0x15] = 0;
    }
    // ------------------------------------------------------------ MCC: one bit per register, at bit 7 of 00-0D:5000;
    // the registers take effect with a write to 0E:5000
    u16 next = 0, now_ = 0;   // bit n = register n
    enum { IRQ = 0, IRQEN, HIROM, RAMLO, RAMHI, RAMAT, ROMLO = 7, ROMHI, PACKLO, PACKHI, PACKAT, WRPACK };
    bool on(int n) const { return now_ >> n & 1; }
    int64_t at = 0; u8 base[0x18] = {}; int timeAt = 0; int64_t start = 0;   // start: seconds since midnight at power-on
    void state(State& s) override { Chip::base(s); const size_t n = pack.size(); s.tail(*this, psram, psram, pack); if (pack.size() != n || psram.size() != 0x80000) { s.ok = false; pack.resize(n); psram.resize(0x80000); } }
    void power() override { next = now_ = 1 << HIROM | 1 << RAMLO | 3 << RAMAT | 1 << ROMLO | 1 << ROMHI | 1 << PACKLO | 1 << PACKHI | 1 << PACKAT; memset(base, 0, sizeof base); timeAt = 0; mode = Array; cmd = 0; left = 0; status = 0x80; irq = false; remap = true; }
    void runTo(int64_t t) override { at = t; }

    enum Where { None, Bios, Psram, Pack };
    // what answers at an address outside the console, and where in it
    Where where(u32 a, u32& o) const {
        const bool hi = a & 0x800000;
        if ((a & 0x408000) == 0x8000 && on(hi ? ROMHI : ROMLO)) { o = ((a & 0x7f0000) >> 1 | (a & 0x7fff)) & 0xfffff; return Bios; }
        // at banks 40, 50, 60 or 70 by two bits (Treasure Conflix: HiROM, 3, uses 70-72), and through a window at 20-3F:6000
        if (on(hi ? RAMHI : RAMLO)) { const u32 b = 0x400000 | u32(now_ >> RAMAT & 3) << 20;
            if (!on(HIROM)) { if ((a & 0x700000) == b || (a & 0x708000) == 0x700000) { o = (a & 0x0f0000) >> 1 | (a & 0x7fff); return Psram; } }
            else if ((a & 0x780000) == b || (a & 0x60e000) == 0x206000) { o = a & 0x7ffff; return Psram; } }
        if (!pack.empty() && on(hi ? PACKHI : PACKLO) && ((a & 0x408000) == 0x8000 || (a & 0x400000))) { o = (on(HIROM) ? a & 0x3fffff : (a & 0x7f0000) >> 1 | (a & 0x7fff)) & u32(pack.size() - 1); return Pack; }
        return None;
    }
    // direct pointer for an 8 KB page of the console's map
    const u8* page(u32 a, u8*& w) const { u32 o = 0; w = nullptr; switch (where(a, o)) { case Bios: return &rom[o & (rom.size() - 1)]; case Psram: w = const_cast<u8*>(&psram[o]); return w; case Pack: return mode == Array ? &pack[o] : nullptr; default: return nullptr; } }

    // ------------------------------------------------------------ flash pack
    enum Mode { Array, Status, Extended, Info } mode = Array; u8 cmd = 0, status = 0x80, info[256] = {}; int left = 0; u32 bufAt = 0; u8 buf[256] = {};
    void setMode(Mode m) { if ((mode == Array) != (m == Array)) remap = true; mode = m; }
    u8 packRead(u32 o) { switch (mode) { case Status: return status; case Extended: return (o & 0xffff) == 2 ? 0x80 : (o & 0xffff) == 4 ? 0x82 : 0; case Info: return info[o & 255]; default: return pack[o]; } }
    void packWrite(u32 o, u8 v) {
        if (!on(WRPACK)) return;   // the write line is cut: not even commands arrive (Treasure Conflix copies over it)
        switch (cmd) {
        case 0x10: case 0x40: cmd = 0; pack[o] &= v; packDirty = true; setMode(Status); return;
        case 0x20: cmd = 0; if (v == 0xd0) { memset(&pack[o & ~0xffffu], 0xff, 0x10000); packDirty = true; } setMode(Status); return;                        // 64 KB block
        case 0xa7: cmd = 0; if (v == 0xd0) { std::fill(pack.begin(), pack.end(), u8(0xff)); packDirty = true; } setMode(Status); return;                       // everything
        case 0x38: cmd = 0; if (v == 0xd0) { memset(info, 0, sizeof info); info[0] = 'M'; info[2] = 'P'; int k = 0; while ((size_t(1024) << k) < pack.size()) k++; info[6] = u8(0x20 | k); } return;   // pack description into the page buffer
        case 0x74: cmd = 0; buf[o & 255] = v; return;                                                                                                              // one byte into the page buffer
        case 0xe0: left = v; cmd = 0xe1; return; case 0xe1: left |= v << 8; cmd = 0xe2; return;
        case 0xe2: buf[o & 255] = v; if (!left--) { cmd = 0; left = 0; } return;
        case 0x0c: left = v; cmd = 0x0d; return; case 0x0d: left |= v << 8; cmd = 0; { for (int i = 0; i <= (left & 255); i++) pack[(o & ~255u) + ((o + unsigned(i)) & 255)] &= buf[(o + unsigned(i)) & 255]; packDirty = true; } left = 0; setMode(Status); return;
        default: break; }
        switch (v) {
        case 0x00: case 0xff: case 0xf0: setMode(Array); break;   // (F0: the BIOS also ends with the other pack type's AA 55 F0)
        case 0x50: status = 0x80; break; case 0x70: setMode(Status); break; case 0x71: setMode(Extended); break; case 0x72: case 0x75: setMode(Info); break;
        case 0x10: case 0x40: case 0x20: case 0xa7: case 0x38: case 0x74: case 0xe0: case 0x0c: cmd = v; break; default: break; }
    }

    // ------------------------------------------------------------ console side
    static bool isBase(u32 a) { return !(a & 0x400000) && (a & 0xffff) >= 0x2188 && (a & 0xffff) < 0x21a0; }
    static bool isMcc(u32 a) { return (a & 0xf0f000) == 0x005000; } static bool isSram(u32 a) { return (a & 0xf8f000) == 0x105000; }
    bool owns(u32 a) const override { if (isBase(a) || isMcc(a) || isSram(a)) return true; u32 o; return (a >> 17 != 0x3f) && ((a & 0x408000) || (a & 0xe000) == 0x6000) && where(a, o) != None; }
    u8 read(u32 a, u8 m) override {
        if (isBase(a)) return baseRead((a & 0xffff) - 0x2188, m); if (isSram(a)) return ram[(a >> 16 & 7) << 12 | (a & 0xfff)];
        if (isMcc(a)) { const int n = a >> 16 & 15; return n < 14 ? u8((now_ >> n & 1) << 7 | (m & 0x7f)) : m; }
        u32 o = 0; switch (where(a, o)) { case Bios: return rom[o & (rom.size() - 1)]; case Psram: return psram[o]; case Pack: return packRead(o); default: return m; }
    }
    void write(u32 a, u8 v) override {
        if (isBase(a)) { baseWrite((a & 0xffff) - 0x2188, v); return; } if (isSram(a)) { ram[(a >> 16 & 7) << 12 | (a & 0xfff)] = v; return; }
        if (isMcc(a)) { const int n = a >> 16 & 15; if (n == 14) { if (v & 0x80) { now_ = next; remap = true; } } else { const u16 b = u16(1 << n); next = u16(v & 0x80 ? next | b : next & ~b); if (n < 2) now_ = u16((now_ & ~b) | (next & b)); } return; }
        u32 o = 0; switch (where(a, o)) { case Psram: psram[o] = v; break; case Pack: packWrite(o, v); break; default: break; }
    }
    // the receiver: 2188-218D stream 1, 218E-2193 stream 2, 2194-219F lamps, serial and expansion
    u8 baseRead(int k, u8 m) {
        switch (k) { case 0: case 1: case 2: case 4: case 6: case 7: case 8: case 12: case 14: case 15: case 17: return base[k];
        case 10: { const int64_t s = start + at / 21477273; const int i = timeAt; timeAt = (timeAt + 1) % 18; return i == 5 || i == 6 ? 1 : i == 10 ? u8(s % 60) : i == 11 ? u8(s / 60 % 60) : i == 12 ? u8(s / 3600 % 24) : 0; }
        case 11: return base[11] & 0xf3; default: return m; }
    }
    void baseWrite(int k, u8 v) {
        switch (k) { case 7: base[6] >>= 1; base[6] = u8(base[7] - base[6]); base[7] >>= 1; break; case 9: base[9] = v; timeAt = 0; break; case 10: base[8] = 0x80; break;
        case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 11: case 12: case 15: case 17: base[k] = v; break; default: break; }
    }
};
}
