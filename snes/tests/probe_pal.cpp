// probe_pal <pal> <setini hex> <fields>: line lengths, lines per field, field pin and vertical blank of the two PPU chips
#include "../src/switch/snes_video_board.h"
int main(int ac, char** av) {
    sw::VideoBoard b; const bool pal = atoi(av[1]); const int si = strtol(av[2], 0, 16), n = atoi(av[3]); if (pal) { b.p1.pullHigh(b.p1.node("palmode")); b.p2.pullHigh(b.p2.node("palmode")); b.p1.recalc(); b.p2.recalc(); b.settle(); }
    b.idle = 2; b.write(0, 0x80); for (int r = 1; r < 0x34; r++) if (r != 4 && r != 0x18 && r != 0x19 && r != 0x22) b.write(r, 0); b.write(0x33, si); b.write(0, 0x0f);
    sw::NodeId vn[9], hn[9]; for (int i = 0; i < 9; i++) { vn[i] = b.p2.node("_opvct" + std::to_string(i)); hn[i] = b.p2.node("_ophct" + std::to_string(i)); } const auto fd = b.p1.node("field"), vb = b.p2.node("_vblank");
    auto V = [&] { int v = 0; for (int i = 0; i < 9; i++) v |= b.p2.isHigh(vn[i]) << i; return v; }; auto H = [&] { int v = 0; for (int i = 0; i < 9; i++) v |= b.p2.isHigh(hn[i]) << i; return v; };
    int lv = V(), lh = H(), lvb = -1, lf = -1, from = -1, last = -1, done = 0, dots = 0, maxh = 0; uint64_t t = b.halves, field = b.halves, hs = b.halves; std::string odd;
    while (done <= n) {
        b.half(); const int h = H(), v = V(), f = b.p1.isHigh(fd), vv = b.p2.isHigh(vb);
        if (vv != lvb) { printf("  vblank node %d at line %d dot %d\n", vv, v, h); lvb = vv; } if (f != lf) { printf("  field pin %d at line %d dot %d\n", f, v, h); lf = f; }
        if (h != lh) { if (h > maxh) maxh = h; const int len = int(b.halves - hs); if (len != 8) odd += " " + std::to_string(lh) + ":" + std::to_string(len / 2.0).substr(0, 3); hs = b.halves; lh = h; }
        if (v != lv) {
            static std::string lastOdd; const int len = int(b.halves - t) / 2; if (len != last || odd != lastOdd) { printf("line %d: %d clocks, last dot %d, long dots%s\n", lv, len, maxh, odd.c_str()); last = len; lastOdd = odd; } t = b.halves; odd.clear(); maxh = 0;
            if (v == 0) { printf("== field of %.1f clocks, last line %d\n", (b.halves - field) / 2.0, lv); field = b.halves; done++; fflush(stdout); } lv = v;
        }
    }
}
