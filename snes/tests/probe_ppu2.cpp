#include "../src/switch/ppu2_board.h"
#include <chrono>
using namespace sw;
int main() {
    Ppu2Board b; Chip& c = b.c;
    uint64_t r0 = c.recalcCount(); auto t0 = std::chrono::steady_clock::now();
    const char* w[] = {"_/dclk2", "_/dclk4", "/5mout", "/resout0", "/resout1"};
    for (int i = 0; i < 24; i++) { b.half(); printf("h%2d ", i); for (auto n : w) printf("%s=%d ", n, c.isHigh(c.node(n))); printf("H=%d V=%d\n", c.readBits("_ophct", 9), c.readBits("_opvct", 9)); }
    printf("ver %02x %02x\n", b.read(0x3f), b.read(0x3f));
    // CGRAM
    b.write(0x00, 0x8f);
    b.write(0x21, 0); for (int i = 0; i < 512; i++) b.write(0x22, (i & 1) ? (i * 13 >> 3) & 0x7f : (i * 7 + 3) & 0xff);
    b.write(0x21, 0); int bad = 0; for (int i = 0; i < 512; i++) { int e = (i & 1) ? (i * 13 >> 3) & 0x7f : (i * 7 + 3) & 0xff, g = b.read(0x3b); if (i & 1) g &= 0x7f; if (g != e && bad++ < 8) printf("cg %d got %02x want %02x\n", i, g, e); }
    printf("cgram bad %d/512\n", bad);
    // horizontal counter with /hcld every 1364 clocks
    int ph = -1, pb = -1;
    for (int l = 0; l < 3; l++) {
        c.setLow(b.hcld); if (!l) c.setLow(b.vcld); b.clocks(4); c.setHigh(b.hcld); c.setHigh(b.vcld);
        int mx = 0;
        for (int k = 4; k < 1364; k++) { b.clocks(1); int h = c.readBits("_ophct", 9); if (h > mx) mx = h;
            int hb = c.isHigh(c.node("hblank")) | c.isHigh(c.node("/burst")) << 1 | c.isHigh(c.node("/csync")) << 2 | c.isHigh(c.node("vblank")) << 3;
            if (hb != pb) printf("line %d clk %d H=%d V=%d hblank=%d /burst=%d /csync=%d vblank=%d\n", l, k, h, c.readBits("_opvct", 9), hb & 1, hb >> 1 & 1, hb >> 2 & 1, hb >> 3); pb = hb; }
        printf("line %d max H %d V %d\n", l, mx, c.readBits("_opvct", 9));
    }
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("%llu halves %.2fs = %.0f clocks/s, %.0f recalcs/half\n", b.halves, s, b.halves / 2 / s, double(c.recalcCount() - r0) / b.halves); (void)ph;
}
