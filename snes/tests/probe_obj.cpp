// One 8x8 sprite (tile 0x23, palette 5, priority 3) alone on the screen: what is fetched and shown.
#include "../src/switch/snes_video_board.h"
using namespace sw;
int main() {
    static VideoBoard b; for (int i = 0; i < 0x8000; i++) { b.vram[0][i] = uint8_t(i * 7 ^ i >> 5); b.vram[1][i] = uint8_t(i * 13 ^ i >> 6); }
    auto ctr = [&](const char* p) { return int(b.p2.readBits(p, 9)); };
    b.idle = 2; b.write(0x00, 0x80); for (int r = 1; r < 0x34; r++) if (r != 4 && r != 0x18 && r != 0x19 && r != 0x22) { b.write(r, 0); if (r >= 0x0d && r < 0x15) b.write(r, 0); }
    b.write(1, 3); b.write(5, 1); b.write(0x21, 0); for (int i = 0; i < 256; i++) { b.write(0x22, i); b.write(0x22, i >> 8 | (i >> 3 & 0x7c)); }
    int y = ctr("_opvct") + 8; b.write(2, 0); b.write(3, 0);
    for (int i = 0; i < 128; i++) { b.write(4, 100); b.write(4, i ? 240 : y); b.write(4, 0x23); b.write(4, 0x3a); } for (int i = 0; i < 32; i++) b.write(4, 0);
    b.write(0x2c, 0x10); b.write(0x00, 0x0f); printf("now V=%d, sprite y=%d\n", ctr("_opvct"), y); int lh = -1; std::string col; bool any = false;
    while (ctr("_opvct") < y + 12) { b.half(); int h = ctr("_ophct"), v = ctr("_opvct"); if (h == lh) continue; lh = h;
        if (v < y - 1) continue; if (h == 0) { printf("V%d colours%s\n", v - 1, any ? col.c_str() : " none"); col.clear(); any = false; }
        char t[16]; if (h > 119 && h < 136) { int c = b.color(); snprintf(t, 16, " %02x", c & 255); col += t; any |= c != 0; }
        if (h >= 274 && h < 278) printf("  V%d H%d a%04x d%02x%02x\n", v, h, b.vaddr(0), b.vout >> 8 & 255, b.vout & 255); }
    for (int r = 0; r < 8; r++) { printf("row %d want", r); for (int x = 0; x < 8; x++) { int a = 0x6000 + 0x23 * 16 + r, c = 0; for (int p = 0; p < 4; p++) c |= (b.vram[p & 1][a + (p >> 1) * 8] >> (7 - x) & 1) << p; printf(" %02x", c ? 0xd0 + c : 0); } printf("  at %04x\n", 0x6000 + 0x23 * 16 + r); }
}
