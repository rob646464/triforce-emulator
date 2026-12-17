// DMC DMA during OAM DMA: watch pcm_a / spr_addr / address bus per half step.
#include "net2a03.h"
#include <cstring>
#include <cstdlib>
static Net2A03 n;
int main(int argc, char** argv) {
    if (!n.init()) return 1;
    int pad = argc > 1 ? atoi(argv[1]) : 0;
    memset(n.mem, 0xEA, sizeof n.mem);
    // $4010=$0F (fastest), $4013=$01, $4015=$10 -> load DMA; wait; then OAM DMA from page $36
    std::vector<uint8_t> p = {0xA9, 0x0F, 0x8D, 0x10, 0x40, 0xA9, 0x01, 0x8D, 0x13, 0x40, 0xA9, 0x10, 0x8D, 0x15, 0x40};
    // ~1300 cycles: LDX #$FF / DEX / BNE (1279 cycles), then pad NOPs
    for (uint8_t b : {0xA2, 0xFF, 0xCA, 0xD0, 0xFD}) p.push_back(b);
    for (int i = 0; i < pad; i++) p.push_back(0xEA);
    for (uint8_t b : {0xA9, 0x36, 0x8D, 0x14, 0x40, 0x4C, 0x00, 0x90}) p.push_back(b);
    memcpy(n.mem + 0x8000, p.data(), p.size());
    n.mem[0xFFFC] = 0x00; n.mem[0xFFFD] = 0x80;
    n.powerOn(); n.setReset(false);
    int base = -1;
    for (int k = 0; k < 2200; k++) {
        NetCycle c = n.step();
        if (base < 0 && c.addr == 0xFFFC) base = k;
        if (base < 0) continue;
        int i = k - base;
        bool interesting = (c.addr & 0xF000) == 0xC000 || (c.addr >= 0x3600 && c.addr < 0x3700 && (i < 1340 || i > 1830 || (c.addr & 0xFF) < 2));
        int lo = argc > 2 ? atoi(argv[2]) : 1385, hi = argc > 3 ? atoi(argv[3]) : 1402;
        if (interesting || (i > lo && i < hi))
            printf("%4d %c %04X %02X pcm_a=%04X sa=%02X dmaact=%d rdact=%d init=%d inc=%d\n", i, c.read ? 'R' : 'W', c.addr, c.data,
                   n.bits("pcm_a", 15) | 0x8000, n.bits("pcm_sa", 8), n.node("pcm_dma_active"), n.node("pcm_rd_active"),
                   n.node("pcm_init_addr_and_ctr"), n.node("pcm_inc_addr_dec_ctr"));
    }
}
