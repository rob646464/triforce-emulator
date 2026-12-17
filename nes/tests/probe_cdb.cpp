// Show the 6502-core data pins (c_db) vs the external pins during reads, per half-step.
#include "net2a03.h"
#include <cstring>
#include <cstdlib>
static Net2A03 n;
int main(int argc, char** argv) {
    if (!n.init()) return 1;
    std::string hex = argv[1]; int from = atoi(argv[2]), to = atoi(argv[3]);
    memset(n.mem, 0, sizeof n.mem);
    for (size_t i = 0; i + 1 < hex.size(); i += 2) n.mem[0x8000 + i / 2] = uint8_t(strtoul(hex.substr(i, 2).c_str(), nullptr, 16));
    n.mem[0xFFFC] = 0x00; n.mem[0xFFFD] = 0x80;
    n.powerOn(); n.setReset(false);
    int cyc = 0;
    n.onHalf = [&] {
        if (cyc >= from && cyc < to && n.m2High())
            printf("    . ab=%04X rw=%d ext=%02X c_db=%02X dbe=%d apureg_rd=%d /r4017=%d /r4016=%d /r4015=%d\n", n.addr(), n.node("rw"), n.bus, n.bits("c_db", 8),
                   n.node("dbe"), n.node("apureg_rd"), n.node("/r4017"), n.node("/r4016"), n.node("/r4015"));
    };
    for (int i = 0; i < to; i++, cyc++) {
        NetCycle c = n.step();
        if (i >= from) printf("%3d %c %04X ext=%02X c_db=%02X dbe=%d rw_buf=%d apureg_rd=%d /r4017=%d /r4016=%d\n", i, c.read ? 'R' : 'W', c.addr, c.data, n.bits("c_db", 8),
            n.node("dbe"), n.node("rw_buf"), n.node("apureg_rd"), n.node("/r4017"), n.node("/r4016"));
    }
}
