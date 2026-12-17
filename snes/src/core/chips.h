// Smaller cartridge chips: S-DD1, SPC7110 (+ RTC-4513), OBC1, S-RTC.
// From public documentation and knowledge of bsnes and of the published decompression work
// (S-DD1: Andreas Naive; SPC7110: neviksti, Talarubi).
#pragma once
#include "chip.h"
#include "sa1.h"
#include <vector>
#include <cstring>
namespace snes {
// ---------------------------------------------------------------- S-DD1: ROM banks and a decompressor on the DMA path
struct Sdd1 final : Chip {
    const std::vector<u8>& rom; std::vector<u8>& ram; u8 on = 0, xfer = 0, bank[4] = {0, 1, 2, 3};
    Sdd1(const std::vector<u8>& r, std::vector<u8>& m) : rom(r), ram(m) {}
    void state(State& s) override { Chip::base(s); s.tail(*this, on); }
    void power() override { on = xfer = 0; for (int i = 0; i < 4; i++) bank[i] = u8(i); active = -1; remap = false; }
    bool owns(u32 a) const override { const u32 k = a & 0xffff; return !(a & 0x400000) && k >= 0x4800 && k < 0x4808; }
    u32 romAt(u32 a) const { return (a & 0xc00000) == 0xc00000 ? u32(bank[a >> 20 & 3] & 15) << 20 | (a & 0xfffff) : (a & 0x3f0000) >> 1 | (a & 0x7fff); }
    u8 at(u32 a) const { const u32 o = romAt(a); return rom[o % rom.size()]; }
    u8 read(u32 a, u8 m) override { switch (a & 7) { case 0: return on; case 1: return xfer; case 4: case 5: case 6: case 7: return bank[a & 3]; default: return m; } }
    void write(u32 a, u8 v) override { switch (a & 7) { case 0: on = v; break; case 1: xfer = v; break; case 4: case 5: case 6: case 7: bank[a & 3] = v; remap = true; break; default: break; } }
    // --- decompressor
    int active = -1; u32 inPtr, left; int bitCount, half; u8 hdr, outB; struct { u8 st, mps; } ctx[32]; struct { u8 mpsN; bool lps; } gen[8]; u16 prev[8]; int plane, bitNo;
    void dmaStart(int ch, u32 a, u32 n) override {
        active = -1; if (!(on & xfer & (1 << ch))) return; xfer &= u8(~(1 << ch)); active = ch; left = n; inPtr = a; hdr = at(a); bitCount = 4; half = 0; memset(ctx, 0, sizeof ctx); memset(gen, 0, sizeof gen); memset(prev, 0, sizeof prev); bitNo = 0; plane = (hdr >> 6) == 0 ? 1 : (hdr >> 6) == 1 ? 7 : 3;
    }
    int dmaRead(u32) override { if (active < 0) return -1; const u8 v = next(); if (!--left) active = -1; return v; }
    u8 codeword(int len) { u8 c = u8(at(inPtr) << bitCount); ++bitCount; if (c & 0x80) { c |= u8(at(inPtr + 1) >> (9 - bitCount)); bitCount += len; } if (bitCount & 8) { inPtr++; bitCount &= 7; } return c; }
    int golomb(int k, bool& end) {
        auto& g = gen[k]; if (!g.mpsN && !g.lps) { const u8 c = codeword(k); if (c & 0x80) { g.lps = true; int x = c >> (k ^ 7), n = 0; for (int i = 0; i < k; i++) n |= (~x >> i & 1) << (k - 1 - i); g.mpsN = u8(n); } else g.mpsN = u8(1 << k); }
        int b; if (g.mpsN) { b = 0; g.mpsN--; } else { b = 1; g.lps = false; } end = !g.mpsN && !g.lps; return b;
    }
    int model(int c) {
        static constexpr u8 ev[33][3] = {{0, 25, 25}, {0, 2, 1}, {0, 3, 1}, {0, 4, 2}, {0, 5, 3}, {1, 6, 4}, {1, 7, 5}, {1, 8, 6}, {1, 9, 7}, {2, 10, 8}, {2, 11, 9}, {2, 12, 10}, {2, 13, 11}, {3, 14, 12}, {3, 15, 13}, {3, 16, 14}, {3, 17, 15}, {4, 18, 16}, {4, 19, 17}, {5, 20, 18}, {5, 21, 19}, {6, 22, 20}, {6, 23, 21}, {7, 24, 22}, {7, 24, 23}, {0, 26, 1}, {1, 27, 2}, {2, 28, 4}, {3, 29, 8}, {4, 30, 12}, {5, 31, 16}, {6, 32, 18}, {7, 24, 22}};
        auto& x = ctx[c]; const u8* e = ev[x.st]; const int m = x.mps; bool end; const int b = golomb(e[0], end); if (end) { if (b) { if (!(x.st & 0xfe)) x.mps ^= 1; x.st = e[2]; } else x.st = e[1]; } return b ^ m;
    }
    int bit() {
        switch (hdr >> 6) { case 0: plane ^= 1; break; case 1: plane ^= 1; if (!(bitNo & 0x7f)) plane = (plane + 2) & 7; break; case 2: plane ^= 1; if (!(bitNo & 0x7f)) plane ^= 2; break; default: plane = bitNo & 7; }
        u16& p = prev[plane]; int c = (plane & 1) << 4; switch (hdr >> 4 & 3) { case 0: c |= (p & 0x1c0) >> 5 | (p & 1); break; case 1: c |= (p & 0x180) >> 5 | (p & 1); break; case 2: c |= (p & 0xc0) >> 5 | (p & 1); break; default: c |= (p & 0x180) >> 5 | (p & 3); }
        const int b = model(c); p = u16(p << 1 | b); bitNo++; return b;
    }
    u8 next() { if ((hdr >> 6) == 3) { u8 r = 0; for (int i = 0; i < 8; i++) r |= u8(bit() << i); return r; } if (half) { half = 0; return outB; } u8 a = 0; outB = 0; for (int m = 0x80; m; m >>= 1) { if (bit()) a |= u8(m); if (bit()) outB |= u8(m); } half = 1; return a; }
};

// ---------------------------------------------------------------- SPC7110
// Calendar kept as decimal digits, advanced from emulated time so that runs repeat exactly.
inline int monthDays(int m, int y) { static constexpr int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}; return m == 2 && y % 4 == 0 && (y % 100 || y % 400 == 0) ? 29 : m >= 1 && m <= 12 ? d[m - 1] : 31; }
struct Spc7110 final : Chip {
    const std::vector<u8>& rom; std::vector<u8>& ram; bool clockChip;
    Spc7110(const std::vector<u8>& r, std::vector<u8>& m, bool c) : rom(r), ram(m), clockChip(c) {}
    u8 r[0x50], tile[32]; int dcuMode, dcuOff; u32 dcuAdr; u8 sel, rmode, ridx, rtc[16] = {0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 6, 9, 1, 0, 0, 0}; int rstate;   // the clock has its own battery
    void battery(std::vector<Span>& v) override { if (clockChip) v.push_back({rtc, sizeof rtc}); }
    void passTime(int64_t s) override { sec -= s * 21477273; }
    void state(State& s) override { Chip::base(s); s.tail(*this, r); }
    void power() override { memset(r, 0, sizeof r); r[0x31] = 0; r[0x32] = 1; r[0x33] = 2; dcuMode = dcuOff = 0; dcuAdr = 0; sel = rmode = ridx = 0; rstate = 0; sec = 0; remap = false; }
    bool owns(u32 a) const override { const u32 b = a >> 16, k = a & 0xffff; return (b & 0xff) == 0x50 || (!(b & 0x40) && ((k >= 0x4800 && k < 0x4850) || (k >= 0x6000 && k < 0x8000))); }
    u8 data(u32 a) const { const int z = r[0x34] & 3; const u32 m = (0x100000u << z) - 1; if (z != 3 && (a & 0x400000)) return 0; return rom[0x100000 + (a & m) % (rom.size() - 0x100000)]; }
    u32 romAt(u32 a) const { const int q = a >> 20 & 3; if (!q) return a & 0xfffff; const u32 o = u32(r[0x30 + q]) << 20 | (a & 0xfffff); const int z = r[0x34] & 3; return z != 3 && (o & 0x400000) ? ~0u : 0x100000 + (o & ((0x100000u << z) - 1)) % u32(rom.size() - 0x100000); }
    u32 w24(int i) const { return r[i] | u32(r[i + 1]) << 8 | u32(r[i + 2]) << 16; } int w16(int i) const { return r[i] | r[i + 1] << 8; }
    void put24(int i, u32 v) { r[i] = u8(v); r[i + 1] = u8(v >> 8); r[i + 2] = u8(v >> 16); } void put16(int i, int v) { r[i] = u8(v); r[i + 1] = u8(v >> 8); }
    int adj() const { return r[0x18] & 8 ? int16_t(w16(0x14)) : w16(0x14); }
    void portRead() { r[0x10] = data(w24(0x11) + u32(r[0x18] & 2 ? adj() : 0)); }
    void bump(int by) { if (!(r[0x18] & 16)) put24(0x11, w24(0x11) + u32(by)); else put16(0x14, w16(0x14) + by); portRead(); }
    u8 read(u32 a, u8 m) override {
        const u32 k = a & 0xffff; if ((a >> 16) == 0x50) return dcuRead(); if (k >= 0x6000) return (r[0x30] & 0x80) && !ram.empty() ? ram[k & 0x1fff & (ram.size() - 1)] : m;
        const int i = int(k - 0x4800); switch (i) { case 0: { const int n = w16(9) - 1; put16(9, n); return dcuRead(); } case 0x10: { const u8 v = r[0x10]; int st = r[0x18] & 1 ? w16(0x16) : 1; if (r[0x18] & 4) st = int16_t(st); bump(st); return v; } case 0x1a: if (r[0x18] >> 5 == 3) bump(adj()); return 0;
        case 0x40: return clockChip ? sel : m; case 0x41: if (!clockChip) return m; if (!sel || rstate < 2) return 0; { const u8 v = rtc[ridx]; ridx = (ridx + 1) & 15; return v; } case 0x42: return clockChip ? 0x80 : m; default: return i < 0x35 ? r[i] : m; }
    }
    void write(u32 a, u8 v) override {
        const u32 k = a & 0xffff; if (a >> 16 == 0x50) return; if (k >= 0x6000) { if ((r[0x30] & 0x80) && !ram.empty()) ram[k & 0x1fff & (ram.size() - 1)] = v; return; } const int i = int(k - 0x4800);
        if (i >= 0x40) { if (clockChip) clockWrite(i, v); return; } if (i == 0 || i == 0xc || i == 0x10 || (i >= 0x28 && i < 0x2e) || i == 0x2f || i > 0x34) return; r[i] = v;
        switch (i) {
        case 0x04: { const u32 t = w24(1) + u32(v) * 4; dcuMode = data(t); dcuAdr = u32(data(t + 1)) << 16 | u32(data(t + 2)) << 8 | data(t + 3); break; }
        case 0x06: r[0xc] &= 0x7f; if (dcuMode == 3) break; init(dcuMode, dcuAdr); decode(); for (int n = r[0xb] & 2 ? w16(5) : 0; n > 0; n--) decode(); r[0xc] |= 0x80; dcuOff = 0; break;
        case 0x0b: r[i] &= 3; break; case 0x13: portRead(); break; case 0x14: if (r[0x18] >> 5 == 1) bump(adj()); break; case 0x15: if (r[0x18] & 2) portRead(); if (r[0x18] >> 5 == 2) bump(adj()); break; case 0x18: r[i] &= 0x7f; portRead(); break;
        case 0x25: { const u32 q = r[0x2e] & 1 ? u32(int16_t(w16(0x20)) * int16_t(w16(0x24))) : u32(w16(0x20)) * u32(w16(0x24)); put24(0x28, q); r[0x2b] = u8(q >> 24); break; }
        case 0x27: { const u32 n = w24(0x20) | u32(r[0x23]) << 24; const int d = w16(0x26); u32 q, m; if (r[0x2e] & 1) { const int64_t sn = int32_t(n); const int sd = int16_t(d); q = sd ? u32(sn / sd) : 0; m = sd ? u32(sn % sd) : u32(sn); } else { q = d ? n / u32(d) : 0; m = d ? n % u32(d) : n; } put24(0x28, q); r[0x2b] = u8(q >> 24); put16(0x2c, int(m & 0xffff)); break; }
        case 0x31: case 0x32: case 0x33: case 0x34: remap = true; break; default: break; }
    }
    void clockWrite(int i, u8 v) {
        if (i == 0x40) { sel = v & 1; if (!sel) rstate = 0; else rstate = 0; return; } if (i != 0x41 || !sel) return; v &= 15;
        if (rstate == 0) { rmode = v; if (v == 3 || v == 12) rstate = 1; } else if (rstate == 1) { ridx = v; rstate = 2; } else { if (rmode == 3) rtc[ridx] = v; ridx = (ridx + 1) & 15; }
    }
    u8 dcuRead() {
        if (!(r[0xc] & 0x80)) return 0; if (!dcuOff) for (int y = 0; y < 8; y++) { if (bpp == 1) tile[y] = u8(result); else { tile[y * 2] = u8(result); tile[y * 2 + 1] = u8(result >> 8); if (bpp == 4) { tile[y * 2 + 16] = u8(result >> 16); tile[y * 2 + 17] = u8(result >> 24); } } for (int n = r[0xb] & 1 ? r[7] : 1; n > 0; n--) decode(); }
        const u8 v = tile[dcuOff++]; dcuOff &= 8 * bpp - 1; return v;
    }
    // --- decompressor
    struct { u8 idx, inv; } cx[5][15]; int bpp = 1, bitsLeft; u32 off, range, input, output, result; uint64_t pixels, cmap;
    int64_t sec = 0; static constexpr int64_t second = 21477273;
    void runTo(int64_t t) override {
        if (!clockChip) return; if (t < sec || (rtc[15] & 3)) sec = t;   /* stop and reset also restart the divider */ while (t - sec >= second) { sec += second; if (!(rtc[13] & 1)) tickClock(); } }
    void tickClock() {   // RTC-4513 digits: s s, m m, h h, d d, mo mo, y y, weekday; upper digits carry flag bits
        auto two = [&](int i, int m) { return rtc[i] + (rtc[i + 1] & m) * 10; }; auto set = [&](int i, int m, int v) { rtc[i] = u8(v % 10); rtc[i + 1] = u8((rtc[i + 1] & ~m) | v / 10); };
        int v = two(0, 7) + 1; set(0, 7, v % 60); if (v < 60) return; v = two(2, 7) + 1; set(2, 7, v % 60); if (v < 60) return; v = two(4, 3) + 1; set(4, 3, v % 24); if (v < 24) return;
        rtc[12] = u8((rtc[12] & 8) | ((rtc[12] & 7) + 1) % 7); const int y = two(10, 15), mo = two(8, 1); v = two(6, 3) + 1; if (v <= monthDays(mo, 1900 + y)) { set(6, 3, v); return; } set(6, 3, 1); if (mo < 12) { set(8, 1, mo + 1); return; } set(8, 1, 1); set(10, 15, (y + 1) % 100);
    }
    u8 in() { return data(off++); }
    void init(int mode, u32 org) { memset(cx, 0, sizeof cx); bpp = 1 << mode; off = org; bitsLeft = 8; range = 256; input = in(); input = input << 8 | in(); output = 0; pixels = 0; cmap = 0xfedcba9876543210ull; }
    static uint64_t front(uint64_t l, unsigned n) { uint64_t m = ~uint64_t(15); for (int i = 0; i < 64; i += 4, m <<= 4) if ((l >> i & 15) == n) return (l & m) + (l << 4 & ~m) + n; return l; }
    static u32 unzip(uint64_t d, int b) { d &= (uint64_t(1) << b) - 1; d = 0x5555555555555555ull & (d << b | d >> 1); d = 0x3333333333333333ull & (d | d >> 1); d = 0x0f0f0f0f0f0f0f0full & (d | d >> 2); d = 0x00ff00ff00ff00ffull & (d | d >> 4); d = 0x0000ffff0000ffffull & (d | d >> 8); return u32(d | d >> 16); }
    void decode() {
        static constexpr u8 ev[53][3] = {{0x5a, 1, 1}, {0x25, 2, 6}, {0x11, 3, 8}, {0x08, 4, 10}, {0x03, 5, 12}, {0x01, 5, 15}, {0x5a, 7, 7}, {0x3f, 8, 19}, {0x2c, 9, 21}, {0x20, 10, 22}, {0x17, 11, 23}, {0x11, 12, 25}, {0x0c, 13, 26}, {0x09, 14, 28}, {0x07, 15, 29}, {0x05, 16, 31}, {0x04, 17, 32}, {0x03, 18, 34}, {0x02, 5, 35}, {0x5a, 20, 20}, {0x48, 21, 39}, {0x3a, 22, 40}, {0x2e, 23, 42}, {0x26, 24, 44}, {0x1f, 25, 45}, {0x19, 26, 46}, {0x15, 27, 25}, {0x11, 28, 26}, {0x0e, 29, 26}, {0x0b, 30, 27}, {0x09, 31, 28}, {0x08, 32, 29}, {0x07, 33, 30}, {0x05, 34, 31}, {0x04, 35, 33}, {0x04, 36, 33}, {0x03, 37, 34}, {0x02, 38, 35}, {0x02, 5, 36}, {0x58, 40, 39}, {0x4d, 41, 47}, {0x43, 42, 48}, {0x3b, 43, 49}, {0x34, 44, 50}, {0x2e, 45, 51}, {0x29, 46, 44}, {0x25, 24, 45}, {0x56, 48, 47}, {0x4f, 49, 47}, {0x47, 50, 48}, {0x41, 51, 49}, {0x3c, 52, 50}, {0x37, 43, 51}};
        for (int px = 0; px < 8; px++) {
            uint64_t map = cmap; int diff = 0;
            if (bpp > 1) { const unsigned a = unsigned(bpp == 2 ? pixels >> 2 & 3 : pixels & 15), b = unsigned(bpp == 2 ? pixels >> 14 & 3 : pixels >> 28 & 15), c = unsigned(bpp == 2 ? pixels >> 16 & 3 : pixels >> 32 & 15);
                if (a != b || b != c) { const unsigned m = a ^ b ^ c; diff = 4; if (m == c) diff = 3; if (m == b) diff = 2; if (m == a) diff = 1; } cmap = front(cmap, a); map = front(front(front(map, c), b), a); }
            for (int pl = 0; pl < bpp; pl++) {
                const int b = bpp > 1 ? 1 << pl : 1 << (px & 3), h = (b - 1) & int(output); int set = 0; if (bpp == 1) set = px >= 4; if (bpp == 2) set = diff; if (pl >= 2 && h <= 1) set = diff;
                auto& c = cx[set][b + h - 1]; const u8* e = ev[c.idx]; const u32 lps = range - e[0]; const bool s = input >= lps << 8; output = output << 1 | u32(s ^ c.inv); if (!s) range = lps; else { range -= lps; input -= lps << 8; }
                while (range <= 127) { c.idx = e[1 + s]; range <<= 1; input <<= 1; if (--bitsLeft == 0) { bitsLeft = 8; input += in(); } } if (s && e[0] > 0x55) c.inv ^= 1;
            }
            unsigned i = output & ((1u << bpp) - 1); if (bpp == 1) i ^= unsigned(pixels >> 15 & 1); pixels = pixels << bpp | (map >> 4 * i & 15);
        }
        result = bpp == 1 ? u32(pixels) : bpp == 2 ? unzip(pixels, 16) : unzip(unzip(pixels, 32), 32);
    }
};

// ---------------------------------------------------------------- OBC1: sprite table helper (Metal Combat)
struct Obc1 final : Chip {
    std::vector<u8>& ram; explicit Obc1(std::vector<u8>& m) : ram(m) {} void power() override {} void state(State& s) override { Chip::base(s); }
    bool owns(u32 a) const override { return !(a & 0x400000) && (a & 0xe000) == 0x6000; }
    int base() const { return ram[0x1ff5] & 1 ? 0x1800 : 0x1c00; } int idx() const { return ram[0x1ff6] & 0x7f; }
    u8 read(u32 a, u8) override { const int k = a & 0x1fff; if (k >= 0x1ff0 && k < 0x1ff4) return ram[size_t(base() + idx() * 4 + (k & 3))]; if (k == 0x1ff4) return ram[size_t(base() + (idx() >> 2) + 0x200)]; return ram[size_t(k)]; }
    void write(u32 a, u8 v) override { const int k = a & 0x1fff; if (k >= 0x1ff0 && k < 0x1ff4) { ram[size_t(base() + idx() * 4 + (k & 3))] = v; return; } if (k == 0x1ff4) { u8& t = ram[size_t(base() + (idx() >> 2) + 0x200)]; const int s = (ram[0x1ff6] & 3) * 2; t = u8((t & ~(3 << s)) | (v & 3) << s); return; } ram[size_t(k)] = v; }
};

// ---------------------------------------------------------------- S-RTC (Daikaijuu Monogatari II)
struct Srtc final : Chip {
    u8 t[13] = {0, 0, 0, 0, 0, 0, 1, 0, 1, 6, 9, 9, 1}; int mode = 0, i = -1;   // seconds, minutes, hours, day (2 digits each), month, year (3), weekday
    void battery(std::vector<Span>& v) override { v.push_back({t, sizeof t}); }
    void passTime(int64_t s) override { sec -= s * 21477273; }
    void state(State& s) override { Chip::base(s); s.tail(*this, t); }
    void power() override { mode = 0; i = -1; } bool owns(u32 a) const override { return !(a & 0x400000) && ((a & 0xffff) == 0x2800 || (a & 0xffff) == 0x2801); }
    u8 read(u32 a, u8 m) override { if (a & 1) return m; if (mode) return 0; if (i < 0) { i = 0; return 15; } if (i > 12) { i = -1; return 15; } return t[i++]; }
    void write(u32 a, u8 v) override { if (!(a & 1)) return; v &= 15; if (v == 13) { mode = 0; i = -1; return; } if (v == 14) { mode = 1; return; } if (v == 15) return; if (mode == 1) { if (v == 0) { mode = 2; i = 0; } else if (v == 4) { mode = 3; i = -1; memset(t, 0, 13); } else mode = 3; return; } if (mode == 2 && i >= 0 && i < 12) { t[i++] = v; if (i == 12) t[12] = weekday(); } }
    int64_t sec = 0;
    void runTo(int64_t now) override {
        if (now < sec) sec = now; while (now - sec >= 21477273) { sec += 21477273; if (mode == 2) continue;
            auto up = [&](int k, int n) { const int v = t[k] + t[k + 1] * 10 + 1; t[k] = u8(v % n % 10); t[k + 1] = u8(v % n / 10); return v >= n; };
            if (!up(0, 60) || !up(2, 60) || !up(4, 24)) continue; int d = t[6] + t[7] * 10 + 1, y = 1000 + t[9] + t[10] * 10 + t[11] * 100; if (d > monthDays(t[8], y)) { d = 1; if (++t[8] > 12) { t[8] = 1; y++; t[9] = u8(y % 10); t[10] = u8(y / 10 % 10); t[11] = u8((y - 1000) / 100); } } t[6] = u8(d % 10); t[7] = u8(d / 10); t[12] = weekday(); }
    }
    u8 weekday() const { int y = 1000 + t[9] + t[10] * 10 + t[11] * 100, m = t[8], d = t[6] + t[7] * 10; static constexpr int k[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4}; if (m < 1 || m > 12) return 0; if (m < 3) y--; return u8((y + y / 4 - y / 100 + y / 400 + k[m - 1] + d) % 7); }
};
}
