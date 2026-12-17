// The console's video section at transistor level: S-PPU1 (5C77, extracted by
// tools/extract_ppu.cpp), S-PPU2 (5C78) and 2 x 32K x 8 of video RAM, with the
// CPU's B-bus and master clock supplied by the caller.
#pragma once
#include "../../src/switch/chip.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace sw {
struct VideoBoard {
    Chip p1, p2;
    uint8_t vram[2][0x8000] = {};
    uint64_t halves = 0;
    int dataBus = 0;

    struct Wire { Chip* from; NodeId a; Chip* to; NodeId b; int last; };
    std::vector<Wire> wires;
    NodeId x1, x2, pa1[8], pa2[8], d1[8], d2[8], rd1, rd2, wr1, wr2;
    NodeId vd[2][8], vdp2[2][8], ext[8], va[2][15], vwr[2], vrd, rgb[15];

    static std::string s(const char* p, int i) { return p + std::to_string(i); }
    explicit VideoBoard(const std::string& dir = "data/") {
        std::string err;
        if (!p1.load(dir + "5c77.net", &err) || !p2.load(dir + "5c78.net", &err)) { fprintf(stderr, "%s\n", err.c_str()); exit(1); }
        x1 = p1.node("xin"); x2 = p2.node("xin"); rd1 = p1.node("/pard"); rd2 = p2.node("/pard"); wr1 = p1.node("/pawr"); wr2 = p2.node("/pawr");
        for (int i = 0; i < 8; i++) {
            pa1[i] = p1.node(s("pa", i)); pa2[i] = p2.node(s("pa", i)); d1[i] = p1.node(s("d", i)); d2[i] = p2.node(s("d", i));
            vd[0][i] = p1.node(s("vda", i)); vd[1][i] = p1.node(s("vdb", i)); vdp2[0][i] = p2.node(s("vda", i)); vdp2[1][i] = p2.node(s("vdb", i)); ext[i] = p2.node(s("ext", i));
        }
        for (int i = 0; i < 14; i++) { va[0][i] = p1.node(s("vaa", i)); va[1][i] = p1.node(s("vab", i)); }
        va[0][14] = va[1][14] = p1.node("va14");
        vwr[0] = p1.node("/vawr"); vwr[1] = p1.node("/vbwr"); vrd = p1.node("/vrd");
        const char* c[3] = {"_red", "_green", "_blue"};
        for (int k = 0; k < 3; k++) for (int i = 0; i < 5; i++) rgb[k * 5 + i] = p2.node(s(c[k], i));
        auto w = [&](Chip& f, const char* a, Chip& t, const char* b) { wires.push_back({&f, f.node(a), &t, t.node(b), -1}); };
        w(p2, "/resout0", p1, "/reset"); w(p1, "/5mout", p1, "/5min"); w(p1, "/5mout", p2, "/5min");   // PPU2's own /5mout only goes to the expansion port
        for (const char* n : {"/hcld", "/vcld", "field", "chr0", "chr1", "chr2", "chr3", "prio0", "prio1", "color0", "color1", "color2"}) w(p1, n, p2, n);
        w(p1, "/over", p2, "/over1"); w(p1, "/over", p2, "/over2");
        powerOn();
    }
    static void set(Chip& c, NodeId n, bool v) { if (v ? !c.pullsUp(n) : !c.pullsDown(n)) v ? c.pullHigh(n) : c.pullLow(n); }
    static void flt(Chip& c, NodeId n) { if (c.pullsUp(n) || c.pullsDown(n)) c.pullFloat(n); }
    void powerOn() {
        p1.powerOn(); p2.powerOn();
        for (const char* n : {"/extsync"}) p1.pullHigh(p1.node(n));
        for (const char* n : {"hvcmode", "palmode", "/master", "tst0", "tst1", "tst2"}) p1.pullLow(p1.node(n));
        for (const char* n : {"extlatch"}) p2.pullHigh(p2.node(n));
        for (const char* n : {"hvcmode", "palmode", "tst12", "tst13", "tst14", "tst15", "/reset"}) p2.pullLow(p2.node(n));
        for (int i = 0; i < 8; i++) { p1.pullLow(pa1[i]); p2.pullLow(pa2[i]); }
        p1.pullHigh(rd1); p1.pullHigh(wr1); p2.pullHigh(rd2); p2.pullHigh(wr2); p1.pullLow(x1); p2.pullLow(x2);
        for (auto& w : wires) { w.to->pullLow(w.b); w.last = 0; }
        p1.clearPending(); p2.clearPending(); p1.recalcAll(); p2.recalcAll(); settle();
        for (int i = 0; i < 32; i++) half();
        p2.setHigh(p2.node("/reset")); settle();
    }
    int vaddr(int k) const { int a = 0; for (int i = 0; i < 15; i++) a |= p1.isHigh(va[k][i]) << i; return a; }
    // Video RAM access time: the chips latch the bus with the clock edge that also
    // changes the address, so data must follow the address later, as in the console.
    static constexpr int kAccess = 4;   // half master clocks, 93 ns
    int (*ov)(void*) = nullptr; void* octx = nullptr; int vout = -1, pipe[kAccess] = {-1, -1, -1, -1};
    void vramStep() {
        const int v = ov ? ov(octx) : p1.isHigh(vrd) ? -1 : vram[0][vaddr(0)] | vram[1][vaddr(1)] << 8;
        vout = v < 0 ? -1 : pipe[0]; for (int i = 0; i + 1 < kAccess; i++) pipe[i] = pipe[i + 1]; pipe[kAccess - 1] = v;
    }
    // board-level connections, until nothing moves
    void settle() {
        for (int it = 0; it < 12; it++) {
            for (auto& w : wires) { const int v = w.from->isHigh(w.a); if (v != w.last) { w.last = v; v ? w.to->pullHigh(w.b) : w.to->pullLow(w.b); } }
            for (int k = 0; k < 2; k++) {
                if (!p1.isHigh(vwr[k])) { int v = 0; for (int i = 0; i < 8; i++) v |= p1.isHigh(vd[k][i]) << i; vram[k][vaddr(k)] = uint8_t(v); }
                if (vout >= 0) for (int i = 0; i < 8; i++) set(p1, vd[k][i], vout >> (k * 8 + i) & 1);
                else for (int i = 0; i < 8; i++) flt(p1, vd[k][i]);
            }
            const bool a = p1.hasPending(); if (a) p1.recalc();
            for (int k = 0; k < 2; k++) for (int i = 0; i < 8; i++) { const bool v = p1.isHigh(vd[k][i]); set(p2, vdp2[k][i], v); if (k) set(p2, ext[i], v); }
            const bool b = p2.hasPending(); if (b) p2.recalc();
            if (!a && !b) return;
        }
        fprintf(stderr, "video board did not settle at half %llu\n", (unsigned long long)halves);
    }
    void half() {
        const bool v = !p1.pullsUp(x1);
        vramStep();
        set(p1, x1, v); set(p2, x2, v); p1.recalc(); p2.recalc(); settle(); halves++;
    }
    void clocks(int n) { for (n *= 2; n-- > 0;) { half(); if (onHalf) onHalf(ctx); } }
    void (*onHalf)(void*) = nullptr; void* ctx = nullptr;
    int idle = 18;   // clocks of other CPU cycles before each access (DMA: 2)
    void addr(int a) { for (int i = 0; i < 8; i++) { set(p1, pa1[i], a >> i & 1); set(p2, pa2[i], a >> i & 1); } }
    // one 6-clock CPU cycle
    void write(int a, int v) {
        clocks(idle);
        addr(a); for (int i = 0; i < 8; i++) { set(p1, d1[i], v >> i & 1); set(p2, d2[i], v >> i & 1); } p1.recalc(); p2.recalc(); clocks(2);
        set(p1, wr1, 0); set(p2, wr2, 0); p1.recalc(); p2.recalc(); settle(); clocks(4);
        set(p1, wr1, 1); set(p2, wr2, 1); p1.recalc(); p2.recalc(); settle();
        for (int i = 0; i < 8; i++) { flt(p1, d1[i]); flt(p2, d2[i]); } p1.recalc(); p2.recalc(); settle(); dataBus = v;
    }
    int read(int a) {
        clocks(idle);
        addr(a); p1.recalc(); p2.recalc(); clocks(2);
        set(p1, rd1, 0); set(p2, rd2, 0); p1.recalc(); p2.recalc(); settle(); clocks(4);
        int v = 0; for (int i = 0; i < 8; i++) { int a1 = p1.drivenValue(d1[i]), a2 = p2.drivenValue(d2[i]); v |= (a1 >= 0 ? a1 : a2 >= 0 ? a2 : dataBus >> i & 1) << i; }
        set(p1, rd1, 1); set(p2, rd2, 1); p1.recalc(); p2.recalc(); settle(); return dataBus = v;
    }
    int color() const { int v = 0; for (int i = 0; i < 15; i++) v |= p2.isHigh(rgb[i]) << i; return v; }
};
}
