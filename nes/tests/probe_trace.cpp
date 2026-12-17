// Generic netlist trace probe: probe_trace <hexbytes at $8000> [cycles]
// prints each cycle with registers sampled at the end of the cycle.
#include "net2a03.h"
#include <cstring>
#include <cstdlib>
static Net2A03 n;
int main(int argc, char** argv) {
    if (!n.init()) return 1;
    std::string hex = argv[1]; int cycles = argc > 2 ? atoi(argv[2]) : 40;
    memset(n.mem, 0, sizeof n.mem);
    for (size_t i = 0; i + 1 < hex.size(); i += 2) n.mem[0x8000 + i / 2] = uint8_t(strtoul(hex.substr(i, 2).c_str(), nullptr, 16));
    n.mem[0xFFFC] = 0x00; n.mem[0xFFFD] = 0x80;
    n.powerOn(); n.setReset(false);
    for (int i = 0; i < cycles; i++) {
        NetCycle c = n.step();
        printf("%3d %c %04X %02X %s A=%02X X=%02X Y=%02X S=%02X P=%02X\n", i, c.read ? 'R' : 'W', c.addr, c.data, c.sync ? "SYNC" : "    ",
               n.bits("a", 8), n.bits("x", 8), n.bits("y", 8), n.bits("s", 8), n.pReg());
    }
}
