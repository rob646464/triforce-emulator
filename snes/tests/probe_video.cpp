#include "../src/switch/snes_video_board.h"
#include <chrono>
using namespace sw;
int main() {
    VideoBoard b; auto t0 = std::chrono::steady_clock::now(); uint64_t h0 = b.halves;
    printf("stat77 %02x stat78 %02x\n", b.read(0x3e), b.read(0x3f));
    b.write(0x00, 0x80);
    // VRAM write/read back
    b.write(0x15, 0x80); b.write(0x16, 0x34); b.write(0x17, 0x12);
    for (int i = 0; i < 8; i++) { b.write(0x18, 0x10 + i); b.write(0x19, 0xA0 + i); }
    printf("vram:"); for (int i = 0; i < 8; i++) printf(" %02x%02x", b.vram[1][0x1234 + i], b.vram[0][0x1234 + i]); puts("");
    b.write(0x16, 0x34); b.write(0x17, 0x12); printf("read:"); for (int i = 0; i < 6; i++) { int l = b.read(0x39), h = b.read(0x3a); printf(" %02x%02x", h, l); } puts("");
    // OAM
    b.write(0x02, 0); b.write(0x03, 0); for (int i = 0; i < 544; i++) b.write(0x04, (i * 37 + 5) & 255);
    b.write(0x02, 0); b.write(0x03, 0); int bad = 0; for (int i = 0; i < 544; i++) { int g = b.read(0x38), e = (i * 37 + 5) & 255; if (g != e && bad++ < 5) printf("oam %d got %02x want %02x\n", i, g, e); } printf("oam bad %d/544\n", bad);
    // multiply
    b.write(0x1b, 0x34); b.write(0x1b, 0x12); b.write(0x1c, 0xfe); b.write(0x1c, 0xfe); int m = b.read(0x34); m |= b.read(0x35) << 8; m |= b.read(0x36) << 16; printf("1234 * -2 = %06x\n", m);
    // timing over 3 lines
    Chip& c = b.p1; int pb = -1; for (int k = 0; k < 1364 * 3; k++) { b.clocks(1); int x = c.isHigh(c.node("/hcld")) | c.isHigh(c.node("/vcld")) << 1 | b.p2.isHigh(b.p2.node("hblank")) << 2; if (x != pb) printf("clk %d /hcld %d /vcld %d hblank %d H=%d V=%d\n", k, x & 1, x >> 1 & 1, x >> 2, b.p2.readBits("_ophct", 9), b.p2.readBits("_opvct", 9)); pb = x; }
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); printf("%.0f clocks/s\n", (b.halves - h0) / 2 / s);
}
