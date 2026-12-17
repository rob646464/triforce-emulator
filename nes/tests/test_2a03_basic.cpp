#include "../src/switch/chip.h"
#include <chrono>
#include <cstdio>
using namespace sw;
static uint8_t mem[65536];
int main(int argc, char** argv) {
    Chip c; std::string err;
    if (!c.load(argc > 1 ? argv[1] : "data/2a03.net", &err)) { printf("%s\n", err.c_str()); return 1; }
    NodeId clk_in = c.node("clk_in"), clk0 = c.node("clk0"), res = c.node("res"), rw = c.node("rw"), sync = c.node("sync");
    NodeId ab[16], db[8];
    for (int i = 0; i < 16; i++) ab[i] = c.node("ab" + std::to_string(i));
    for (int i = 0; i < 8; i++) db[i] = c.node("db" + std::to_string(i));
    // program at $C000: LDX #0; loop: LDA #$42; STA $0200,X; INX; CPX #5; BNE loop; ADC #$10; STA $0300; JMP *
    const uint8_t prog[] = {0xA2,0x00, 0xA9,0x42, 0x9D,0x00,0x02, 0xE8, 0xE0,0x05, 0xD0,0xF6, 0x69,0x10, 0x8D,0x00,0x03, 0x4C,0x11,0xC0};
    for (unsigned i = 0; i < sizeof prog; i++) mem[0xC000 + i] = prog[i];
    mem[0xFFFC] = 0x00; mem[0xFFFD] = 0xC0;
    c.powerOn();
    c.setLow(clk_in);
    for (int i = 0; i < 6; i++) { c.setHigh(clk_in); c.setLow(clk_in); }
    c.setLow(res); c.setLow(c.node("so")); c.setHigh(c.node("irq")); c.setHigh(c.node("nmi"));
    c.recalcAll();
    for (int i = 0; i < 12 * 8; i++) { c.setHigh(clk_in); c.setLow(clk_in); }
    c.setHigh(res);
    auto t0 = std::chrono::steady_clock::now();
    int halfsteps = 0;
    for (int cyc = 0; cyc < 400; cyc++) {
        bool clk = c.isHigh(clk0);
        do { c.setHigh(clk_in); c.setLow(clk_in); } while (clk == c.isHigh(clk0));
        halfsteps++;
        uint16_t a = 0; for (int i = 0; i < 16; i++) a |= c.isHigh(ab[i]) << i;
        if (clk) { // read (as handleBusRead)
            if (c.isHigh(rw)) { uint8_t d = mem[a]; for (int i = 0; i < 8; i++) (d >> i & 1) ? c.pullHigh(db[i]) : c.pullLow(db[i]); c.recalc();
                if (cyc < 60) printf("%3d R %04X %02X %s\n", cyc, a, d, c.isHigh(sync) ? "SYNC" : ""); }
        } else {
            if (!c.isHigh(rw)) { uint8_t d = 0; for (int i = 0; i < 8; i++) d |= c.isHigh(db[i]) << i; mem[a] = d; if (cyc < 60) printf("%3d W %04X %02X\n", cyc, a, d); }
        }
    }
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("A=%02X X=%02X mem200..204=%02X %02X %02X %02X %02X mem300=%02X\n", c.readBits("a",8), c.readBits("x",8), mem[0x200],mem[0x201],mem[0x202],mem[0x203],mem[0x204], mem[0x300]);
    printf("%d half-cycles in %.3fs (%.0f CPU cycles/s), recalcs=%llu\n", halfsteps, s, halfsteps/2/s, (unsigned long long)c.recalcCount());
    return 0;
}
