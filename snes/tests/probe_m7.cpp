// Mode 7 with a given matrix: the addresses PPU1 puts out on line 5
#include "../src/switch/snes_video_board.h"
int main(int ac, char** av) { sw::VideoBoard b; b.idle = 2; const int A = ac > 1 ? strtol(av[1], 0, 16) : 0x100;
    b.write(0, 0x80); for (int r = 1; r < 0x34; r++) if (r != 4 && r != 0x18 && r != 0x19 && r != 0x22) { b.write(r, 0); if ((r >= 0x0d && r < 0x15) || (r >= 0x1b && r < 0x21)) b.write(r, 0); }
    b.write(0x1b, A & 255); b.write(0x1b, A >> 8); b.write(0x1e, 0); b.write(0x1e, 1); b.write(5, 7); b.write(0x2c, 1); b.write(0, 15);
    auto rd = [&](const char* n, int k) { return b.p1.readBits(n, k); }; int v0 = b.p2.readBits("_opvct", 9); while (b.p2.readBits("_opvct", 9) < v0 + 2) b.clocks(1);
    for (int i = 0; i < 1364 * 2; i++) { b.half(); const int h = b.p2.readBits("_ophct", 9); if (h >= 8 && h < 30 && i % 2 == 1) printf("H%d.%d b %04x | hpos %02x param %04x mult_b %03x add_a %05x add_b %05x out %05x sub%d mult%d\n", h, (i / 2) & 3, b.vaddr(1), rd("_m7_hpos", 8), rd("_m7_param", 16), rd("_m7_mult_b", 11), rd("_m7_adder_a", 18), rd("_m7_adder_b", 18), rd("_m7_adder_out", 18), b.p1.isHigh(b.p1.node("_m7_adder_mode_sub")), b.p1.isHigh(b.p1.node("_m7_uses_mult"))); } }
