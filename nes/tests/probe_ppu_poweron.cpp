// Probe: RP2C02G state right after the board power-on sequence (board.cpp powerOn).
#include "probe_ppu_common.h"
static void dump(NetPpu& p, const char* tag) {
    printf("== %s: half=%llu V=%d H=%d pclk0=%d\n", tag, (unsigned long long)p.half, p.V(), p.H(), p.hi("pclk0"));
    printf("v=%04X t=%04X x=%d w=%d spr_addr=%02X spr_ptr=%02X vbl=%d s0=%d ovf=%d\n", p.bits("vramaddr_v", 15), p.bits("vramaddr_t", 15), p.bits("finex", 3), p.hi("hvtog"),
           p.bits("spr_addr", 8), p.bits("spr_ptr", 6), p.hi("vbl_flag"), p.hi("spr0_hit"), p.hi("spr_overflow"));
    const char* regs[] = {"enable_nmi", "spr_size", "bkg_pat", "spr_pat", "addr_inc", "slave_mode", "pal_mono", "bkg_clip", "spr_clip", "bkg_enable", "spr_enable", "emph0", "emph1", "emph2", "even_frame_toggle", "inbuf0"};
    for (auto r : regs) printf("%s=%d ", r, p.hi(r)); printf("\n");
    printf("io_db bus=%02X inbuf=%02X\n", p.cpuBus, p.bits("inbuf", 8));
    printf("OAM:"); for (int i = 0; i < 288; i++) { if (i % 32 == 0) printf("\n "); printf(" %02X", p.oam(i)); } printf("\n");
    printf("PAL:"); for (int i = 0; i < 32; i++) printf(" %02X", p.palette(i)); printf("\n");
    printf("PAL raw r0/r1:"); for (int i = 0; i < 32; i++) { int r0 = 0, r1 = 0; for (int b = 0; b < 6; b++) { r0 |= p.c.isHigh(p.palNode[i][b][0]) << b; r1 |= p.c.isHigh(p.palNode[i][b][1]) << b; } printf(" %02X/%02X", r0, r1); } printf("\n");
}
int main() {
    NetPpu p; if (!p.init()) return 1; p.loadTables();
    p.powerOn();
    dump(p, "after powerOn");
    for (int i = 0; i < 8; i++) p.halfStep();
    dump(p, "after 8 half steps");
}
