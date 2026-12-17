// Test board around the transistor-level S-PPU2 (5C78): master clock, B-bus
// access, and the signals the S-PPU1 normally supplies (/5MIN, /HCLD, /VCLD,
// FIELD, sprite and VRAM buses).
#pragma once
#include "chip.h"
#include <cstdio>
#include <cstdlib>

namespace sw {
struct Ppu2Board {
    Chip c;
    NodeId xin, n5min, n5in, hcld, vcld, pawr, pard, pa[8], d[8];
    uint64_t halves = 0;

    explicit Ppu2Board(const char* net = "data/5c78.net") {
        std::string err;
        if (!c.load(net, &err)) { fprintf(stderr, "%s\n", err.c_str()); exit(1); }
        xin = c.node("xin"); n5min = c.node("/5min"); n5in = c.node("_/dclk4");
        hcld = c.node("/hcld"); vcld = c.node("/vcld"); pawr = c.node("/pawr"); pard = c.node("/pard");
        for (int i = 0; i < 8; i++) { pa[i] = c.node("pa" + std::to_string(i)); d[i] = c.node("d" + std::to_string(i)); }
        reset();
    }
    void low(const char* n) { c.setLow(c.node(n)); }
    void high(const char* n) { c.setHigh(c.node(n)); }
    void bus(const NodeId* n, int bits, uint32_t v) { for (int i = 0; i < bits; i++) (v >> i & 1) ? c.pullHigh(n[i]) : c.pullLow(n[i]); c.recalc(); }
    void bus(const std::string& p, int bits, uint32_t v) { NodeId n[16]; for (int i = 0; i < bits; i++) n[i] = c.node(p + std::to_string(i)); bus(n, bits, v); }
    void reset() {
        c.powerOn();
        for (const char* n : {"/over2", "/vcld", "/hcld", "/5min", "/over1", "/pawr", "/pard", "extlatch"}) c.pullHigh(c.node(n));
        for (const char* n : {"xin", "/reset", "palmode", "hvcmode", "field", "tst12", "tst13", "tst14", "tst15"}) c.pullLow(c.node(n));
        for (const char* p : {"vda", "vdb", "ext"}) for (int i = 0; i < 8; i++) c.pullLow(c.node(p + std::to_string(i)));
        for (int i = 0; i < 4; i++) c.pullLow(c.node("chr" + std::to_string(i)));
        for (int i = 0; i < 3; i++) c.pullLow(c.node("color" + std::to_string(i)));
        for (int i = 0; i < 2; i++) c.pullLow(c.node("prio" + std::to_string(i)));
        for (auto n : pa) c.pullLow(n);
        c.clearPending();
        c.recalcAll();
        for (int i = 0; i < 16; i++) half();
        high("/reset");
    }
    bool dot = false;                      // last level seen on the dot clock
    void half() {
        const bool clk = c.isHigh(xin);
        clk ? c.setLow(xin) : c.setHigh(xin);
        const bool v = c.isHigh(n5in);
        if (v != dot) { dot = v; v ? c.setHigh(n5min) : c.setLow(n5min); }
        halves++;
    }
    void clocks(int n) { while (n-- > 0) { half(); half(); } }
    void write(int a, int v) {
        bus(pa, 8, a); bus(d, 8, v); clocks(2); c.setLow(pawr); clocks(4); c.setHigh(pawr);
        half(); for (auto n : d) c.pullFloat(n); c.recalc(); clocks(1); half();
    }
    int read(int a) {
        bus(pa, 8, a); for (auto n : d) c.pullFloat(n); c.recalc(); clocks(2); c.setLow(pard); clocks(4);
        int v = 0; for (int i = 0; i < 8; i++) v |= c.isHigh(d[i]) << i;
        c.setHigh(pard); clocks(2); return v;
    }
};
}
