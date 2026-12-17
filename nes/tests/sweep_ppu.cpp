// Exhaustive sweep of mid-line rendering toggles: fast PPU vs the RP2C02G
// netlist. Both are snapshotted at the start of a line; every trial restores
// them, turns rendering off with a $2001 write that starts at a given master
// clock, back on `gap` CPU cycles later, and runs on into the next line.
//   sweep_ppu <line> <gap> [seed] [first tick] [last tick] [step] [-v] [--mask1 hex] [--mask2 hex]
// Prints the first difference of each failing trial and where the writes ended.
#include <iterator>
#include <algorithm>
#include <cstring>
#define private public
#include "../src/fast/ppu2c02.h"
#undef private
#include "../src/fast/ppu2c02.cpp"
namespace sw { extern int swShuffle; extern uint32_t swRng; }
#define DIFF_NO_MAIN
#include "diff_ppu.cpp"

int main(int argc, char** argv) {
    std::vector<int> n; bool verbose = false; int m1 = 0, m2 = 0x1E; bool pix = true, showRacy = false, showOam = false, ptr = false, full = false; std::string watch; int orders = 4;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) verbose = true;
        else if (!strcmp(argv[i], "--orders")) orders = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ptr")) ptr = true;       // compare spr_ptr only (and not v)
        else if (!strcmp(argv[i], "--full")) full = true;     // run on after a difference
        else if (!strcmp(argv[i], "--oam")) showOam = true;
        else if (!strcmp(argv[i], "--racy")) showRacy = true;
        else if (!strcmp(argv[i], "--nopix")) pix = false;
        else if (!strcmp(argv[i], "--mask1")) m1 = int(strtol(argv[++i], nullptr, 16));
        else if (!strcmp(argv[i], "--mask2")) m2 = int(strtol(argv[++i], nullptr, 16));
        else if (!strcmp(argv[i], "--watch")) watch = argv[++i];   // "H1,H2,node,bus*bits,..." (one trial: every half clock)
        else n.push_back(atoi(argv[i]));
    }
    auto arg = [&](size_t i, int d) { return i < n.size() ? n[i] : d; };
    int line = arg(0, 20), gap = arg(1, 2); unsigned seed = unsigned(arg(2, 1)); int from = arg(3, 0), to = arg(4, 1364), step = arg(5, 1);
    Diff d; if (!d.init()) return 1;
    d.maxFailures = 1 << 30;
    std::mt19937 rng(seed);
    for (int i = 0; i < 0x2000; i++) d.setMem(i, uint8_t(rng()));
    for (int i = 0; i < 0x800; i++) d.setMem(0x2000 + i, uint8_t(rng()));
    P.clear();
    W(0, 0); W(1, 0); W(6, 0x3F); W(6, 0x00);
    for (int i = 0; i < 32; i++) { W(7, uint8_t(rng() & 0x3F)); I(); }
    W(3, 0);
    // some sprites in range of the line, not all in the first slots
    for (int i = 0; i < 64; i++) {
        int y = rng() % 5 == 0 ? line - int(rng() % 8) : int(rng() % 240); if (y < 0) y += 240;
        W(4, y); I(); W(4, int(rng() & 0xFF)); I(); W(4, int(rng() & 0xFF)); I(); W(4, int(rng() & 0xFF)); I();
    }
    RunTo(241, 2); W(6, 0x20); W(6, 0x00); W(5, int(rng() & 0xFF)); W(5, int(rng() % 240)); W(0, int(rng() & 0x3B)); W(1, m2);
    RunTo(line == 0 ? 261 : line - 1, 334);
    std::vector<std::string> w; for (size_t a = 0; a < watch.size();) { size_t e = watch.find(',', a); if (e == std::string::npos) e = watch.size(); w.push_back(watch.substr(a, e - a)); a = e + 1; }
    if (w.size() > 2) d.net.onHalf = [&] {
        int H = d.net.H(); if (getenv("WATCHLINE") && d.net.V() != atoi(getenv("WATCHLINE"))) return; if (H < atoi(w[0].c_str()) || H > atoi(w[1].c_str())) return;
        printf("H%d.%c ce%d", H, "01234567"[(d.net.half) & 7], !d.net.ceLow);
        for (size_t k = 2; k < w.size(); k++) { auto st = w[k].find('*'); if (st != std::string::npos && st > 0 && st + 1 < w[k].size()) printf(" %s=%X", w[k].substr(0, st).c_str(), d.net.bits(w[k].substr(0, st).c_str(), atoi(w[k].c_str() + st + 1))); else printf(" %s=%d", w[k].c_str(), d.net.hi(w[k].c_str())); }
        auto dd = d.ppu->debug(); auto* im = d.ppu->d_; printf(" | fast v%04X addr%02X p%02X po%d ef%d cc%d bus%02X rb%X pa%d\n", dd.v, dd.oamAddr, im->oam2Addr | (im->ptrHi ? 32 : 0), im->ptrOvf, im->endFlag, im->copyCount, im->oamBus, im->rowBuf, im->pendAddrInc);
    };
    if (getenv("FASTTRACE")) d.onFast = [&] {
        auto* im = d.ppu->d_; int H = im->h; if (w.size() < 2 || im->vline != atoi(getenv("WATCHLINE")) || H < atoi(w[0].c_str()) || H > atoi(w[1].c_str())) return;
        printf("F%d.%d ce%d addr%02X p%02X po%d ef%d cc%d bus%02X rb%X pa%d ren%d pla%X v%04X\n", H, im->q, !im->ceLow, im->oamAddr, im->oam2Addr | (im->ptrHi ? 32 : 0), im->ptrOvf, im->endFlag, im->copyCount, im->oamBus, im->rowBuf, im->pendAddrInc, im->rendering, im->renPla & 7, im->v);
    };
    if (getenv("SETUPHIST")) d.histAll = true;
    if (!d.run(P) || d.failures) { printf("setup failed\n"); return 2; }
    while (!(d.net.V() == line && d.net.H() == 0)) d.tickBoth();
    auto snap = d.net.save(); fast::Ppu2C02::Impl fs(*d.ppu->d_); auto mem = d.map->chr;
    (void)mem;
    d.quiet = true; d.checkPtr = true;
    if (ptr) { d.checkBus = d.checkOam = pix = false; d.ptrOnly = true; }
    int bad = 0, total = 0, racy = 0, never = 0;
    for (int t = from; t < to; t += step) {
      std::string first; bool same = true, any = false, hit = false;
      for (int order = 0; order < orders; order++) {
        d.net.onCeRise = [order](bool on) { sw::swShuffle = on ? order : 0; };
        sw::swRng = 12345u * unsigned(order) + 1;
        d.net.load(snap); delete d.ppu->d_; d.ppu->d_ = new fast::Ppu2C02::Impl(fs);
        d.netEv.clear(); d.fastEv.clear(); d.netPx.clear(); d.failures = 0; d.lastFail.clear(); d.lastOamCheckLine = -1;
        d.net.cpuBus = 0; d.nes.setOpenBus(0);
        for (int i = 0; i < t; i++) d.tickBoth();
        auto pos = [&] { char b[40]; snprintf(b, sizeof b, "V%d H%d.%d", d.ppu->scanline(), d.ppu->dot(), d.ppu->debug().phase); return std::string(b); };
        std::string offAt, onAt = "-", failAt;
        auto cyc = [&](char k, int v) { d.cycle(k, 1, v); if (d.failures && failAt.empty()) failAt = pos(); };
        cyc('w', m1); offAt = pos();
        for (int i = 1; i < gap && (full || failAt.empty()); i++) cyc('i', 0);
        if (full || failAt.empty()) { cyc('w', m2); onAt = pos(); }
        int endV = line + 2;
        while ((full || failAt.empty()) && d.net.V() < endV && d.net.V() >= line) cyc('i', 0);
        sw::swShuffle = 0;
        bool f = !failAt.empty() && (pix || d.lastFail.compare(0, 5, "pixel"));
        std::string r = f ? failAt + ": " + d.lastFail : "";
        if (getenv("EACH")) printf("o%d t%d on %s: %s\n", order, t, onAt.c_str(), r.empty() ? "match" : r.c_str());
        any |= f; hit |= !f;
        if (order == 0) first = r; else if (r != first) same = false;
        if (order + 1 < orders) continue;
        if (any && !same) { racy++; if (!hit) { never++; if (verbose) printf("N%d off %s on %s never matches; as simulated: %s\n", t, offAt.c_str(), onAt.c_str(), first.c_str()); } if (verbose && showRacy) printf("r%d off %s on %s racy; as simulated: %s\n", t, offAt.c_str(), onAt.c_str(), first.c_str()); }
        if (!same) failAt.clear();
        total++;
        if (!failAt.empty() && (pix || d.lastFail.compare(0, 5, "pixel"))) {
            bad++;
            if (showOam) for (int r = 0; r < 32; r++) {
                bool df = false; for (int k = 0; k < 8; k++) df |= d.net.oam(r * 8 + k) != d.ppu->oam(r * 8 + k);
                if (d.net.oam(256 + r) != d.ppu->oam(256 + r)) df = true;
                printf("  %c%2d net", df ? '*' : ' ', r); for (int k = 0; k < 8; k++) printf(" %02X", d.net.oam(r * 8 + k)); printf(" /%02X  fast", d.net.oam(256 + r));
                for (int k = 0; k < 8; k++) printf(" %02X", d.ppu->oam(r * 8 + k)); printf(" /%02X\n", d.ppu->oam(256 + r));
            }
            if (verbose) printf("t%d off %s on %s at %s: %s\n", t, offAt.c_str(), onAt.c_str(), failAt.c_str(), d.lastFail.c_str());
        }
      }
    }
    printf("line %d gap %d seed %u: %d of %d trials differ, %d more depend on the evaluation order, %d of them never match\n", line, gap, seed, bad, total, racy, never);
    return 0;
}
