// When, during the 68 sprite fetches of a line, does a write to OBSEL / INIDISP / SETINI take effect?
// 32 sprites of 8x8, tile 0, on every line; the write ends at a different clock on each line.
#include "../src/switch/snes_video_board.h"
using namespace sw;
int main(int ac, char** av) {
    const int lo_ = getenv("LO") ? atoi(getenv("LO")) : 20, hi_ = getenv("HI") ? atoi(getenv("HI")) : 30;
    static VideoBoard b; const int reg = ac > 1 ? strtol(av[1], 0, 16) : 1, v0 = ac > 2 ? strtol(av[2], 0, 16) : 3, v1 = ac > 3 ? strtol(av[3], 0, 16) : 0, obsel = ac > 4 ? strtol(av[4], 0, 16) : 3;
    auto V = [&] { return int(b.p2.readBits("_opvct", 9)); }; auto H = [&] { return int(b.p2.readBits("_ophct", 9)); };
    b.idle = 2; b.write(0, 0x80); for (int r = 1; r < 0x34; r++) if (r != 4 && r != 0x18 && r != 0x19 && r != 0x22) { b.write(r, 0); if (r >= 0x0d && r < 0x15) b.write(r, 0); }
    b.write(1, obsel); b.write(2, 0); b.write(3, 0); for (int i = 0; i < 128; i++) { b.write(4, i < 32 ? i * 8 : 0); b.write(4, i < 32 ? 0 : 240); b.write(4, i & 31); b.write(4, 0x30); } for (int i = 0; i < 32; i++) b.write(4, i < 8 ? 0xaa * (obsel >> 5 == 0 && ac > 5) : 0);
    b.write(0x2c, 0x10); b.write(reg, v0); if (reg) b.write(0, 15);
    b.p1.pullLow(b.p1.node("/extsync")); b.write(0x33, 0x80); for (int i = 0; i < 4000 && V(); i++) b.half(); b.write(0x33, reg == 0x33 ? v0 : 0); b.p1.pullHigh(b.p1.node("/extsync")); b.p1.recalc();
    b.idle = 0; while (V() != 1) b.half();
    for (int n = 0; n < 24; n++) {
        const int ew = getenv("EARLY") ? atoi(getenv("EARLY")) : 260; while (H() != ew) b.half(); const int v = V(); b.write(reg, v0); while (H() != 272) b.half(); const uint64_t t0 = b.halves; std::string s; int la = -2; bool done = false; const int at = 100 + n;   // clocks after the start of dot 272
        // a write cycle: address 2 clocks, /PAWR low 4 clocks
        for (int k = 0; k < 290 * 2; k++) {
            const int c = k / 2; if (!(k & 1)) {
                if (c == at - 6) { b.addr(reg); for (int i = 0; i < 8; i++) { b.set(b.p1, b.d1[i], v1 >> i & 1); b.set(b.p2, b.d2[i], v1 >> i & 1); } b.p1.recalc(); b.p2.recalc(); }
                if (c == at - 4) { b.set(b.p1, b.wr1, 0); b.set(b.p2, b.wr2, 0); b.p1.recalc(); b.p2.recalc(); b.settle(); }
                if (c == at) { b.set(b.p1, b.wr1, 1); b.set(b.p2, b.wr2, 1); b.p1.recalc(); b.p2.recalc(); b.settle(); for (int i = 0; i < 8; i++) { b.flt(b.p1, b.d1[i]); b.flt(b.p2, b.d2[i]); } b.p1.recalc(); b.p2.recalc(); b.settle(); done = true; } }
            b.half(); const int a = b.vaddr(0) | b.p1.isHigh(b.vrd) << 15; if (a != la && c > at - lo_ && c < at + hi_) { char q[40]; snprintf(q, 40, " %+d:%04x(%d)", c - at, a, H()); s += q; } la = a; }
        printf("V%d write ends %d (dot %.2f):%s\n", v, at, 272 + at / 4.0, s.c_str());
    }
}
