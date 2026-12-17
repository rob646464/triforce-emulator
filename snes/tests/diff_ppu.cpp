// diff_ppu <seed> <mode> <features hex> <lines>: a random scene on the transistor-level PPU1 + PPU2 and on
// the fast Ppu, every pixel compared. Features: 1 windows, 2 colour math, 4 mosaic, 8 sprites, 10 SETINI
// extras, 20 big tiles, 40 sub screen, 80 all 16-bit junk in scroll/matrix registers.
#include "../src/switch/snes_video_board.h"
#include "../src/core/ppu.h"
#include <chrono>
#include <memory>
static uint32_t rs; static uint32_t rnd() { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
int main(int ac, char** av) {
    if (ac < 5) return 1; const int seed = atoi(av[1]), mode = atoi(av[2]), ft = int(strtol(av[3], 0, 16)), lines = atoi(av[4]); rs = uint32_t(seed * 7919 + mode * 104729 + 1); for (int i = 0; i < 20; i++) rnd();
    auto t0 = std::chrono::steady_clock::now(); auto f = std::make_unique<snes::Ppu>(); sw::VideoBoard b; auto& p = *f; p.reset(); p.v = 230;
    for (int i = 0; i < 0x8000; i++) { uint32_t r = rnd(); uint16_t w = uint16_t(r & rnd()); if (!(rnd() & 3)) w &= uint16_t(rnd()); if (mode == 7) w = uint16_t(rnd() & (rnd() & 1 ? 0xffff : 0x0fff)); p.vram[i] = w; b.vram[0][i] = w & 255; b.vram[1][i] = w >> 8; }
    sw::NodeId hn[9], vn[9]; for (int i = 0; i < 9; i++) { hn[i] = b.p2.node("_ophct" + std::to_string(i)); vn[i] = b.p2.node("_opvct" + std::to_string(i)); } auto ctr = [&](sw::NodeId* n) { int v = 0; for (int i = 0; i < 9; i++) v |= b.p2.isHigh(n[i]) << i; return v; };
    // /EXTSYNC restarts the frame. The chip arms its mosaic line counter at line 240 or on reset and lets it go at
    // line 2, so after the reset the frame is restarted whenever it reaches line 1 until all registers are filled.
    auto sync = [&] { b.p1.pullLow(b.p1.node("/extsync")); b.p1.recalc(); for (int i = 0; i < 4000 && ctr(vn); i++) b.half(); b.p1.pullHigh(b.p1.node("/extsync")); b.p1.recalc(); }; bool held = false;
    auto W = [&](int a, int v) { if (held && ctr(vn)) sync(); b.write(a, v & 255); p.write(a, uint8_t(v)); }; b.idle = 2;
    W(0x00, 0x80); for (int r = 1; r < 0x34; r++) if (r != 4 && r != 0x18 && r != 0x19 && r != 0x22) { W(r, 0); if (r >= 0x0d && r < 0x15) W(r, 0); }
    W(0x33, 0x80); sync(); held = true;
    W(0x21, 0); for (int i = 0; i < 512; i++) W(0x22, rnd()); for (int i = 0; i < 128; i++) { W(4, rnd()); W(4, ft & 8 ? (rnd() & 1 ? rnd() % 16 : 250 + rnd() % 40) : 240); W(4, rnd()); W(4, rnd()); } for (int i = 0; i < 32; i++) W(4, rnd());
    W(2, rnd()); W(3, rnd() & 0x80); W(1, rnd()); W(5, mode | (rnd() & 8) | (ft & 0x20 ? rnd() & 0xf0 : 0)); if (ft & 4) W(6, rnd() | (rnd() & 3 ? 0 : 0xf0));
    for (int i = 7; i < 11; i++) W(i, rnd()); W(0x0b, rnd()); W(0x0c, rnd()); for (int i = 0x0d; i < 0x15; i++) { W(i, getenv("FINE0") && (i & 1) ? rnd() & 0xf8 : rnd()); W(i, ft & 0x80 ? rnd() : rnd() & 3); }
    W(0x1a, rnd()); for (int i = 0x1b; i < 0x21; i++) { W(i, rnd()); W(i, ft & 0x80 ? rnd() : i < 0x1f ? (rnd() & 1 ? rnd() & 3 : 0xfe) : rnd() & 3); }
    if (ft & 1) { for (int i = 0x23; i < 0x2c; i++) W(i, rnd()); W(0x2e, rnd()); W(0x2f, rnd()); }
    W(0x2c, ft & 0x108 ? 0x1f & (rnd() | 0x11) : 0x0f & (rnd() | 1)); if (ft & 0x42) W(0x2d, rnd() & (ft & 8 ? 0x1f : 0x0f)); if (mode == 5 || mode == 6) W(0x2d, (rnd() | 1) & (ft & 8 ? 255 : 0x0f));   // sprites only in scenes meant for them: they need FULL=1
    int cg = 0; if (ft & 2) { cg = rnd() & 0xf2; W(0x31, rnd()); for (int i = 0; i < 3; i++) W(0x32, (0x20 << i) | (rnd() & 31)); } if (ft & 0x80) cg |= rnd() & 1; if ((cg & 0xc0) == 0xc0 && seed % 8) cg &= 0x7f;   // "always black" makes most pictures one flat colour: keep it rare
    W(0x30, cg); int si = ft & 0x10 ? rnd() & (mode == 7 ? 0x4a : 0x0a) : 0;   // EXTBG outside mode 7 shows video memory bus bytes: not modelled
    printf("seed %d mode %d ft %02x:", seed, mode, ft); for (int i = 0; i < 0x34; i++) printf(" %02x", p.r[i]); printf(" setini %02x\n", si);
    if (ctr(vn)) sync(); W(0, 0x0f); if (getenv("SI")) si |= int(strtol(getenv("SI"), 0, 16)); b.write(0x33, si | 0x80); p.write(0x33, uint8_t(si)); while (ctr(hn) != 1) b.half(); sync();   // a whole line 0, so that the sprite search for line 1 is complete
    b.write(0x33, si);
    if (getenv("FULL")) { held = false; while (ctr(vn) < 250) b.clocks(64); while (ctr(vn) != 0) b.half(); }   // a whole natural frame first
    const int v0 = ctr(vn); if (v0 != 0) { printf("SETUP: line %d after sync\n", v0); return 2; }
    std::vector<std::vector<uint16_t>> raw(size_t(lines + 1)); int lv = 0; long guard = 0; std::vector<int> h0(size_t(lines + 1), -1);
    const bool spr = getenv("SPR"); if (spr) for (int i = 0; i < 128; i++) { const int hi = p.oam[512 + i / 4] >> (i & 3) * 2; printf("s%d x%d %c t%x a%02x y%d\n", i, p.oam[i * 4] | (hi & 1) << 8, hi & 2 ? 'B' : 's', p.oam[i * 4 + 2], p.oam[i * 4 + 3], p.oam[i * 4 + 1]); } int la = -1;
    while (ctr(vn) <= lines && guard++ < 1364L * 2 * (lines + 3)) { b.half(); const int v = ctr(vn), h = ctr(hn); if (v > lines) break; if (v != lv || (spr && la < 0)) { lv = v; if (spr) printf("\nline %d:", v); } if (spr && (h >= 270 || h < 12)) { const int a = b.vaddr(0); if (a != la) printf(" %d:%04x", h, a); la = a; } if (h == 12 && h0[size_t(v)] < 0) h0[size_t(v)] = int(raw[size_t(v)].size()); raw[size_t(v)].push_back(uint16_t(b.color())); }
    p.field = b.p1.isHigh(b.p1.node("field")); p.v = 0; p.lineStart(); p.lineEnd(); for (int v = 1; v <= lines; v++) { p.v = v; if (spr) { const int sz = p.r[1] >> 5; printf("\nwant for V%d:", v); } p.lineStart(); if (v == 2) p.mosLine = 2;   /* zero-delay glitch on line 2, see tests/probe_mos.cpp */ p.lineEnd(); }
    // pixel x, left/right half, starts at clock 4x + c0 after dot 12 (8 samples per dot)
    int best = -1, off = 0, total = lines * 512; for (int o = 40; o < 140; o++) { int ok = 0; for (int v = 1; v <= lines; v++) { const auto& R = raw[size_t(v)]; const int z = h0[size_t(v)]; for (int x = 0; x < 512; x++) { const size_t k = size_t(z + o + x * 4); ok += k < R.size() && R[k] == p.frame[size_t((v - 1) * 1024 + x)]; } } if (ok > best) best = ok, off = o; }
    if (getenv("DUMP")) { FILE* q = fopen(getenv("DUMP"), "wb"); fwrite(&lines, 4, 1, q); fwrite(p.r, 1, 64, q); fwrite(p.vram, 2, 0x8000, q); fwrite(p.cgram, 2, 256, q); for (int i = 0; i < 4; i++) { int a = p.hofs[i], b_ = p.vofs[i]; fwrite(&a, 4, 1, q); fwrite(&b_, 4, 1, q); } fwrite(&p.fixed, 2, 1, q); for (int v = 1; v <= lines; v++) for (int x = 0; x < 512; x++) { uint16_t a = raw[size_t(v)][size_t(h0[size_t(v)] + off + x * 4)], c = p.frame[size_t((v - 1) * 1024 + x)]; fwrite(&a, 2, 1, q); fwrite(&c, 2, 1, q); } fclose(q); }
    printf("%s seed %d mode %d ft %02x: %d of %d half pixels (offset %d), %.0f s\n", best == total ? "OK  " : "DIFF", seed, mode, ft, best, total, off, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()); int n = 0;
    for (int v = 1; v <= lines; v++) { int c = 0, first = -1; for (int x = 0; x < 512; x++) if (raw[size_t(v)][size_t(h0[size_t(v)] + off + x * 4)] != p.frame[size_t((v - 1) * 1024 + x)]) { c++; if (first < 0) first = x; } if (c && n++ < 12) { printf(" V%d: %d wrong, first at x=%d.%d chip", v, c, first >> 1, first & 1); for (int x = first & ~1; x < (first & ~1) + 16 && x < 512; x += 2) printf(" %04x", raw[size_t(v)][size_t(h0[size_t(v)] + off + x * 4)]); printf(" | odd"); for (int x = first | 1; x < (first | 1) + 16 && x < 512; x += 2) printf(" %04x", raw[size_t(v)][size_t(h0[size_t(v)] + off + x * 4)]); printf("\n      fast"); for (int x = first & ~1; x < (first & ~1) + 16 && x < 512; x += 2) printf(" %04x", p.frame[size_t((v - 1) * 1024 + x)]); printf(" | odd"); for (int x = first | 1; x < (first | 1) + 16 && x < 512; x += 2) printf(" %04x", p.frame[size_t((v - 1) * 1024 + x)]); puts(""); } }
    if (best != total) for (int v = 1; v <= lines; v++) {   // which source line does the chip show on each row?
        printf(" V%d shows", v); for (int L = 0; L < lines + 4; L++) { p.v = v; p.mosCount = 5; p.mosLine = L; p.drawn = 0; p.drawTo(256); int ok = 0; for (int x = 0; x < 512; x++) ok += raw[size_t(v)][size_t(h0[size_t(v)] + off + x * 4)] == p.frame[size_t((v - 1) * 1024 + x)]; if (ok >= 400) printf(" %d(%d)", L, ok); } puts(""); }
    if ((ft & 0x100) && best != total) { const int f0 = p.firstObj; printf(" first sprite %d; fits per row:", f0); for (int v = 1; v <= lines; v++) { printf(" V%d:", v); for (int F = 0; F < 128; F++) { p.firstObj = F; p.v = v - 1; p.evalSprites(); p.v = v; p.drawn = 0; p.drawTo(256); int ok = 0; for (int x = 0; x < 512; x++) ok += raw[size_t(v)][size_t(h0[size_t(v)] + off + x * 4)] == p.frame[size_t((v - 1) * 1024 + x)]; if (ok == 512) printf(" %d", F); } } puts(""); }
    { std::vector<int> seen(65536); int nc = 0; for (int v = 1; v <= lines; v++) for (int x = 0; x < 512; x++) nc += !seen[raw[size_t(v)][size_t(h0[size_t(v)] + off + x * 4)]]++; printf("COLOURS %d%s\n", nc, nc < 3 ? "  (flat picture: proves nothing)" : ""); }
    return best != total;
}
