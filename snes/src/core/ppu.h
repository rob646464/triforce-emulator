// S-PPU1 + S-PPU2, fast version. A line is drawn in pieces: every register write first
// draws up to the dot the beam has reached, so mid-line changes land where they happen.
// Reference for every rule here: the transistor netlists (src/switch, tests/frame.cpp).
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#ifdef __AVX2__
#include <immintrin.h>
#endif

namespace snes {
struct Ppu {
    using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t;
    u16 vram[0x8000] = {}, cgram[256] = {}; u8 oam[544] = {};
    std::vector<u16> frame = std::vector<u16>(512 * 480);   // 15-bit colours, two dots per pixel, two rows per line
    int v = 0, field = 0; bool pal = false;                 // kept by the console
    u8 mdr1 = 0, mdr2 = 0;                                  // last value each chip drove on the bus

    u8 r[0x40] = {};
    bool interlace() const { return r[0x33] & 1; }
    int vdisp() const { return r[0x33] & 4 ? 240 : 225; }   // first line of vertical blank
    bool blanked() const { return (r[0] & 0x80) || v >= vdisp(); }

    template <class S> void state(S& q) { q.tail(*this, vram, frame); frame.resize(512 * 480); }
    void reset() { memset(r, 0, sizeof r); r[0] = 0x80; r[0x15] = 0; }

    // The reset pin: screen off, 2133 bits 0, 2, 6 and 7 cleared, every other register kept (both netlists, tests/probe_reset.cpp).
    void resetPin() { r[0] |= 0x80; r[0x33] &= 0x3a; v = 0; field = 0; objOn = false; nObj = 0; hSel = vSel = cgHi = latched = timeOver = rangeOver = false; }

    // ---------------------------------------------------------------- registers
    void write(int a, u8 d) {
        a &= 0x3f; if (a >= 0x34) return;
        switch (a) {
        case 0x00: if ((r[0] & 0x80) && v == vdisp()) oamReset(); r[0] = d; break;
        case 0x02: r[2] = d; oamReset(); break; case 0x03: r[3] = d; oamReset(); break;
        case 0x04: {
            const int q = oamAddr++; oamAddr &= 0x3ff; const u8 lo = oamLatch; if (!(q & 1)) oamLatch = d;
            if (q & 0x200) oam[0x200 | (q & 0x1f)] = d; else if (q & 1) { oam[q & ~1] = lo; oam[q] = d; } first(); break; }
        case 0x0d: m7h = u16(d << 8 | m7l); m7l = d; [[fallthrough]];
        case 0x0f: case 0x11: case 0x13: { const int b = (a - 0x0d) >> 1; hofs[b] = u16(d << 8 | (bgl1 & ~7) | (bgl2 & 7)); bgl1 = bgl2 = d; break; }
        case 0x0e: m7v = u16(d << 8 | m7l); m7l = d; [[fallthrough]];
        case 0x10: case 0x12: case 0x14: { const int b = (a - 0x0e) >> 1; vofs[b] = u16(d << 8 | bgl1); bgl1 = d; break; }
        case 0x15: r[0x15] = d; break;
        case 0x16: vaddr = u16((vaddr & 0xff00) | d); vlatch = vread(); break;
        case 0x17: vaddr = u16((vaddr & 0xff) | d << 8); vlatch = vread(); break;
        case 0x18: if (blanked()) { u16& w = vram[vmap()]; w = u16((w & 0xff00) | d); } if (!(r[0x15] & 0x80)) vstep(); break;
        case 0x19: if (blanked()) { u16& w = vram[vmap()]; w = u16((w & 0xff) | d << 8); } if (r[0x15] & 0x80) vstep(); break;
        case 0x1b: case 0x1c: case 0x1d: case 0x1e: m7[a - 0x1b] = int16_t(d << 8 | m7l); m7l = d; if (a == 0x1c) mpyB = int8_t(d); break;
        case 0x1f: m7x = u16(d << 8 | m7l); m7l = d; break; case 0x20: m7y = u16(d << 8 | m7l); m7l = d; break;
        case 0x21: cgAddr = d; cgHi = false; break;
        case 0x22: if (!cgHi) cgLatch = d; else cgram[cgAddr++] = u16((d & 0x7f) << 8 | cgLatch); cgHi = !cgHi; break;
        case 0x32: if (d & 0x20) fixed = u16((fixed & 0x7fe0) | (d & 31)); if (d & 0x40) fixed = u16((fixed & 0x7c1f) | (d & 31) << 5); if (d & 0x80) fixed = u16((fixed & 0x03ff) | (d & 31) << 10); break;
        default: r[a] = d;
        }
    }
    // hdot/vline: the counters; extLatch: whether reading 2137 latches them
    u8 read(int a, u8 bus, int hdot, int vline, bool extLatch) {
        a &= 0x3f;
        switch (a) {
        case 0x04: case 0x05: case 0x06: case 0x08: case 0x09: case 0x0a: case 0x14: case 0x15: case 0x16: case 0x18: case 0x19: case 0x1a: case 0x24: case 0x25: case 0x26: case 0x28: case 0x29: case 0x2a: return mdr1;
        case 0x34: return mdr1 = u8(mpy()); case 0x35: return mdr1 = u8(mpy() >> 8); case 0x36: return mdr1 = u8(mpy() >> 16);
        case 0x37: if (extLatch) latch(hdot, vline); return bus;
        case 0x38: { const int q = oamAddr++; oamAddr &= 0x3ff; first(); return mdr1 = oam[q & 0x200 ? 0x200 | (q & 0x1f) : q]; }
        case 0x39: { const u8 x = u8(vlatch); if (!(r[0x15] & 0x80)) { vlatch = vread(); vstep(); } return mdr1 = x; }
        case 0x3a: { const u8 x = u8(vlatch >> 8); if (r[0x15] & 0x80) { vlatch = vread(); vstep(); } return mdr1 = x; }
        case 0x3b: { const u16 c = cgram[cgAddr]; if (!cgHi) mdr2 = u8(c); else { mdr2 = u8((mdr2 & 0x80) | c >> 8); cgAddr++; } cgHi = !cgHi; return mdr2; }
        case 0x3c: mdr2 = hSel ? u8((mdr2 & 0xfe) | (hl >> 8)) : u8(hl); hSel = !hSel; return mdr2;
        case 0x3d: mdr2 = vSel ? u8((mdr2 & 0xfe) | (vl >> 8)) : u8(vl); vSel = !vSel; return mdr2;
        case 0x3e: return mdr1 = u8(timeOver << 7 | rangeOver << 6 | (mdr1 & 0x10) | 1);
        case 0x3f: { mdr2 = u8(field << 7 | (extLatch ? latched : 1) << 6 | (mdr2 & 0x20) | pal << 4 | 3); if (extLatch) latched = false; hSel = vSel = false; return mdr2; }
        default: return bus;
        }
    }
    void latch(int h, int vv) { hl = h; vl = vv; latched = true; }
    void vblankStart() { if (!(r[0] & 0x80)) oamReset(); }
    void frameStart() { timeOver = rangeOver = false; }

    // ---------------------------------------------------------------- beam
    void lineStart() {
        if (objOn) { search(128); fetch(68); if (edgeUsed()) edgeWords(); compose(); } else nObj = 0;   // the line before
        if (v < vdisp() - 1) objBegin();
        drawn = 0; if (v == 1) mosCount = 0;
        if (v >= 1) { if (mosCount == 0) { mosCount = (r[6] >> 4) + 1; mosLine = v; } mosCount--; }
    }
    void drawTo(int x) { if (x > 256) x = 256; if (v >= 1 && v < vdisp() && x > drawn) { draw(drawn, x); drawn = x; } }
    void lineEnd() { drawTo(256); if (edgeUsed() && v < vdisp() && !(r[0] & 0x80)) edgeMaps(); if (objOn) search(128); }

private:
    u16 vaddr = 0, vlatch = 0, hofs[4] = {}, vofs[4] = {}, m7h = 0, m7v = 0, m7x = 0, m7y = 0, fixed = 0; int16_t m7[4] = {}; int8_t mpyB = 0;
    u8 m7l = 0, bgl1 = 0, bgl2 = 0, oamLatch = 0, cgLatch = 0, cgAddr = 0; int oamAddr = 0; bool cgHi = false, hSel = false, vSel = false, latched = false, timeOver = false, rangeOver = false;
public: // read by tests/diff_ppu.cpp
    int hl = 0, vl = 0, drawn = 0, mosCount = 0, mosLine = 0, firstObj = 0;

    int mpy() const { return int(m7[0]) * mpyB; }
    void oamReset() { oamAddr = ((r[2] | (r[3] & 1) << 8) << 1); first(); }
    void first() { firstObj = r[3] & 0x80 ? oamAddr >> 2 & 127 : 0; }
    int vmap() const {
        const int a = vaddr;
        switch (r[0x15] >> 2 & 3) {
        case 1: return ((a & 0x7f00) | (a << 3 & 0xf8) | (a >> 5 & 7)) & 0x7fff; case 2: return ((a & 0x7e00) | (a << 3 & 0x1f8) | (a >> 6 & 7)) & 0x7fff;
        case 3: return ((a & 0x7c00) | (a << 3 & 0x3f8) | (a >> 7 & 7)) & 0x7fff; default: return a & 0x7fff; }
    }
    u16 vread() const { return blanked() ? vram[vmap()] : 0; }
    void vstep() { static constexpr int st[4] = {1, 32, 128, 128}; vaddr = u16(vaddr + st[r[0x15] & 3]); }

    // ---------------------------------------------------------------- sprites: pixels of the next line
    // The chip looks at one sprite every 2 dots from dot 0 and fetches 34 tiles, two words each, one word per dot
    // from dot 274. A register write counts from the next of these steps on (5C77 netlist, tests/probe_fetch.cpp).
    // Blanking stops the search and the reads, but the sequence goes on.
public:
    u8 objC[256] = {}, objP[256] = {}; int nObj = 0;   // colour index (0 = none) and priority
    void evalSprites() { objBegin(); search(128); fetch(68); compose(); }
    // everything that starts before this dot
    void objTo(int dot) { if (!objOn) return; if (sPos < 128) search(dot >= 256 ? 128 : (dot + 1) >> 1); if (dot > 274) fetch(dot - 274); }
private:
    static constexpr u8 OW[8][2] = {{8, 16}, {8, 32}, {8, 64}, {16, 32}, {16, 64}, {32, 64}, {16, 32}, {16, 32}}, OH[8][2] = {{8, 16}, {8, 32}, {8, 64}, {16, 32}, {16, 64}, {32, 64}, {32, 64}, {32, 32}};
    // Sizes 6 and 7 (16x32/32x64, 16x32/32x32) switch on two of the chip's size signals at once. The smaller
    // ends a row of tiles, the larger decides whether the sprite is on the screen: XW. (5C77 netlist, 22713-23491, 22150.)
    static constexpr u8 XW[8][2] = {{8, 16}, {8, 32}, {8, 64}, {16, 32}, {16, 64}, {32, 64}, {32, 64}, {32, 32}};
    struct T { int x; u16 low; bool nt; u32 bits[2]; u8 pal, pri, flip; } tl[34];
    bool objOn = false; int objV = 0, objF = 0, sPos = 128, sN = 0, fPos = 68, fK = -1, fC = -1, sList[32];
    void objBegin() { objOn = true; objV = v; objF = field; sPos = sN = fPos = 0; fK = -2; fC = -1; }
    void search(int to) {
        if (sPos >= to) return; const int from = sPos; sPos = to; if ((r[0] & 0x80) || rangeHit) return; const int sz = r[1] >> 5;
        uint64_t near[2] = {~0ull, ~0ull};   // sprites whose lines can reach this one
#ifdef __AVX2__
        { const int hm = OH[sz][0] > OH[sz][1] ? OH[sz][0] : OH[sz][1]; const __m256i vv = _mm256_set1_epi32(objV), ff = _mm256_set1_epi32(255), hh = _mm256_set1_epi32(hm); near[0] = near[1] = 0;
          for (int k = 0; k < 16; k++) { const __m256i y = _mm256_srli_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(oam + k * 32)), 8), d = _mm256_and_si256(_mm256_sub_epi32(vv, y), ff); near[k >> 3] |= uint64_t(uint32_t(_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpgt_epi32(hh, d))))) << (k & 7) * 8; } }
        if (!(near[0] | near[1])) return;
#endif
        for (int k = from; k < to; k++) {
            const int i = (firstObj + k) & 127; if (!(near[i >> 6] >> (i & 63) & 1)) continue; const int hi = oam[512 + (i >> 2)] >> (i & 3) * 2, big = hi >> 1 & 1, x = oam[i * 4] | (hi & 1) << 8, w = XW[sz][big]; int h = OH[sz][big]; if (r[0x33] & 2) h = sz >= 6 && !big ? 8 : h >> 1;   // interlaced 16x32: its "16" signal wins, 8 lines (5C77, 22185)
            if (x > 256 && x + w - 1 < 512) continue; if (((objV - oam[i * 4 + 1]) & 255) >= h) continue;
            if (sN == 32) { rangeOver = rangeHit = true; break; } sList[sN++] = i;
        }
    }
    // the next tile of the list, or false
    bool nextTile(T* t) {
        if (fK == -2) fK = sN - 1;
        for (; fK >= 0; fK--, fC = -1) {
            const int i = sList[fK]; const u8* o = oam + i * 4; const int hi = oam[512 + (i >> 2)] >> (i & 3) * 2; int x = o[0] | (hi & 1) << 8; if (x >= 256) x -= 512; if (fC < 0) fC = x >= 0 || x == -256 ? 0 : -x >> 3;
            const int sx = x + fC * 8; if (sx >= 256) continue; if (!t) return true;
            const int sz = r[1] >> 5, big = hi >> 1 & 1, w = OW[sz][big], at = o[3]; int y = (objV - o[1]) & 63; if (r[0x33] & 2) y = y * 2 + objF;
            if (at & 0x80) y ^= w - 1;
            const int tx = o[2] & 15, ty = (o[2] >> 4) + (y >> 3) & 15, col = at & 0x40 ? fC ^ (w >> 3) - 1 : fC;
            *t = {sx, u16((ty << 8) + (((tx + col) & 15) << 4) + (y & 7)), bool(at & 1), {0, 0}, u8(at >> 1 & 7), u8(at >> 4 & 3), u8(at >> 6 & 1)};
            if ((fC & (w >> 3) - 1) == (w >> 3) - 1) { fK--; fC = -1; } else fC++;
            return true;
        }
        return false;
    }
    void fetch(int to) {
        if (to > 68) to = 68;
        for (; fPos < to; fPos++) {
            T& t = tl[fPos >> 1]; if (!(fPos & 1) && !nextTile(&t)) { fEnd = fPos >> 1; fPos = 68; idle = true; return; }
            const int a = ((r[1] & 7) << 13) + (t.nt ? ((r[1] >> 3 & 3) + 1) << 12 : 0) + t.low + (fPos & 1) * 8;
#ifdef PPU_TRACE
            if (!(fPos & 1)) printf(" %04x(x%d)", a & 0x7fff, t.x);
#endif
            t.bits[fPos & 1] = r[0] & 0x80 ? 0 : vram[a & 0x7fff]; idle = false;
            if (fPos == 67) { fEnd = 34; if (nextTile(nullptr)) timeOver = true; }
        }
    }
    int fEnd = 0; bool rangeHit = false, idle = false;
    // What the dot before the picture is made of when a background has no fine scroll. The tile shown there is put
    // together from words that were on the video memory bus for other reasons: the pixels from the last sprite reads
    // (w[n]: the last word read on a dot with dot % 8 == n), flip and priority from the background's own map word for
    // the column right of the picture, read on the line before. After its last tile the chip goes on reading the tiles
    // of that sprite (of the one it found first on an earlier line, when there is none on this one), again and again.
    // Measured on both chips' netlists by forcing single words on the bus (tests/causal/cause.cpp, attr.cpp, flip.cpp).
    u16 edgeW[8] = {}, edgeM[4] = {};
    bool edgeUsed() const { return (r[0x33] & 8) || (r[5] & 7) == 5 || (r[5] & 7) == 6; }
    void edgeWords() {
        if (idle) {   // the rest of the 34 reads
            idle = false;
            for (int n = fEnd; n < 34; n++) { if (fK < 0) { fK = 0; fC = -1; } T& t = tl[n]; if (!nextTile(&t)) { fK = 0; fC = -1; if (!nextTile(&t)) { t.low = 0; t.nt = false; } } const int a = ((r[1] & 7) << 13) + (t.nt ? ((r[1] >> 3 & 3) + 1) << 12 : 0) + t.low; for (int i = 0; i < 2; i++) t.bits[i] = r[0] & 0x80 ? 0 : vram[(a + i * 8) & 0x7fff]; }
        }
        static constexpr u8 slot[8] = {33, 33, 32, 32, 29, 29, 30, 30}; for (int i = 0; i < 8; i++) edgeW[i] = u16(tl[slot[i]].bits[i & 1]);
    }
    void edgeMaps() {
        const int mode = r[5] & 7; if (mode == 7) return; const bool hi = mode >= 5, opt = mode == 2 || mode == 4 || mode == 6; const int nb = mode == 0 ? 4 : mode == 1 ? 3 : mode == 6 ? 1 : 2;
        for (int b = 0; b < nb; b++) {
            const bool big = r[5] >> (4 + b) & 1; const int line = v && (r[6] >> b & 1) ? mosLine : v; int h = hofs[b] & 0x3ff, vo = vofs[b] & 0x3ff;
            if (opt) {
                const int hx = (hofs[2] & 0x3f8) + 31 * 8, en = 0x2000 << b; const bool b16 = r[5] >> 6 & 1, bw = b16 && !hi; const u16 e = mapEntry(2, hx, vofs[2] & 0x3ff, bw, b16);
                if (mode == 4) { if (e & en) { if (e & 0x8000) vo = e & 0x3ff; else h = (e & 0x3f8) | (h & 7); } }
                else { const u16 e2 = mapEntry(2, hx, (vofs[2] & 0x3ff) + 8, bw, b16); if (e & en) h = (e & 0x3f8) | (h & 7); if (e2 & en) vo = e2 & 0x3ff; }
            }
            edgeM[b] = mapEntry(b, (256 + h) << hi, hi && interlace() ? line * 2 + field + vo : line + vo, big || hi, big);
        }
    }
    // heights of background b on that dot: left half (sub screen) and right half
    void edgeDot(int b, int mode, u8& left, u8& right) const {
        static constexpr u8 at[7][4] = {{1, 0, 7, 6}, {0, 6, 5, 0}, {0, 6, 0, 0}, {6, 4, 0, 0}, {6, 5, 0, 0}, {0, 5, 0, 0}, {0, 0, 0, 0}}, count[7][4] = {{1, 1, 1, 1}, {2, 2, 1, 0}, {2, 2, 0, 0}, {4, 2, 0, 0}, {4, 1, 0, 0}, {2, 1, 0, 0}, {2, 0, 0, 0}};
        const u16 m = edgeM[b]; const int flip = m >> 14 & 1; const u8 z = bz[b][m >> 13 & 1];
        u16 w = 0; for (int i = 0; i < count[mode][b]; i++) w |= edgeW[(at[mode][b] + i) & 7]; w |= w >> 8; right = w >> (flip ? 7 : 0) & 1 ? z : 0; left = mode < 5 ? right : w >> (flip ? 6 : 1) & 1 ? z : 0;
    }
    void compose() {
        objOn = rangeHit = false; nObj = 0; memset(objC, 0, sizeof objC);
        for (int t = 0; t < fEnd; t++) for (int p = 0; p < 8; p++) {   // later = earlier in OAM order = on top
            const int x = tl[t].x + p; if (x < 0 || x > 255) continue; const int b = tl[t].flip ? p : 7 - p;
            const int c = (tl[t].bits[0] >> b & 1) | (tl[t].bits[0] >> (b + 8) & 1) << 1 | (tl[t].bits[1] >> b & 1) << 2 | (tl[t].bits[1] >> (b + 8) & 1) << 3;
            if (c) { objC[x] = u8(128 + tl[t].pal * 16 + c); objP[x] = tl[t].pri; nObj = 1; }
        }
    }

    // ---------------------------------------------------------------- backgrounds
    struct Px { u16 c; u8 z, src; };   // c: 15-bit colour; z: height, 0 = nothing; src: layer for colour math
    u8 bz[4][2], oz[4];                // heights of background/priority and sprite priority in this mode
    static int bppOf(int mode, int b) { static constexpr u8 t[8][4] = {{2, 2, 2, 2}, {4, 4, 2, 0}, {4, 4, 0, 0}, {8, 4, 0, 0}, {8, 2, 0, 0}, {4, 2, 0, 0}, {4, 0, 0, 0}, {8, 0, 0, 0}}; return t[mode][b]; }
    void heights(int mode) {
        static constexpr u8 B[5][4][2] = {{{8, 11}, {7, 10}, {2, 5}, {1, 4}}, {{8, 11}, {7, 10}, {1, 5}, {0, 0}}, {{4, 10}, {1, 7}, {0, 0}, {0, 0}}, {{4, 10}, {0, 0}, {0, 0}, {0, 0}}, {{4, 4}, {1, 7}, {0, 0}, {0, 0}}};
        static constexpr u8 O[5][4] = {{3, 6, 9, 12}, {3, 6, 9, 12}, {2, 5, 8, 11}, {2, 5, 8, 11}, {2, 5, 8, 11}};
        const int k = mode < 2 ? mode : mode < 6 ? 2 : mode == 6 ? 3 : 4; memcpy(bz, B[k], 8); memcpy(oz, O[k], 4); if (mode == 1 && (r[5] & 8)) bz[2][1] = 13;
    }
    u16 mapEntry(int b, int x, int y, bool w16, bool h16) const {   // x, y in pixels of the (possibly wide) tile grid
        const int sc = r[7 + b], tx = x >> (w16 ? 4 : 3), ty = y >> (h16 ? 4 : 3); int a = (sc >> 2) << 10; a += (ty & 31) << 5 | (tx & 31);
        if (tx & 32) a += sc & 1 ? 0x400 : 0; if (ty & 32) a += sc & 2 ? (sc & 1 ? 0x800 : 0x400) : 0; return vram[a & 0x7fff];
    }
    // ---- a line at a time. Every buffer has room on both sides, index 0 of a P() pointer is screen column 0.
    enum { PAD = 32 };
    struct Layer { u16 idx[256 + 2 * PAD + 320]; u8 z[256 + 2 * PAD + 320]; };   // colour index (bits 8-10 palette for direct colour), height (0 = see-through)
    struct Spread { uint64_t f[256], n[256]; Spread() { for (int i = 0; i < 256; i++) { f[i] = n[i] = 0; for (int b = 0; b < 8; b++) if (i >> b & 1) { n[i] |= uint64_t(1) << (7 - b) * 8; f[i] |= uint64_t(1) << b * 8; } } } };
    static const Spread& spread() { static const Spread t; return t; }
    // Background b, columns p0..p1-1 (screen dots, or half dots in modes 5/6) into L.
    void bgLine(Layer& L, int b, int mode, int p0, int p1, int line) const {
        const bool hi = mode == 5 || mode == 6, big = r[5] >> (4 + b) & 1, w16 = big || hi, opt = mode == 2 || mode == 4 || mode == 6; const int h0 = hofs[b] & 0x3ff, v0 = vofs[b] & 0x3ff, fine = (hi ? h0 * 2 : h0) & 7;
        const int bpp = bppOf(mode, b), base = (r[0x0b + (b >> 1)] >> (b & 1) * 4 & 7) << 12; const Spread& sp = spread(); const u8 z[2] = {bz[b][0], bz[b][1]};
        for (int k = (p0 + fine) >> 3, ke = (p1 - 1 + fine) >> 3; k <= ke; k++) {
            const int px = k * 8 - fine; int h = h0, vo = v0;
            if (opt) {
                const int c = ((hi ? px >> 1 : px) + (h0 & 7)) >> 3;
                if (c >= 1) {
                    const int hx = (hofs[2] & 0x3f8) + (c - 1) * 8, en = 0x2000 << b; const bool b16 = r[5] >> 6 & 1, bw = b16 && !hi; const u16 e = mapEntry(2, hx, vofs[2] & 0x3ff, bw, b16);   // mode 6 steps one entry per column even with 16x16 tiles
                    if (mode == 4) { if (e & en) { if (e & 0x8000) vo = e & 0x3ff; else h = (e & 0x3f8) | (h & 7); } }
                    else { const u16 e2 = mapEntry(2, hx, (vofs[2] & 0x3ff) + 8, bw, b16); if (e & en) h = (e & 0x3f8) | (h & 7); if (e2 & en) vo = e2 & 0x3ff; }
                }
            }
            const int x = hi ? px + h * 2 : px + h, y = hi && interlace() ? line * 2 + field + vo : line + vo;
            const u16 m = mapEntry(b, x, y, w16, big); int t = m & 0x3ff, fy = y & 7;
            if (w16 && ((x >> 3 & 1) ^ (m >> 14 & 1))) t++; if (big && ((y >> 3 & 1) ^ (m >> 15 & 1))) t += 16; if (m & 0x8000) fy = 7 - fy;
            const int a = base + (t & 0x3ff) * bpp * 4 + fy; const uint64_t* S = m & 0x4000 ? sp.f : sp.n; uint64_t d = 0;
            for (int p = 0; p < bpp; p += 2) { const u16 w = vram[(a + p * 4) & 0x7fff]; d |= S[w & 255] << p | S[w >> 8] << (p + 1); }
            u16* o = L.idx + PAD + px; u8* oz_ = L.z + PAD + px; if (!d) { memset(oz_, 0, 8); continue; }
            const int add = bpp == 8 ? (m >> 10 & 7) << 8 : (m >> 10 & 7) * (1 << bpp) + (mode == 0 ? b * 32 : 0); const u8 zz = z[m >> 13 & 1];
            u8 q[8]; memcpy(q, &d, 8); for (int i = 0; i < 8; i++) { o[i] = u16(q[i] + add); oz_[i] = q[i] ? zz : 0; }
        }
    }
    void m7Line(Layer& L, int b, int x0, int x1, int line) const {
        auto s13 = [](int q) { return (q & 0x1fff ^ 0x1000) - 0x1000; }; auto clip = [](int q) { return q & 0x2000 ? q | ~1023 : q & 1023; };
        const int a = m7[0], bb = m7[1], c = m7[2], d = m7[3], cx = s13(m7x), cy = s13(m7y), ho = clip(s13(m7h) - cx), vo = clip(s13(m7v) - cy); const int f = r[0x1a]; int y = f & 2 ? 255 - line : line; y &= 255;
        const int bx = ((a * ho) & ~63) + ((bb * vo) & ~63) + ((bb * y) & ~63) + cx * 256, by = ((c * ho) & ~63) + ((d * vo) & ~63) + ((d * y) & ~63) + cy * 256; const u8 z0 = bz[b][0], z1 = bz[b][1];
        for (int X = x0; X < x1; X++) {
            const int x = f & 1 ? 255 - X : X, tx = (bx + a * x) >> 8, ty = (by + c * x) >> 8; int t = 0, q = 0; const bool out = (tx | ty) & ~1023;
            if (out && (f & 0x80)) { if (f & 0x40) q = vram[((ty & 7) << 3) | (tx & 7)] >> 8; } else { t = vram[((ty >> 3 & 127) << 7) | (tx >> 3 & 127)] & 255; q = vram[(t << 6) | ((ty & 7) << 3) | (tx & 7)] >> 8; }
            if (b == 1) { L.idx[PAD + X] = u16(q & 127); L.z[PAD + X] = q & 127 ? (q >> 7 ? z1 : z0) : 0; } else { L.idx[PAD + X] = u16(q); L.z[PAD + X] = q ? z0 : 0; }
        }
    }
    u16 direct(int c) const { return u16((c & 7) << 2 | (c >> 8 & 1) << 1 | (c & 0x38) << 4 | (c >> 9 & 1) << 6 | (c & 0xc0) << 7 | (c >> 10 & 1) << 12); }
    bool win(int layer, int x) const {   // 0-3 backgrounds, 4 sprites, 5 colour
        const int s = r[0x23 + (layer >> 1)] >> (layer & 1) * 4; const bool e1 = s & 2, e2 = s & 8; if (!e1 && !e2) return false;
        const bool a = (x >= r[0x26] && x <= r[0x27]) ^ (s & 1), b = (x >= r[0x28] && x <= r[0x29]) ^ (s >> 2 & 1); if (!e2) return a; if (!e1) return b;
        switch ((layer < 4 ? r[0x2a] >> layer * 2 : r[0x2b] >> (layer - 4) * 2) & 3) { case 0: return a | b; case 1: return a & b; case 2: return a ^ b; default: return !(a ^ b); }
    }
    static u16 blend(u16 a, u16 b, bool sub, bool half) {
        u16 o = 0; for (int s = 0; s < 15; s += 5) { int p = a >> s & 31, q = b >> s & 31, c = sub ? p - q : p + q; if (c < 0) c = 0; if (half) c >>= 1; if (c > 31) c = 31; o |= u16(c << s); } return o;
    }
    struct Prev { u16 c; bool black, math, useSub, half; } prv{};   // the dot before, for hi-res colour math
    void winLine(u8* w, int layer, int x0, int x1) const {   // 1 where the layer's window covers the dot; same rule as win()
        const int s = r[0x23 + (layer >> 1)] >> (layer & 1) * 4; const bool e1 = s & 2, e2 = s & 8; if (!e1 && !e2) { for (int x = x0; x < x1; x++) w[x] = 0; return; }
        const int l1 = r[0x26], r1 = r[0x27], l2 = r[0x28], r2 = r[0x29], i1 = s & 1, i2 = s >> 2 & 1, op = e1 && e2 ? (layer < 4 ? r[0x2a] >> layer * 2 : r[0x2b] >> (layer - 4) * 2) & 3 : e1 ? 4 : 5;
        auto run = [&](auto f) { for (int x = x0; x < x1; x++) w[x] = u8(f(((x >= l1) & (x <= r1)) ^ i1, ((x >= l2) & (x <= r2)) ^ i2)); };
        switch (op) { case 0: run([](int a, int b) { return a | b; }); break; case 1: run([](int a, int b) { return a & b; }); break; case 2: run([](int a, int b) { return a ^ b; }); break; case 3: run([](int a, int b) { return a ^ b ^ 1; }); break; case 4: run([](int a, int) { return a; }); break; default: run([](int, int b) { return b; }); }
    }
    struct Line { u16 idx[256 + 2 * PAD]; u8 z[256 + 2 * PAD], src[256 + 2 * PAD]; };
    // puts a layer on top where it is higher; w: window that hides it, or null. step/off pick half dots in modes 5/6
    // (may also touch up to 31 dots right of x1, which nobody reads)
    static void merge(Line& o, const u16* idx, const u8* z, const u8* w, u8 src, int x0, int x1) {
        u16* oi = o.idx + PAD; u8 *oz_ = o.z + PAD, *os = o.src + PAD;
#ifdef __AVX2__
        const __m256i vs = _mm256_set1_epi8(char(src)), no = _mm256_setzero_si256();
        for (int x = x0; x < x1; x += 32) {
            auto ld = [](const void* q) { return _mm256_loadu_si256(static_cast<const __m256i*>(q)); }; auto st = [](void* q, __m256i k) { _mm256_storeu_si256(static_cast<__m256i*>(q), k); };
            const __m256i a = ld(z + x), b = ld(oz_ + x); __m256i m = _mm256_cmpgt_epi8(a, b); if (w) m = _mm256_and_si256(m, _mm256_cmpeq_epi8(ld(w + x), no)); if (_mm256_testz_si256(m, m)) continue;   // heights are 0-13
            st(oz_ + x, _mm256_blendv_epi8(b, a, m)); st(os + x, _mm256_blendv_epi8(ld(os + x), vs, m));
            const __m256i lo = _mm256_cvtepi8_epi16(_mm256_castsi256_si128(m)), hi = _mm256_cvtepi8_epi16(_mm256_extracti128_si256(m, 1)); st(oi + x, _mm256_blendv_epi8(ld(oi + x), ld(idx + x), lo)); st(oi + x + 16, _mm256_blendv_epi8(ld(oi + x + 16), ld(idx + x + 16), hi));
        }
#else
        for (int x = x0; x < x1; x++) if (z[x] > oz_[x] && !(w && w[x])) oi[x] = idx[x], oz_[x] = z[x], os[x] = src;
#endif
    }
    // 15-bit colours spread so that each channel has room for a carry: red 0-4, blue 10-14, green 21-25
    static u32 wide(u32 c) { return (c | c << 16) & 0x03e07c1f; } static u16 narrow(u32 c) { return u16(c | c >> 16); }
    static u32 mixAdd(u32 a, u32 b, u32 half) { const u32 s = a + b, ov = s & 0x04008020, full = (s | (ov - (ov >> 5))) & 0x03e07c1f, hv = s >> 1 & 0x03e07c1f; return half ? hv : full; }
    static u32 mixSub(u32 a, u32 b, u32 half) { const u32 d = (a | 0x04008020) - b, ok = d & 0x04008020, v_ = d & (ok - (ok >> 5)); return half ? v_ >> 1 & 0x01e03c0f : v_; }
    void draw(int x0, int x1) {
        const int rows = v - 1; u16* row = &frame[size_t(rows * 2 * 512)]; u16* row2 = row + 512; const bool il = interlace(); if (il && field) row = row2;
        if (r[0] & 0x80) { memset(row + x0 * 2, 0, size_t(x1 - x0) * 4); if (!il) memset(row2 + x0 * 2, 0, size_t(x1 - x0) * 4); return; }
        const int mode = r[5] & 7, tm = r[0x2c], ts = r[0x2d], tmw = r[0x2e], tsw = r[0x2f], bright = r[0] & 15; heights(mode); const bool hi = mode == 5 || mode == 6, pseudo = r[0x33] & 8, dc = (r[0x30] & 1) && (mode == 3 || mode == 4 || mode == 7), ext = mode == 7 && (r[0x33] & 0x40), two = hi || pseudo;
        const int ms = (r[6] >> 4) + 1, nb = mode == 0 ? 4 : mode == 1 ? 3 : mode == 6 ? 1 : mode == 7 ? (ext ? 2 : 1) : 2;
        const int xs = x0 == 0 && two ? -1 : x0;   // the dot before the first one is never shown, but hi-res colour math of the first half pixel uses it
        alignas(64) Line M, S; alignas(64) u8 wb[256 + 2 * PAD]; alignas(64) Layer L; u8* const w = wb + PAD;
        for (Line* q : {&M, &S}) { memset(q->idx + PAD + xs, 0, size_t(x1 - xs) * 2); memset(q->z + PAD + xs, 0, size_t(x1 - xs)); memset(q->src + PAD + xs, 5, size_t(x1 - xs)); }
        for (int b = 0; b < nb; b++) {
            const bool onM = tm >> b & 1, onS = ts >> b & 1; if (!onM && !onS) continue; const bool mos = r[6] >> b & 1; const bool wM = onM && (tmw >> b & 1), wS = onS && (tsw >> b & 1);
            const int line = mos ? mosLine : v, from = mos && xs > 0 ? xs - xs % ms : xs; const u16 *iM = L.idx + PAD, *iS = iM; const u8 *zM = L.z + PAD, *zS = zM; u16 hiI[2][256 + 2 * PAD]; u8 hiZ[2][256 + 2 * PAD];
            if (mode == 7) m7Line(L, b, from, x1, r[6] & 1 ? mosLine : line); else if (!hi) bgLine(L, b, mode, from, x1, line);
            else {
                bgLine(L, b, mode, from * 2, x1 * 2, line); const int odd = mos ? 0 : 1;
                for (int x = from; x < x1; x++) { hiI[0][PAD + x] = L.idx[PAD + x * 2]; hiZ[0][PAD + x] = L.z[PAD + x * 2]; hiI[1][PAD + x] = L.idx[PAD + x * 2 + odd]; hiZ[1][PAD + x] = L.z[PAD + x * 2 + odd]; }
                iS = hiI[0] + PAD; zS = hiZ[0] + PAD; iM = hiI[1] + PAD; zM = hiZ[1] + PAD;
            }
            if (xs < 0 && mode != 7 && !(hofs[b] & 7)) { u8 l, q; edgeDot(b, mode, l, q); if (hi && mos) q = l; const_cast<u8*>(zM)[-1] = q; const_cast<u8*>(zS)[-1] = l; }
            if (mos && ms > 1) { auto hold = [&](u16* i, u8* z) { for (int x = from > 0 ? from : 0; x < x1; x++) { const int X = x - x % ms; i[x] = i[X]; z[x] = z[X]; } }; hold(const_cast<u16*>(iM), const_cast<u8*>(zM)); if (hi) hold(const_cast<u16*>(iS), const_cast<u8*>(zS)); }
            if (wM || wS) winLine(w, b, xs, x1); const u8 tag = b == 0 && dc ? 0 : u8(b);
            if (onM) merge(M, iM, zM, wM ? w : nullptr, tag, xs, x1); if (onS) merge(S, iS, zS, wS ? w : nullptr, tag, xs, x1);
        }
        if (nObj && ((tm | ts) & 16)) {
            u16 oiB[256 + 2 * PAD]; u8 ozB[256 + 2 * PAD]; u16* const oi = oiB + PAD; u8* const oz_ = ozB + PAD; oi[-1] = objC[1]; oz_[-1] = objC[1] ? oz[objP[1]] : 0;   // the dot before the picture shows the sprite pixel of column 1 (netlist, tests/causal/objx.cpp)
            for (int x = x0; x < x1; x++) { oi[x] = objC[x]; oz_[x] = objC[x] ? oz[objP[x]] : 0; } const bool wM = (tm & tmw & 16), wS = (ts & tsw & 16); if (wM || wS) winLine(w, 4, xs, x1);
            if (tm & 16) { merge(M, oi, oz_, wM ? w : nullptr, 4, xs, x1); u8* q = M.src + PAD; const u16* i = M.idx + PAD; for (int x = xs; x < x1; x++) q[x] = u8(q[x] + ((q[x] == 4) & (i[x] < 192)) * 2); }   // 6: palettes 0-3, never in colour math
            if (ts & 16) merge(S, oi, oz_, wS ? w : nullptr, 4, xs, x1);
        }
        // colours; index -1 (PAD - 1) holds the dot before
        alignas(64) u32 mc[256 + 2 * PAD], sc[256 + 2 * PAD], out[256 + 2 * PAD], outL[256 + 2 * PAD]; alignas(64) u8 bl[256 + 2 * PAD], ma[256 + 2 * PAD], us[256 + 2 * PAD], hf[256 + 2 * PAD]; const u16 *mi = M.idx + PAD, *si = S.idx + PAD; const u8 *msr = M.src + PAD, *sz = S.z + PAD;
        u32 *MC = mc + PAD, *SC = sc + PAD, *O = out + PAD, *OL = outL + PAD; u8 *BL = bl + PAD, *MA = ma + PAD, *US = us + PAD, *HF = hf + PAD; const bool subMath = r[0x30] & 2; const int mathOn = r[0x31] & 0x3f, pre = r[0x30] >> 4 & 3, clipM = r[0x30] >> 6;
        const bool simple = !two && !(mathOn && pre != 3) && !clipM;
        if (!dc) for (int x = xs; x < x1; x++) MC[x] = cgram[mi[x] & 255]; else for (int x = xs; x < x1; x++) MC[x] = msr[x] == 0 ? direct(mi[x]) : cgram[mi[x] & 255];
        if (simple) {   // nothing but the main screen
            prv = {u16(MC[x1 - 1]), false, false, subMath && sz[x1 - 1], (r[0x31] & 0x40) && !(subMath && !sz[x1 - 1])}; if (pre != 3) { const u8 q = msr[x1 - 1]; prv.math = q != 6 && (r[0x31] >> q & 1); if (pre == 0) {} }
            for (int x = x0; x < x1; x++) O[x] = MC[x];
        } else {
            const u16 sdef = two ? cgram[0] : fixed; const u8* ssr = S.src + PAD; if (subMath || two) for (int x = xs; x < x1; x++) SC[x] = !sz[x] ? sdef : dc && ssr[x] == 0 ? direct(si[x]) : cgram[si[x] & 255]; else for (int x = xs; x < x1; x++) SC[x] = fixed;
            if (r[0x30] & 0xf0) winLine(w, 5, xs, x1); else memset(w + xs, 0, size_t(x1 - xs));
            const u8 b1 = clipM == 1 || clipM == 3, b2 = clipM >= 2, p1 = pre == 1 || pre == 3, p2 = pre >= 2, hOn = (r[0x31] & 0x40) != 0, sm = subMath; u8 can[8]; for (int i = 0; i < 8; i++) can[i] = i != 6 && (mathOn >> i & 1);
            for (int x = xs; x < x1; x++) { const u8 q = w[x]; BL[x] = q ? b2 : b1; MA[x] = (q ? !p2 : !p1) & can[msr[x]]; }
            for (int x = xs; x < x1; x++) { const u8 have = sz[x] != 0; US[x] = sm & have; HF[x] = hOn & !BL[x] & !(sm & !have); }
            const u32 fx = wide(fixed); const bool neg = r[0x31] & 0x80;
            auto mix = [&](auto f) {
                for (int x = x0; x < x1; x++) { const u32 a = BL[x] ? 0 : wide(MC[x]), b = US[x] ? wide(SC[x]) : fx, c = f(a, b, u32(HF[x])); const u32 k = MA[x] ? c : a; O[x] = (k | k >> 16) & 0x7fff; }
                if (two) {   // the left half pixel shows the sub screen, through the same adder, which still holds the main pixel and the settings of the dot before
                    MC[-1 + (x0 - 0)] = x0 == 0 ? cgram[0] : prv.c; if (x0) { BL[x0 - 1] = prv.black; MA[x0 - 1] = prv.math; US[x0 - 1] = prv.useSub; HF[x0 - 1] = prv.half; }
                    for (int x = x0; x < x1; x++) { const u32 a = BL[x - 1] ? 0 : wide(SC[x]), b = US[x - 1] ? wide(MC[x - 1]) : fx, c = f(a, b, u32(HF[x - 1])); const u32 k = MA[x - 1] ? c : a; OL[x] = (k | k >> 16) & 0x7fff; }
                }
            };
            neg ? mix(mixSub) : mix(mixAdd); prv = {u16(MC[x1 - 1]), bool(BL[x1 - 1]), bool(MA[x1 - 1]), bool(US[x1 - 1]), bool(HF[x1 - 1])};
        }
        auto dimLine = [&](u32* p) { if (!bright) memset(p + x0, 0, size_t(x1 - x0) * 4); else for (int x = x0; x < x1; x++) { const u32 k = wide(p[x]) * u32(bright + 1) >> 4 & 0x03e07c1f; p[x] = (k | k >> 16) & 0x7fff; } };
        if (bright != 15) { dimLine(O); if (two) dimLine(OL); } const u32* left = two ? OL : O;
        for (int x = x0; x < x1; x++) { const u32 t = left[x] | O[x] << 16; memcpy(row + x * 2, &t, 4); } if (!il) memcpy(row2 + x0 * 2, row + x0 * 2, size_t(x1 - x0) * 4);
    }
    static u16 dim(u16 c, int b) { if (!b) return 0; u16 o = 0; for (int s = 0; s < 15; s += 5) o |= u16(((c >> s & 31) * (b + 1) / 16) << s); return o; }
};
}
