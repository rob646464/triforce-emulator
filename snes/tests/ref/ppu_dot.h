// S-PPU1 + S-PPU2, fast version. A line is drawn in pieces: every register write first
// draws up to the dot the beam has reached, so mid-line changes land where they happen.
// Reference for every rule here: the transistor netlists (src/switch, tests/frame.cpp).

#include <cstdint>
#include <cstring>
#include <vector>

namespace ref {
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

    void reset() { memset(r, 0, sizeof r); r[0] = 0x80; r[0x15] = 0; }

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
        drawn = 0; if (v == 1) mosCount = 0;
        if (v >= 1) { if (mosCount == 0) { mosCount = (r[6] >> 4) + 1; mosLine = v; } mosCount--; }
    }
    void drawTo(int x) { if (x > 256) x = 256; if (v >= 1 && v < vdisp() && x > drawn) { draw(drawn, x); drawn = x; } }
    void lineEnd() { drawTo(256); if (v < vdisp() - 1) evalSprites(); else nObj = 0; }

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
public:
    u8 objC[256] = {}, objP[256] = {}; int nObj = 0;   // colour index (0 = none) and priority
    void evalSprites() {
        nObj = 0; memset(objC, 0, sizeof objC); if (r[0] & 0x80) return;
        static constexpr u8 W[8][2] = {{8, 16}, {8, 32}, {8, 64}, {16, 32}, {16, 64}, {32, 64}, {16, 32}, {16, 32}}, HT[8][2] = {{8, 16}, {8, 32}, {8, 64}, {16, 32}, {16, 64}, {32, 64}, {32, 64}, {32, 32}};
        // Sizes 6 and 7 (16x32/32x64, 16x32/32x32) switch on two of the chip's size signals at once. The smaller
        // ends a row of tiles, the larger decides whether the sprite is on the screen: XW. (5C77 netlist, 22713-23491, 22150.)
        static constexpr u8 XW[8][2] = {{8, 16}, {8, 32}, {8, 64}, {16, 32}, {16, 64}, {32, 64}, {32, 64}, {32, 32}};
        const int sz = r[1] >> 5; int list[32], n = 0;
        for (int k = 0; k < 128; k++) {
            const int i = (firstObj + k) & 127, hi = oam[512 + (i >> 2)] >> (i & 3) * 2, big = hi >> 1 & 1, x = oam[i * 4] | (hi & 1) << 8, w = XW[sz][big]; int h = HT[sz][big]; if (r[0x33] & 2) h = sz >= 6 && !big ? 8 : h >> 1;   // interlaced 16x32: its "16" signal wins, 8 lines (5C77, 22185)
            if (x > 256 && x + w - 1 < 512) continue; if (((v - oam[i * 4 + 1]) & 255) >= h) continue;
            if (n == 32) { rangeOver = true; break; } list[n++] = i;
        }
        int tiles = 0; const int base = (r[1] & 7) << 13, gap = ((r[1] >> 3 & 3) + 1) << 12;
        struct T { int x; u32 bits[2]; u8 pal, pri, flip; } tl[34];
        for (int k = n; k-- > 0;) {
            const int i = list[k]; const u8* o = oam + i * 4; const int hi = oam[512 + (i >> 2)] >> (i & 3) * 2, big = hi >> 1 & 1, w = W[sz][big], h = HT[sz][big], at = o[3]; int x = o[0] | (hi & 1) << 8; if (x >= 256) x -= 512;
            int y = (v - o[1]) & 255; if (r[0x33] & 2) y = y * 2 + field;
            if (at & 0x80) { if (w == h) y = h - 1 - y; else y = y < w ? w - 1 - y : w + (w - 1) - (y - w); }
            const int tx = o[2] & 15, ty = (o[2] >> 4) + (y >> 3) & 15, nt = at & 1 ? gap : 0;
            for (int c = x >= 0 || x == -256 ? 0 : -x >> 3, last = 0; !last; c++) {
                const int sx = x + c * 8; if (sx >= 256) break; last = (c & (w >> 3) - 1) == (w >> 3) - 1;
                if (tiles == 34) { timeOver = true; break; }
                const int col = at & 0x40 ? c ^ (w >> 3) - 1 : c, a = base + nt + (ty << 8) + (((tx + col) & 15) << 4) + (y & 7);
#ifdef PPU_TRACE
                printf(" %04x(s%d x%d)", a & 0x7fff, i, sx);
#endif
                tl[tiles++] = {sx, {vram[a & 0x7fff], vram[(a + 8) & 0x7fff]}, u8(at >> 1 & 7), u8(at >> 4 & 3), u8(at >> 6 & 1)};
            }
        }
        for (int t = 0; t < tiles; t++) for (int p = 0; p < 8; p++) {   // later = earlier in OAM order = on top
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
    // colour index + priority of background b at screen column px (0..255, or 0..511 in modes 5/6)
    int bgPixel(int b, int mode, int px, int line, int& pri) const {
        const bool hi = mode == 5 || mode == 6, big = r[5] >> (4 + b) & 1, w16 = big || hi; int h = hofs[b] & 0x3ff, vo = vofs[b] & 0x3ff; const int sx = hi ? px >> 1 : px;
        if (mode == 2 || mode == 4 || mode == 6) {
            const int c = (sx + (hofs[b] & 7)) >> 3;
            if (c >= 1) {
                const int hx = (hofs[2] & 0x3f8) + (c - 1) * 8, en = 0x2000 << b; const bool b16 = r[5] >> 6 & 1, bw = b16 && !hi; const u16 e = mapEntry(2, hx, vofs[2] & 0x3ff, bw, b16);
                if (mode == 4) { if (e & en) { if (e & 0x8000) vo = e & 0x3ff; else h = (e & 0x3f8) | (h & 7); } }
                else { const u16 e2 = mapEntry(2, hx, (vofs[2] & 0x3ff) + 8, bw, b16); if (e & en) h = (e & 0x3f8) | (h & 7); if (e2 & en) vo = e2 & 0x3ff; }
            }
        }
        int x = hi ? px + h * 2 : px + h, y = line + vo; if (hi && interlace()) y = line * 2 + field + vo;
        const u16 m = mapEntry(b, x, y, w16, big); pri = m >> 13 & 1; int t = m & 0x3ff, fx = x & 7, fy = y & 7;
        if (w16 && ((x >> 3 & 1) ^ (m >> 14 & 1))) t++; if (big && ((y >> 3 & 1) ^ (m >> 15 & 1))) t += 16;
        if (m & 0x4000) fx = 7 - fx; if (m & 0x8000) fy = 7 - fy;
        const int bpp = bppOf(mode, b), a = ((r[0x0b + (b >> 1)] >> (b & 1) * 4 & 7) << 12) + (t & 0x3ff) * bpp * 4 + fy, s = 7 - fx; int c = 0;
        for (int p = 0; p < bpp; p += 2) { const u16 w = vram[(a + p * 4) & 0x7fff]; c |= (w >> s & 1) << p | (w >> (s + 8) & 1) << (p + 1); }
        if (!c) return 0; if (bpp == 8) return c | (m >> 10 & 7) << 8; return c + (m >> 10 & 7) * (1 << bpp) + (mode == 0 ? b * 32 : 0);
    }
    int mode7Pixel(int X, int line) const {
        auto s13 = [](int q) { return (q & 0x1fff ^ 0x1000) - 0x1000; }; auto clip = [](int q) { return q & 0x2000 ? q | ~1023 : q & 1023; };
        const int a = m7[0], b = m7[1], c = m7[2], d = m7[3], cx = s13(m7x), cy = s13(m7y), ho = clip(s13(m7h) - cx), vo = clip(s13(m7v) - cy); const int f = r[0x1a]; int x = f & 1 ? 255 - X : X, y = f & 2 ? 255 - line : line; y &= 255;
        const int px = ((a * ho) & ~63) + ((b * vo) & ~63) + ((b * y) & ~63) + cx * 256 + a * x, py = ((c * ho) & ~63) + ((d * vo) & ~63) + ((d * y) & ~63) + cy * 256 + c * x;
        const int tx = px >> 8, ty = py >> 8; int t = 0; const bool out = (tx | ty) & ~1023;
        if (out && (f & 0x80)) { if (!(f & 0x40)) return 0; } else t = vram[((ty >> 3 & 127) << 7) | (tx >> 3 & 127)] & 255;
        return vram[(t << 6) | ((ty & 7) << 3) | (tx & 7)] >> 8;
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
    void draw(int x0, int x1) {
        const int rows = v - 1; u16* row = &frame[size_t(rows * 2 * 512)]; u16* row2 = row + 512; const bool il = interlace(); if (il && field) row = row2;
        auto put = [&](int x, u16 l, u16 rr) { row[x * 2] = l; row[x * 2 + 1] = rr; if (!il) { row2[x * 2] = l; row2[x * 2 + 1] = rr; } };
        if (r[0] & 0x80) { for (int x = x0; x < x1; x++) put(x, 0, 0); return; }
        const int mode = r[5] & 7, tm = r[0x2c], ts = r[0x2d], tmw = r[0x2e], tsw = r[0x2f], bright = r[0] & 15; heights(mode); const bool hi = mode == 5 || mode == 6, pseudo = r[0x33] & 8, dc = r[0x30] & 1, ext = mode == 7 && (r[0x33] & 0x40);
        const int ms = (r[6] >> 4) + 1, nb = mode == 0 ? 4 : mode == 1 ? 3 : mode == 6 ? 1 : mode == 7 ? (ext ? 2 : 1) : 2;
        // The dot before the first one is never shown, but hi-res colour math of the first half pixel uses it.
        for (int x = x0 == 0 && (hi || pseudo) ? -1 : x0; x < x1; x++) {
            Px main{cgram[0], 0, 5}, sub{fixed, 0, 5}; if (hi || pseudo) sub.c = cgram[0];
            for (int b = 0; b < nb; b++) {
                if (!((tm | ts) >> b & 1)) continue; const bool mos = r[6] >> b & 1; const int X = mos && x > 0 ? x - x % ms : x, line = mos ? mosLine : v; int pri = 0, c, c2;
                if (mode == 7) { c = mode7Pixel((r[6] & 1) && (b == 0 || mos) && x > 0 ? x - x % ms : X, (r[6] & 1) ? mosLine : line); if (b == 1) { pri = c >> 7; c &= 127; } c2 = c; }
                else if (hi) { int p2; c2 = bgPixel(b, mode, X * 2, line, p2); c = bgPixel(b, mode, X * 2 + (mos ? 0 : 1), line, pri); if (c2 && (ts >> b & 1) && bz[b][p2] > sub.z && !((tsw >> b & 1) && win(b, x))) sub = {cgram[c2 & 255], bz[b][p2], u8(b)}; }
                else c2 = c = bgPixel(b, mode, X, line, pri);
                if (!c) continue; const int z = bz[b][pri]; if (z <= main.z && z <= sub.z) continue; const bool w = ((tmw | tsw) >> b & 1) && win(b, x);
                const u16 col = b == 0 && dc && (mode == 3 || mode == 4 || mode == 7) ? direct(c) : cgram[c & 255];
                if ((tm >> b & 1) && z > main.z && !((tmw >> b & 1) && w)) main = {col, u8(z), u8(b)};
                if (!hi && (ts >> b & 1) && z > sub.z && !((tsw >> b & 1) && w)) sub = {col, u8(z), u8(b)};
            }
            if (nObj && x >= 0 && objC[x] && ((tm | ts) & 16)) {
                const int z = oz[objP[x]]; const bool w = ((tmw | tsw) & 16) && win(4, x); const u8 src = objC[x] >= 192 ? 4 : 6;
                if ((tm & 16) && z > main.z && !((tmw & 16) && w)) main = {cgram[objC[x]], u8(z), src};
                if ((ts & 16) && z > sub.z && !((tsw & 16) && w)) sub = {cgram[objC[x]], u8(z), src};
            }
            const bool cw = (r[0x30] & 0xf0) && win(5, x); auto area = [&](int m) { return m == 0 ? false : m == 1 ? !cw : m == 2 ? cw : true; };
            const bool black = area(r[0x30] >> 6), useSub = (r[0x30] & 2) && sub.z; const bool math = !area(r[0x30] >> 4 & 3) && main.src != 6 && (r[0x31] >> main.src & 1);   // bits 4-5: where math is prevented
            const bool half = (r[0x31] & 0x40) && !black && !((r[0x30] & 2) && !sub.z), neg = r[0x31] & 0x80;
            u16 c = black ? 0 : main.c, l; if (math) c = blend(c, useSub ? sub.c : fixed, neg, half);
            // In hi-res the left half pixel shows the sub screen. It goes through the same adder, which at that
            // moment still holds the main pixel and the settings of the dot before.
            if (hi || pseudo) { l = prv.black ? 0 : sub.c; if (prv.math) l = blend(l, prv.useSub ? prv.c : fixed, neg, prv.half); } else l = c;
            prv = {x < 0 ? cgram[0] : main.c, black, math, useSub, half}; if (x < 0) continue;   // off the left edge the colour is still the backdrop, the flags are real
            if (bright != 15) { c = dim(c, bright); l = dim(l, bright); } put(x, l, c);
        }
    }
    static u16 dim(u16 c, int b) { if (!b) return 0; u16 o = 0; for (int s = 0; s < 15; s += 5) o |= u16(((c >> s & 31) * (b + 1) / 16) << s); return o; }
};
}
