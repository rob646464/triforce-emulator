// Mosaic line latch of the 5C77 around the start of lines 1-6 (size 4): is the enable ever high when the circuit is settled?
#include "../src/switch/snes_video_board.h"
int main() { sw::VideoBoard b; b.idle = 2; auto V = [&] { return b.p2.readBits("_opvct", 9); };
    b.write(0x33, 0x80); auto sync = [&] { b.p1.pullLow(b.p1.node("/extsync")); b.p1.recalc(); for (int i = 0; i < 4000 && V(); i++) b.half(); b.p1.pullHigh(b.p1.node("/extsync")); b.p1.recalc(); }; sync();
    b.write(0, 0x80); b.write(5, 0); b.write(6, 0x31); b.write(0x0e, 0); b.write(0x0e, 0); b.write(0, 15); sync(); int last = -1;
    while (V() < 7) { b.half(); auto g = [&](const char* n) { return int(b.p1.isHigh(b.p1.node(n))); }; int s = g("_bg1_mosaic_vlatch") | g("_/th0+") << 1 | g("_/tv2+") << 2 | b.p1.isHigh(20118) << 3 | b.p1.isHigh(28579) << 4;
        if (s != last) printf("V%d H%d half %llu: latch %d /th0 %d /tv2 %d vblank-latch %d counter-zero %d\n", V(), b.p2.readBits("_ophct", 9), (unsigned long long)b.halves, s & 1, s >> 1 & 1, s >> 2 & 1, s >> 3 & 1, s >> 4 & 1); last = s; } }
