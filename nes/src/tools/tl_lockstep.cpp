// Lockstep differential test: runs the transistor-level board and the fast
// core side by side from power on and compares every CPU bus cycle (address,
// data, direction) and every finished frame. Stops at the first divergence and
// prints the surrounding history from both.
// The board's power-on offset (--tl-align, master clocks) moves the PPU one
// step back per count, --fast-align one step forward. Pairs that start in the
// same state (dot phase, whole dots and APU phase):
//   --tl-align 0  --fast-align 0     --tl-align 11 --fast-align 1
//   --tl-align 10 --fast-align 2     --tl-align 9  --fast-align 3
// (tools/tl_align_check.sh runs all four; other pairs are out of step by a
// fraction of a dot or more, which a ROM that never hits an edge won't show.)
//   tl_lockstep <rom> [cycles] [--tl-align N] [--fast-align N] [--pad frame:hex]... [--data dir] [--pix-from F] [--ram]
// (copy of lockstep.cpp for the TL board work: data dir option, pixel compare
//  only from frame --pix-from (default 3), dumps result RAM $0400-$04BF on exit)
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <string>

#include "../common/cart.h"
#include "../common/palette.h"
#include "../fast/input.h"
#include "../fast/nes.h"
#include "../fast/cpu2a03.h"
#include "../tlnes/board.h"

using common::CpuCycleTrace;

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: lockstep <rom> [cycles] [--tl-align N] [--fast-align N] [--pad frame:hex]\n"); return 2; }
    std::string rom = argv[1];
    uint64_t cycles = 100000;
    int tlAlign = 0, fastAlign = 0;
    bool noPixels = false;   // --no-pixels: compare CPU bus cycles only
    std::string dataDir = "data"; uint64_t pixFrom = 3;
    std::map<uint64_t, uint8_t> pads;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--no-pixels")) { noPixels = true; continue; }
        if (!strcmp(argv[i], "--data")) { dataDir = argv[++i]; continue; }
        if (!strcmp(argv[i], "--pix-from")) { pixFrom = strtoull(argv[++i], 0, 10); continue; }
        if (!strcmp(argv[i], "--tl-align")) tlAlign = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--fast-align")) fastAlign = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--pad")) { unsigned long long f; unsigned b; sscanf(argv[++i], "%llu:%x", &f, &b); pads[f] = uint8_t(b); }
        else cycles = strtoull(argv[i], nullptr, 10);
    }
    common::Cart cart; std::string err;
    if (!cart.load(rom, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }

    tl::Board tlb;
    if (!tlb.init(dataDir, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    tlb.insert(&cart);
    fast::Nes nes;
    if (!nes.loadCart(cart, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    auto pad = std::make_unique<fast::StandardPad>();
    fast::StandardPad* padp = pad.get();
    nes.setInput(0, std::move(pad));

    std::deque<CpuCycleTrace> qa, qb;           // pending (unmatched) cycles
    std::deque<CpuCycleTrace> histA, histB;     // matched history
    tlb.onCpuCycle = [&](const CpuCycleTrace& t) { qa.push_back(t); };
    nes.onCpuCycle = [&](const CpuCycleTrace& t) { qb.push_back(t); };
    tlb.powerOn(tlAlign);
    nes.setPowerOnState(fast::Nes::PowerOnState::Netlist);   // compare against the netlist's power-on state
    nes.powerOn(fastAlign);

    // The two power-on sequences differ before the reset vector fetch; start
    // the comparison at each side's first $FFFC read.
    auto syncVec = [](std::deque<CpuCycleTrace>& q, auto step) {
        for (;;) {
            while (!q.empty() && q.front().addr != 0xFFFC) q.pop_front();
            if (!q.empty()) return;
            step();
        }
    };
    syncVec(qa, [&] { tlb.masterHalfStep(); });
    syncVec(qb, [&] { nes.cpu().runInstruction(); });

    uint64_t matched = 0;
    uint64_t lastFrameTl = tlb.frames(), lastFrameFast = nes.frames();
    auto t0 = std::chrono::steady_clock::now();
    auto dump = [&](const char* why) {
        printf("DIVERGENCE after %llu matched cycles: %s\n", (unsigned long long)matched, why);
        printf("   %-22s | %-22s\n", "transistor", "fast");
        size_t n = histA.size();
        for (size_t i = 0; i < n; i++)
            printf("   %c %04X %02X             | %c %04X %02X\n", histA[i].read ? 'R' : 'W', histA[i].addr, histA[i].data,
                   histB[i].read ? 'R' : 'W', histB[i].addr, histB[i].data);
        for (size_t i = 0; i < 6; i++) {
            printf(" > ");
            if (i < qa.size()) printf("%c %04X %02X             | ", qa[i].read ? 'R' : 'W', qa[i].addr, qa[i].data); else printf("%-22s | ", "");
            if (i < qb.size()) printf("%c %04X %02X", qb[i].read ? 'R' : 'W', qb[i].addr, qb[i].data);
            printf("\n");
        }
        printf("TL frame %llu fast frame %llu, TL cycles %llu\n", (unsigned long long)tlb.frames(), (unsigned long long)nes.frames(), (unsigned long long)tlb.cpuCycles());
        for (int r = 0x400; r < 0x4C0; r += 16) {
            printf("%04X TL  :", r); for (int k = 0; k < 16; k++) printf(" %02X", tlb.ram()[r + k]);
            printf("\n%04X fast:", r); for (int k = 0; k < 16; k++) printf(" %02X", nes.ram()[r + k]);
            printf("\n");
        }
        printf("zp TL  :"); for (int k = 0; k < 32; k++) printf(" %02X", tlb.ram()[k]);
        printf("\nzp fast:"); for (int k = 0; k < 32; k++) printf(" %02X", nes.ram()[k]);
        printf("\n");
        common::writePpm("lockstep_tl.ppm", tlb.frame());
        common::writePpm("lockstep_fast.ppm", nes.frame());
        fflush(stdout);
    };

    while (matched < cycles) {
        uint64_t frame = tlb.frames();
        uint8_t btn = 0;
        for (auto& [f, b] : pads) if (f <= frame) btn = b;
        tlb.setPad(0, btn);
        padp->setButtons(btn);
        while (qa.empty()) tlb.masterHalfStep();
        while (qb.empty()) nes.cpu().runInstruction();
        while (!qa.empty() && !qb.empty()) {
            CpuCycleTrace a = qa.front(), b = qb.front();
            qa.pop_front(); qb.pop_front();
            histA.push_back(a); histB.push_back(b);
            if (histA.size() > 40) { histA.pop_front(); histB.pop_front(); }
            if (a.addr != b.addr || a.data != b.data || a.read != b.read) { dump("bus cycle mismatch"); return 1; }
            matched++;
        }
        if (tlb.frames() != lastFrameTl && nes.frames() != lastFrameFast) {
            lastFrameTl = tlb.frames(); lastFrameFast = nes.frames();
            int diff = 0, first = -1;
            for (int i = 0; i < 256 * 240; i++) if (tlb.frame()[i] != nes.frame()[i]) { diff++; if (first < 0) first = i; }
            double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            printf("frame %llu: %llu cycles matched, %d pixels differ (%.0fs)\n", (unsigned long long)lastFrameTl,
                   (unsigned long long)matched, diff, s);
            fflush(stdout);
            if (diff && !noPixels && lastFrameTl >= pixFrom) { printf("first differing pixel x=%d y=%d tl=%03X fast=%03X\n", first % 256, first / 256, tlb.frame()[first], nes.frame()[first]); dump("pixel mismatch"); return 1; }
        }
    }
    printf("OK: %llu cycles identical\n", (unsigned long long)matched);
    return 0;
}
