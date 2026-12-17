// Probe ANC/ANE/LXA/ARR etc. results on the netlist: runs a sequence of
// instructions and prints registers after each.
#include "net2a03.h"
#include <cstring>
static Net2A03 n;
// run program at $8000 until it reaches JMP * at end; return when PC hits `stop`
static void run(const std::vector<uint8_t>& prog, int cycles) {
    memset(n.mem, 0, sizeof n.mem);
    for (size_t i = 0; i < prog.size(); i++) n.mem[0x8000 + i] = prog[i];
    n.mem[0xFFFC] = 0x00; n.mem[0xFFFD] = 0x80;
    n.powerOn(); n.setReset(false);
    for (int i = 0; i < cycles; i++) n.step();
}
int main() {
    if (!n.init()) return 1;
    struct T { const char* name; std::vector<uint8_t> p; } tests[] = {
        {"ANC #2F, A=FF C=1? (SEC;LDA#FF;ANC#2F)", {0x38, 0xA9, 0xFF, 0x2B, 0x2F, 0x08, 0x68, 0x4C, 0x07, 0x80}},
        {"ANC #8F, A=FF C=0", {0x18, 0xA9, 0xFF, 0x0B, 0x8F, 0x08, 0x68, 0x4C, 0x07, 0x80}},
        {"LXA #FF A=00", {0xA9, 0x00, 0xAB, 0xFF, 0x4C, 0x04, 0x80}},
        {"LXA #FF A=12", {0xA9, 0x12, 0xAB, 0xFF, 0x4C, 0x04, 0x80}},
        {"ANE #FF A=00 X=FF", {0xA9, 0x00, 0xA2, 0xFF, 0x8B, 0xFF, 0x4C, 0x06, 0x80}},
        {"ANE #FF A=12 X=FF", {0xA9, 0x12, 0xA2, 0xFF, 0x8B, 0xFF, 0x4C, 0x06, 0x80}},
        {"ANE #FF A=00 X=0F", {0xA9, 0x00, 0xA2, 0x0F, 0x8B, 0xFF, 0x4C, 0x06, 0x80}},
    };
    for (auto& t : tests) {
        run(t.p, 60);
        printf("%-40s A=%02X X=%02X Y=%02X S=%02X P=%02X\n", t.name, n.bits("a", 8), n.bits("x", 8), n.bits("y", 8), n.bits("s", 8), n.pReg());
    }
}
