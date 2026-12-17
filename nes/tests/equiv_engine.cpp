// Checks the optimized switch engine (sw::Chip) is bit-identical to the frozen
// reference port (sw_ref::Chip) under identical random pin stimulus.
#include "../src/switch/chip.h"
#include "ref/chip_ref.h"
#include <chrono>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

template <class C> struct Rig {
    C c; std::vector<uint32_t> pins; uint32_t clk;
    void init(const char* file, const char* clkName, std::vector<std::string> pinNames) {
        std::string e; c.load(file, &e); c.powerOn(); clk = c.node(clkName);
        for (auto& n : pinNames) pins.push_back(c.node(n));
        c.recalcAll();
    }
};

template <class A, class B> bool run(const char* file, const char* clkName, std::vector<std::string> pins, int steps) {
    Rig<A> a; Rig<B> b; a.init(file, clkName, pins); b.init(file, clkName, pins);
    std::mt19937 rng(1234);
    double ta = 0, tb = 0;
    for (int i = 0; i < steps; i++) {
        bool hi = i & 1;
        std::vector<std::pair<int,int>> pokes;
        if (rng() % 8 == 0) { int k = rng() % pins.size(); pokes.push_back({k, int(rng() % 3)}); }
        auto t0 = std::chrono::steady_clock::now();
        for (auto [k, m] : pokes) { if (m == 0) a.c.setLow(a.pins[k]); else if (m == 1) a.c.setHigh(a.pins[k]); else a.c.setFloat(a.pins[k]); }
        hi ? a.c.setHigh(a.clk) : a.c.setLow(a.clk);
        auto t1 = std::chrono::steady_clock::now();
        for (auto [k, m] : pokes) { if (m == 0) b.c.setLow(b.pins[k]); else if (m == 1) b.c.setHigh(b.pins[k]); else b.c.setFloat(b.pins[k]); }
        hi ? b.c.setHigh(b.clk) : b.c.setLow(b.clk);
        auto t2 = std::chrono::steady_clock::now();
        ta += std::chrono::duration<double>(t1 - t0).count(); tb += std::chrono::duration<double>(t2 - t1).count();
        if (a.c.stateHash() != b.c.stateHash()) { printf("%s: MISMATCH at step %d\n", file, i); return false; }
    }
    printf("%s: %d steps identical. optimized %.3fs, reference %.3fs (%.2fx)\n", file, steps, ta, tb, tb / ta);
    return true;
}

int main() {
    std::vector<std::string> cpuPins = {"res","irq","nmi","db0","db1","db2","db3","db4","db5","db6","db7"};
    std::vector<std::string> ppuPins = {"res","io_ce","io_rw","io_ab0","io_ab1","io_ab2","io_db0","io_db1","io_db2","io_db3","io_db4","io_db5","io_db6","io_db7","ab0","ab1","ab2","ab3","ab4","ab5","ab6","ab7"};
    bool ok = run<sw::Chip, sw_ref::Chip>("data/2a03.net", "clk_in", cpuPins, 40000);
    ok &= run<sw::Chip, sw_ref::Chip>("data/2c02.net", "clk0", ppuPins, 40000);
    return ok ? 0 : 1;
}
