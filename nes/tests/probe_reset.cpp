#include "net2a03.h"
int main() {
    static Net2A03 n; if (!n.init()) return 1;
    const uint8_t prog[] = {0xEA,0xEA,0xEA,0x4C,0x00,0x80};
    for (unsigned i = 0; i < sizeof prog; i++) n.mem[0x8000 + i] = prog[i];
    n.mem[0xFFFC] = 0x00; n.mem[0xFFFD] = 0x80;
    n.powerOn(); n.setReset(false);
    for (int i = 0; i < 30; i++) {
        NetCycle cy = n.step();
        printf("%3d %c %04X %02X %s a=%02X x=%02X y=%02X s=%02X p=%02X apu_clk1=%d clk2a=%d\n", i, cy.read ? 'R' : 'W', cy.addr, cy.data, cy.sync ? "SYNC" : "",
            n.bits("a",8), n.bits("x",8), n.bits("y",8), n.bits("s",8), n.pReg(), n.node("apu_clk1"), n.node("apu_clk2a"));
    }
}
