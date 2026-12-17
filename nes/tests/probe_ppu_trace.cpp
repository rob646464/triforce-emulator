// Probe: VRAM bus activity per rising clock edge over one scanline with rendering on.
#include "probe_ppu_common.h"
int main(int argc, char** argv) {
    NetPpu p; if (!netReady(p)) return 1;
    printf("snapshot at V=%d H=%d half=%llu clk=%d\n", p.V(), p.H(), (unsigned long long)p.half, p.clkHigh);
    for (int i = 0; i < 0x2000; i++) p.chr[i] = uint8_t(i * 7 + (i >> 4));
    for (int i = 0; i < 0x800; i++) p.ciram[i] = uint8_t(i);
    // OAM: sprites at y=0..
    p.write(3, 0);
    for (int i = 0; i < 64; i++) { p.write(4, uint8_t(i < 10 ? 2 : 0xF0)); p.write(4, uint8_t(0x10 + i)); p.write(4, 0); p.write(4, uint8_t(i * 8)); }
    p.write(0, 0x08);
    p.write(1, 0x1E);
    int line = argc > 1 ? atoi(argv[1]) : 0;
    int h0 = argc > 2 ? atoi(argv[2]) : 0, h1 = argc > 3 ? atoi(argv[3]) : 340;
    runTo(p, line == 0 ? 261 : line - 1, 330);
    tickTo(p, line, h0);
    int lastA = -1, lastR = -1, lastW = -1; int lastAddr = -1;
    while (!(p.V() == line && p.H() > h1)) {
        p.halfStep();
        if (!p.clkHigh) continue;
        int a = p.c.isHigh(p.ale), r = p.c.isHigh(p.rd), w = p.c.isHigh(p.wr);
        int addr = 0; for (int i = 0; i < 14; i++) addr |= p.c.isHigh(p.ab[i]) << i;
        int pc0 = p.hi("pclk0");
        if (a != lastA || r != lastR || w != lastW || addr != lastAddr)
            printf("V%3d H%3d %s ale=%d rd=%d wr=%d ab=%04X latch=%02X bus=%02X\n", p.V(), p.H(), pc0 ? "p0" : "p1", a, r, w, addr, p.latch, p.ppuBus);
        lastA = a; lastR = r; lastW = w; lastAddr = addr;
    }
}
