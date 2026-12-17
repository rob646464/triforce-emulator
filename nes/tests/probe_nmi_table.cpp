// NMI pin pattern truth table around an interrupt sequence (netlist).
// scenario 0: IRQ held (CLI; NOPs), 1: NMI (first NMI pulse at 30-32), 2: BRK
// For pattern bits b0..b7 = /NMI low at cycles base..base+7, print the vector
// used by the sequence and the cycle at which a following interrupt starts.
#include "net2a03.h"
#include <cstring>
#include <cstdlib>
static Net2A03 n;
int main(int argc, char** argv) {
    if (!n.init()) return 1;
    int scen = atoi(argv[1]);
    int base = argc > 2 ? atoi(argv[2]) : 34;
    for (int pat = 0; pat < 256; pat++) {
        memset(n.mem, 0xEA, sizeof n.mem);
        const uint8_t pro[] = {0xA2, 0xFD, 0x9A, 0xA9, 0x04, 0x48, 0x28, 0xA9, 0x00, 0xA2, 0x00, 0xA0, 0x00};
        memcpy(n.mem + 0x8000, pro, sizeof pro);
        if (scen == 0) n.mem[0x800D] = 0x58;          // CLI
        if (scen == 2) { n.mem[0x800F] = 0x00; }      // BRK
        n.mem[0xFFFA] = 0x00; n.mem[0xFFFB] = 0x90; n.mem[0xFFFC] = 0x00; n.mem[0xFFFD] = 0x80; n.mem[0xFFFE] = 0x00; n.mem[0xFFFF] = 0xA0;
        n.mem[0xA003] = 0x40; n.mem[0x9003] = 0x40;
        n.powerOn(); n.setReset(false);
        int i = -1; bool started = false;
        std::string ev;
        for (int k = 0; k < 120; k++) {
            if (started) i++;
            n.irqLow = scen == 0 && i >= 30 && i < 60;
            bool nl = false;
            if (scen == 1 && i >= 30 && i <= 32) nl = true;
            if (i >= base && i < base + 8) nl = (pat >> (i - base)) & 1;
            n.nmiLow = nl;
            NetCycle c = n.step();
            if (!started && c.addr == 0xFFFC) { started = true; i = 0; }
            if (i > 30 && c.read && (c.addr == 0xFFFA || c.addr == 0xFFFE)) ev += (c.addr == 0xFFFA ? "N@" : "I@") + std::to_string(i) + " ";
        }
        printf("%3d ", pat);
        for (int b = 0; b < 8; b++) putchar((pat >> b) & 1 ? 'L' : '.');
        printf("  %s\n", ev.c_str());
    }
}
