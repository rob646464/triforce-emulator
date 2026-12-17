// Probe: dump many internal signals at every rising clk0 edge over a range of
// dots with rendering enabled (background + sprites), to study the pipeline.
//   probe_ppu_frametrace fromV fromH toV toH [ctrl] [mask] [finex] > file
#include "probe_ppu_common.h"
#include <random>
int main(int argc, char** argv) {
    NetPpu p; if (!netReady(p)) return 1;
    int fv = atoi(argv[1]), fh = atoi(argv[2]), tv = atoi(argv[3]), th = atoi(argv[4]);
    int ctrl = argc > 5 ? strtol(argv[5], 0, 16) : 0x08, mask = argc > 6 ? strtol(argv[6], 0, 16) : 0x1E, fx = argc > 7 ? atoi(argv[7]) : 3;
    std::mt19937 rng(7);
    for (int i = 0; i < 0x2000; i++) p.chr[i] = uint8_t(rng());
    for (int i = 0; i < 0x800; i++) p.ciram[i] = uint8_t(rng());
    p.write(0, 0); p.write(1, 0);
    p.write(6, 0x3F); p.write(6, 0);
    for (int i = 0; i < 32; i++) { p.write(7, uint8_t(i + 0x10 * (i & 3))); p.idle(); }
    p.write(3, 0);
    // sprites: 0..3 on line 0-1, 4..12 on line 1 (overflow), rest off
    int ys[13] = {0, 0, 1, 0xFF, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    for (int i = 0; i < 64; i++) {
        int y = i < 13 ? ys[i] : 0xF8;
        p.write(4, uint8_t(y)); p.idle(); p.write(4, uint8_t(0x20 + i)); p.idle(); p.write(4, uint8_t(i & 0xE3)); p.idle(); p.write(4, uint8_t(i * 19)); p.idle();
    }
    runTo(p, 241, 2);
    p.write(6, 0x20); p.write(6, 0x00); p.write(5, uint8_t(0x08 | fx)); p.write(5, 0);
    p.write(0, uint8_t(ctrl)); p.write(1, uint8_t(mask));
    runTo(p, fv == 0 ? 261 : fv - 1, 300);
    tickTo(p, fv, fh);
    printf("V H q ale rd wr ab bus | v | tile_l tile_h attr_l attr_h lbuf abuf pixcol palptr pal emph | spr_addr spr_ptr spr_d inrange copy ovf s0cur s0next | p0 p1 p2 p3 p4 p5 p6 p7 | loadX loadF loadH loadL\n");
    int q = 0;
    while (!(p.V() == tv && p.H() > th) && !(p.V() == (tv + 1) % 262)) {
        p.halfStep();
        if (!p.clkHigh) continue;
        bool pc0 = p.hi("pclk0");
        static bool lastpc0 = false;
        if (pc0 != lastpc0) q = pc0 ? 0 : 2; else q++;
        lastpc0 = pc0;
        int ab = 0; for (int i = 0; i < 14; i++) ab |= p.c.isHigh(p.ab[i]) << i;
        int pal = 0; for (int i = 0; i < 6; i++) pal |= p.c.isHigh(p.pal[i]) << i;
        int em = 0; for (int i = 0; i < 3; i++) em |= !p.c.isHigh(p.emph[i]) << i;
        printf("%d %d %d %d %d %d %04X %02X | %04X | %04X %04X %03X %03X %02X %02X %X %02X %02X %d | %02X %02X %02X %d %d %d %d %d |",
               p.V(), p.H(), q, p.hi("ale"), p.hi("rd"), p.hi("wr"), ab, p.ppuBus, p.bits("vramaddr_v", 15),
               p.bits("tile_l", 16), p.bits("tile_h", 16), p.bits("attrib_l", 9), p.bits("attrib_h", 9), p.bits("tile_lbuf", 8), p.bits("attrib_buf", 8),
               p.bits("pixel_color", 4), p.bits("pal_ptr", 5), pal, em,
               p.bits("spr_addr", 8), p.bits("spr_ptr", 6), p.bits("spr_d", 8), p.hi("sprite_in_range"), p.hi("copy_sprite_to_sec_oam"), p.hi("spr_overflow"),
               p.hi("sprite_0_on_cur_scanline"), p.hi("sprite_0_on_next_scanline"));
        for (int s = 0; s < 8; s++) { char b[16]; snprintf(b, sizeof b, "spr%d_p", s); printf(" %02X", p.bits(b, 8)); }
        printf(" | %d %d %d %d\n", p.hi("/spr_loadX"), p.hi("/spr_loadFlag"), p.hi("/spr_loadH"), p.hi("/spr_loadL"));
    }
}
