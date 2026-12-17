// Probe: 2A03 write-cycle data waveform: value driven before the new data appears.
#include "../src/tlnes/board.h"
#include <cstdio>
#include <deque>
int main() {
    tl::Board b; std::string err;
    if (!b.init("data", &err)) { printf("%s\n", err.c_str()); return 1; }
    common::Cart cart; if (!cart.load("roms/AccuracyCoin.nes", &err)) { printf("%s\n", err.c_str()); return 1; }
    b.insert(&cart);
    b.powerOn(0);
    auto rw = b.cpu.node("rw"); auto m2 = b.cpu.node("phi2");
    sw::NodeId db[8]; for (int i = 0; i < 8; i++) db[i] = b.cpu.node("db" + std::to_string(i));
    std::deque<std::string> hist;
    int shown = 0;
    b.onCpuCycle = [&](const common::CpuCycleTrace& t) {
        char buf[64]; snprintf(buf, sizeof buf, "%s %04X %02X", t.read ? "R" : "W", t.addr, t.data);
        hist.push_back(buf); if (hist.size() > 4) hist.pop_front();
    };
    int cyc = 0, first = -1, changeAt = -1, hsInCycle = 0; bool inW = false;
    for (int i = 0; i < 2000000 && shown < 25; i++) {
        bool m2before = b.cpu.isHigh(m2);
        b.masterHalfStep();
        hsInCycle++;
        if (m2before && !b.cpu.isHigh(m2)) {
            if (inW && changeAt >= 0) {
                printf("prev:"); for (size_t k = 0; k + 1 < hist.size(); k++) printf(" [%s]", hist[k].c_str());
                printf(" -> this [%s] stale=%02X new at hs%d\n", hist.back().c_str(), first, changeAt); shown++;
            }
            hsInCycle = 0; inW = false; first = -1; changeAt = -1;
        }
        if (!b.cpu.isHigh(rw)) {
            int v = 0; for (int k = 0; k < 8; k++) v |= (b.cpu.drivenValue(db[k]) == 1) << k;
            if (!inW) { inW = true; first = v; }
            else if (v != first && changeAt < 0) changeAt = hsInCycle;
        }
    }
}
