// Differential test: the current switch-level engine (sw::Chip) against the
// frozen reference copy (tests/switch_base, sw_base::Chip). Build with
// tests/switch_equiv_build.sh; run from the repository root.
//
//   switch_equiv chips <halfsteps> [seed]
//       bare 2A03 and 2C02 under random pin stimulus (pulls, floats, batched
//       pulls, drivenValue, forceState, savestate round trips, recalcAll).
//   switch_equiv board <rom> poweron <halfsteps> [--align N] [--pads LIST] [--hash-every K]
//   switch_equiv board <rom> state <file> <halfsteps> [--pads LIST] [--hash-every K]
//       the full tl::Board on both engines. LIST = hs:buttons,hs:buttons,...
//       (pad 0 value from that half step on). Every half step compares both
//       chips' complete dynamic state (state/pullup/pulldown per node, tOn
//       per transistor; byte-for-byte), CPU cycle / frame / half-step
//       counters and the CPU bus trace and pixel stream emitted in that step;
//       every K half steps (default 1) both chips' stateHash() and the board
//       stateHash() (chips + RAM). Every 50000 half steps (and at the end) the
//       board savestate files are compared too.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <process.h>
#include <random>
#include <string>
#include <vector>

#include "../src/common/cart.h"
#include "../src/common/trace.h"
#include "../src/tlnes/board.h"
#define sw sw_base
#define tl tl_base
#include "eqsrc/tlnes/board.h"
#undef sw
#undef tl

using Clock = std::chrono::steady_clock;
static double secs(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double>(b - a).count(); }

template <class C> static std::vector<uint8_t> dump(const C& c) { std::vector<uint8_t> v; c.saveState(v); return v; }

// Full dynamic state byte-for-byte; chip stateHash() too when withHash.
static bool sameChip(const sw::Chip& a, const sw_base::Chip& b, const char* what, uint64_t step, bool withHash = true) {
    static std::vector<uint8_t> da, db;
    da.clear(); db.clear();
    a.saveState(da); b.saveState(db);
    if (da != db || (withHash && a.stateHash() != b.stateHash())) {
        size_t i = 0; while (i < da.size() && i < db.size() && da[i] == db[i]) i++;
        printf("MISMATCH %s at step %llu: dump sizes %zu/%zu first diff byte %zu, hash %016llx/%016llx\n", what,
               (unsigned long long)step, da.size(), db.size(), i, (unsigned long long)a.stateHash(), (unsigned long long)b.stateHash());
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- bare chips
template <class C> struct Rig {
    C c; std::vector<uint32_t> pins; uint32_t clk = 0;
    bool init(const char* file, const char* clkName, const std::vector<std::string>& pinNames) {
        std::string e;
        if (!c.load(file, &e)) { printf("%s\n", e.c_str()); return false; }
        c.powerOn(); clk = c.node(clkName);
        for (auto& n : pinNames) pins.push_back(c.node(n));
        c.recalcAll();
        return true;
    }
};

static bool runChips(const char* file, const char* clkName, const std::vector<std::string>& pins, uint64_t steps, uint32_t seed) {
    Rig<sw::Chip> a; Rig<sw_base::Chip> b;
    if (!a.init(file, clkName, pins) || !b.init(file, clkName, pins)) return false;
    if (!sameChip(a.c, b.c, file, 0)) return false;
    std::mt19937 rng(seed);
    double ta = 0, tb = 0;
    const uint32_t nNodes = uint32_t(a.c.nodeCount());
    for (uint64_t i = 1; i <= steps; i++) {
        // decide this step's stimulus once, apply to both
        struct Op { int kind; uint32_t node; };
        std::vector<Op> ops;
        uint32_t r = rng();
        if (r % 4 == 0) { int k = rng() % pins.size(); ops.push_back({int(rng() % 3), a.pins[k]}); }
        if (r % 16 == 1) { // batched pulls (pullHigh/Low/Float without recalc, then one recalc)
            int n = 1 + rng() % 4;
            for (int j = 0; j < n; j++) ops.push_back({3 + int(rng() % 3), a.pins[rng() % pins.size()]});
        }
        if (r % 64 == 2) ops.push_back({6, rng() % nNodes});                // drivenValue on any node
        if (r % 97 == 3) ops.push_back({7 + int(rng() % 2), rng() % nNodes}); // forceState any node
        if (r % 512 == 4) ops.push_back({9, 0});                            // recalcAll
        if (r % 1024 == 5) ops.push_back({10, 0});                          // savestate round trip
        if (r % 211 == 6) ops.push_back({11 + int(rng() % 3), rng() % nNodes}); // set/pull any internal node
        int dva = 0, dvb = 0;
        auto apply = [&](auto& rig, int& dv) {
            auto& c = rig.c;
            bool batched = false;
            for (auto& o : ops) switch (o.kind) {
                case 0: c.setLow(o.node); break;
                case 1: c.setHigh(o.node); break;
                case 2: c.setFloat(o.node); break;
                case 3: c.pullLow(o.node); batched = true; break;
                case 4: c.pullHigh(o.node); batched = true; break;
                case 5: c.pullFloat(o.node); batched = true; break;
                case 6: dv = dv * 3 + c.drivenValue(o.node) + 1; break;
                case 7: c.forceState(o.node, false); break;
                case 8: c.forceState(o.node, true); break;
                case 9: c.recalcAll(); break;
                case 10: { std::vector<uint8_t> s; c.saveState(s); const uint8_t* p = s.data(); if (!c.loadState(p, s.data() + s.size())) dv = -999; break; }
                case 11: c.setLow(o.node); break;
                case 12: c.setHigh(o.node); break;
                case 13: c.setFloat(o.node); break;
            }
            if (batched) c.recalc();
            (i & 1) ? c.pullHigh(rig.clk) : c.pullLow(rig.clk);
            c.recalc();
        };
        auto t0 = Clock::now(); apply(a, dva);
        auto t1 = Clock::now(); apply(b, dvb);
        auto t2 = Clock::now();
        ta += secs(t0, t1); tb += secs(t1, t2);
        if (dva != dvb) { printf("MISMATCH %s drivenValue/loadState at step %llu\n", file, (unsigned long long)i); return false; }
        if (!sameChip(a.c, b.c, file, i)) return false;
        if (a.c.recalcCount() != b.c.recalcCount()) { printf("MISMATCH %s recalc count at step %llu\n", file, (unsigned long long)i); return false; }
    }
    printf("chips %s: %llu steps identical (new %.3fs, reference %.3fs, %.2fx)\n", file, (unsigned long long)steps, ta, tb, tb / ta);
    return true;
}

// ---------------------------------------------------------------- full board
struct Trace { std::vector<common::CpuCycleTrace> cyc; std::vector<uint32_t> pix; };

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc >= 3 && !strcmp(argv[1], "chips")) {
        uint64_t steps = strtoull(argv[2], nullptr, 10);
        uint32_t seed = argc > 3 ? uint32_t(atoi(argv[3])) : 1234;
        std::vector<std::string> cpuPins = {"res","irq","nmi","db0","db1","db2","db3","db4","db5","db6","db7","so","dbg"};
        std::vector<std::string> ppuPins = {"res","io_ce","io_rw","io_ab0","io_ab1","io_ab2","io_db0","io_db1","io_db2","io_db3","io_db4","io_db5","io_db6","io_db7","ab0","ab1","ab2","ab3","ab4","ab5","ab6","ab7","int"};
        bool ok = runChips("data/2a03.net", "clk_in", cpuPins, steps, seed);
        ok = runChips("data/2c02.net", "clk0", ppuPins, steps, seed) && ok;
        printf(ok ? "CHIPS OK\n" : "CHIPS FAILED\n");
        return ok ? 0 : 1;
    }
    if (argc < 5 || strcmp(argv[1], "board")) {
        fprintf(stderr, "usage: switch_equiv chips <halfsteps> [seed]\n"
                        "       switch_equiv board <rom> poweron <halfsteps> [--align N] [--pads LIST]\n"
                        "       switch_equiv board <rom> state <file> <halfsteps> [--pads LIST]\n");
        return 2;
    }
    common::Cart cart; std::string err;
    if (!cart.load(argv[2], &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    common::Cart cartB = cart;   // CHR-RAM writes go to the cart: give each board its own
    tl::Board a; tl_base::Board b;
    if (!a.init("data", &err) || !b.init("data", &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    a.insert(&cart); b.insert(&cartB);
    int ai = 3;
    bool fromState = !strcmp(argv[ai], "state");
    std::string stateFile;
    if (fromState) stateFile = argv[++ai];
    uint64_t steps = strtoull(argv[++ai], nullptr, 10);
    int align = 0;
    uint64_t hashEvery = 1;
    std::vector<std::pair<uint64_t, uint8_t>> pads;
    for (int i = ai + 1; i < argc; i++) {
        if (!strcmp(argv[i], "--align")) align = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--hash-every")) hashEvery = std::max<uint64_t>(1, strtoull(argv[++i], nullptr, 10));
        else if (!strcmp(argv[i], "--pads")) {
            const char* s = argv[++i];
            while (*s) { char* e; uint64_t h = strtoull(s, &e, 10); s = e + 1; uint8_t v = uint8_t(strtoul(s, &e, 0)); s = e; pads.push_back({h, v}); if (*s == ',') s++; }
        }
    }
    auto t0 = Clock::now();
    if (fromState) {
        if (!a.loadState(stateFile) || !b.loadState(stateFile)) { fprintf(stderr, "cannot load %s\n", stateFile.c_str()); return 1; }
    } else {
        a.powerOn(align); b.powerOn(align);
    }
    double ta = secs(t0, Clock::now()) / 2, tb = ta;
    Trace tra, trb;
    a.onCpuCycle = [&](const common::CpuCycleTrace& t) { tra.cyc.push_back(t); };
    b.onCpuCycle = [&](const common::CpuCycleTrace& t) { trb.cyc.push_back(t); };
    a.onPixel = [&](int x, int y, uint16_t p) { tra.pix.push_back(uint32_t(x) | uint32_t(y) << 9 | uint32_t(p) << 18); };
    b.onPixel = [&](int x, int y, uint16_t p) { trb.pix.push_back(uint32_t(x) | uint32_t(y) << 9 | uint32_t(p) << 18); };
    auto sameTrace = [&] {
        if (tra.cyc.size() != trb.cyc.size() || tra.pix != trb.pix) return false;
        for (size_t i = 0; i < tra.cyc.size(); i++)
            if (tra.cyc[i].addr != trb.cyc[i].addr || tra.cyc[i].data != trb.cyc[i].data || tra.cyc[i].read != trb.cyc[i].read) return false;
        return true;
    };
    auto sameBoardFiles = [&] {
        // per-process names: several board runs may go at once
        const std::string tag = std::to_string(_getpid());
        std::string fa = "build/sim/eq_a" + tag + ".state", fb = "build/sim/eq_b" + tag + ".state";
        if (!a.saveState(fa) || !b.saveState(fb)) return false;
        auto rd = [](const std::string& f) { std::vector<uint8_t> v; FILE* h = fopen(f.c_str(), "rb"); if (!h) return v; int c; while ((c = fgetc(h)) != EOF) v.push_back(uint8_t(c)); fclose(h); return v; };
        bool same = rd(fa) == rd(fb);
        remove(fa.c_str()); remove(fb.c_str());
        return same;
    };
    if (!sameChip(a.cpu, b.cpu, "2A03", 0) || !sameChip(a.ppu, b.ppu, "2C02", 0) || !sameBoardFiles()) { printf("MISMATCH at start\n"); return 1; }
    size_t pi = 0;
    uint8_t pad = 0;
    uint64_t nCyc = 0, nPix = 0, nHash = 0;
    for (uint64_t i = 1; i <= steps; i++) {
        while (pi < pads.size() && pads[pi].first < i) pad = pads[pi++].second;
        a.setPad(0, pad); b.setPad(0, pad);
        auto t1 = Clock::now(); a.masterHalfStep();
        auto t2 = Clock::now(); b.masterHalfStep();
        auto t3 = Clock::now();
        ta += secs(t1, t2); tb += secs(t2, t3);
        // complete node/transistor state of both chips, every half step
        bool ok = sameChip(a.cpu, b.cpu, "2A03", i, false) && sameChip(a.ppu, b.ppu, "2C02", i, false);
        if (ok && (a.cpuCycles() != b.cpuCycles() || a.frames() != b.frames() || a.masterHalfSteps() != b.masterHalfSteps() || !sameTrace())) {
            printf("MISMATCH board counters/trace at step %llu\n", (unsigned long long)i); ok = false;
        }
        // stateHash: both chips and the board (chips + RAM)
        if (ok && (i % hashEvery == 0 || i == steps)) {
            nHash++;
            const uint64_t hca = a.cpu.stateHash(), hcb = b.cpu.stateHash(), hpa = a.ppu.stateHash(), hpb = b.ppu.stateHash();
            if (hca != hcb || hpa != hpb || a.stateHash() != b.stateHash()) {
                printf("MISMATCH stateHash at step %llu: cpu %016llx/%016llx ppu %016llx/%016llx\n", (unsigned long long)i,
                       (unsigned long long)hca, (unsigned long long)hcb, (unsigned long long)hpa, (unsigned long long)hpb);
                ok = false;
            }
        }
        if (ok && (i % 50000 == 0 || i == steps) && !sameBoardFiles()) { printf("MISMATCH board savestate at step %llu\n", (unsigned long long)i); ok = false; }
        if (!ok) { printf("BOARD FAILED\n"); return 1; }
        nCyc += tra.cyc.size(); nPix += tra.pix.size();
        tra.cyc.clear(); trb.cyc.clear(); tra.pix.clear(); trb.pix.clear();   // compared above
        if (i % 50000 == 0)
            printf("  step %llu: cpu cycles %llu frames %llu, %llu bus cycles / %llu pixels compared, hash %016llx (new %.1fs, ref %.1fs)\n",
                   (unsigned long long)i, (unsigned long long)a.cpuCycles(), (unsigned long long)a.frames(), (unsigned long long)nCyc,
                   (unsigned long long)nPix, (unsigned long long)a.stateHash(), ta, tb);
    }
    printf("BOARD OK: %llu half steps identical (%s), %llu hash checks, %llu bus cycles / %llu pixels compared, cpu cycles %llu, frames %llu, final hash %016llx; new %.2fs, reference %.2fs (%.2fx)\n",
           (unsigned long long)steps, fromState ? stateFile.c_str() : "power-on", (unsigned long long)nHash, (unsigned long long)nCyc,
           (unsigned long long)nPix, (unsigned long long)a.cpuCycles(), (unsigned long long)a.frames(), (unsigned long long)a.stateHash(), ta, tb, tb / ta);
    return 0;
}
