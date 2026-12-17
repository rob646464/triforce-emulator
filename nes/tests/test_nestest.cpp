// nestest automation mode on the fast core: compare PC/A/X/Y/P/SP/CYC with nestest.log.
#include "fast_stub_util.h"
#include <cstring>
#include <cstdlib>
int main(int argc, char** argv) {
    std::string dir = argc > 1 ? argv[1] : "third_party/test-roms/other";
    std::vector<uint8_t> rom; if (!loadFile(dir + "/nestest.nes", rom)) { printf("no rom\n"); return 1; }
    FILE* lf = fopen((dir + "/nestest.log").c_str(), "r"); if (!lf) return 1;
    memset(stub::mem, 0, sizeof stub::mem);
    for (int i = 0; i < 0x4000; i++) stub::mem[0x8000 + i] = stub::mem[0xC000 + i] = rom[16 + i];
    stub::mem[0xFFFC] = 0x00; stub::mem[0xFFFD] = 0xC0;
    auto nes = makeStubNes(); nes->powerOn();
    auto& c = nes->cpu();
    char line[512]; int n = 0, bad = 0;
    while (fgets(line, sizeof line, lf)) {
        unsigned pc, a, x, y, p, sp; unsigned long long cyc;
        pc = strtoul(line, nullptr, 16);
        sscanf(strstr(line, "A:"), "A:%x X:%x Y:%x P:%x SP:%x", &a, &x, &y, &p, &sp);
        cyc = strtoull(strstr(line, "CYC:") + 4, nullptr, 10);
        if (c.pc() != pc || c.a() != a || c.x() != x || c.y() != y || c.p() != p || c.s() != sp || nes->cpuCycles() != cyc) {
            printf("line %d mismatch: exp %04X A%02X X%02X Y%02X P%02X S%02X C%llu got %04X A%02X X%02X Y%02X P%02X S%02X C%llu\n%s", n + 1,
                   pc, a, x, y, p, sp, cyc, c.pc(), c.a(), c.x(), c.y(), c.p(), c.s(), (unsigned long long)nes->cpuCycles(), line);
            if (++bad > 3) return 1;
        }
        c.runInstruction(); n++;
    }
    printf("nestest: %d lines, %d mismatches, result $02=%02X $03=%02X\n", n, bad, nes->ram()[2], nes->ram()[3]);
    return bad != 0;
}
