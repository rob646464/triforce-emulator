#include <vector>
// Differential test: fast Ppu2C02 vs the RP2C02G netlist, driven by the same
// CPU bus cycles at the same master-clock phases. Compares, at the end of
// every CPU cycle: register read values, /NMI, v/t/x/w, OAMADDR and the
// status flags; continuously: VRAM bus events (ALE address, /RD and /WR
// addresses, per master clock) and every output pixel.
//
//   diff_ppu <scenario> [seed] [options]
// Scenarios: see main(). Options: --align N (extra master clocks before the
// first CPU cycle), --frames N, --quiet, --nostate, --nobus.
#include "ppu_net.h"
#include "probe_ppu_common.h"
#include "ppu_fast_shim.h"

#include <algorithm>
#include <cstdarg>
#include <deque>
#include <cstring>
#include <random>
#include <string>

struct Ev { uint64_t tick; char kind; uint16_t addr; };
static std::string evs(const Ev& e) { char b[64]; snprintf(b, sizeof b, "t%llu %c %04X", (unsigned long long)e.tick, e.kind, e.addr); return b; }

struct Op { char kind; int reg; int val; int v, h; };   // kind: w r i (idle) R (run to v,h) T (ticks) C (compare fb)

struct Diff {
    NetPpu net;
    fast::Nes nes;
    fast::TestMapper* map = nullptr;
    fast::Ppu2C02* ppu = nullptr;
    std::deque<Ev> netEv, fastEv;
    std::deque<std::string> history;
    std::function<void()> onFast;
    bool histAll = false, checkState = true, checkBus = true, checkOam = true, checkPtr = false, ptrOnly = false, quiet = false;
    uint64_t cycles = 0;
    std::string lastFail;
    int failures = 0, maxFailures = 1;
    std::vector<uint16_t> netFb = std::vector<uint16_t>(256 * 240, 0xFFFF);
    struct Px { int x, y; uint16_t c; uint64_t tick; };
    std::deque<Px> netPx, fastPx;

    bool init() {
        if (!netReady(net)) return false;
        common::Cart cart; std::string err;
        nes.loadCart(cart, &err);
        map = static_cast<fast::TestMapper*>(nes.mapper());
        ppu = &nes.ppu();
        ppu->setPowerOnLead(0);
        ppu->powerOn();
        ppu->setIoDecay(false);
        uint64_t ticks = net.half / 2;
        for (uint64_t i = 0; i < ticks; i++) ppu->masterTick();
        net.onBus = [&](uint16_t a, char k) { if (checkBus) netEv.push_back({(net.half + 1) / 2, k, a}); };
        map->onBus = [&](uint16_t a, char k, uint8_t) { auto dd = ppu->debug(); if (checkBus && !dd.busRewrite && !dd.hiAddrOnly) fastEv.push_back({dd.ticks, k, uint16_t(a & 0x3FFF)}); };
        net.onPixel = [&](int x, int y, uint16_t c) { netPx.push_back({x, y, c, net.half / 2}); };
        return true;
    }
    void setMem(int addr, uint8_t v) {
        if (addr & 0x2000) { net.ciram[net.ciIndex(uint16_t(addr))] = v; map->ci(uint16_t(addr)) = v; }
        else { net.chr[addr & 0x1FFF] = v; map->chr[addr & 0x1FFF] = v; }
    }
    void fail(const char* fmt, ...) {
        va_list ap; va_start(ap, fmt);
        char buf[512]; vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
        if (quiet) { if (!failures++) lastFail = buf; return; }
        printf("MISMATCH at cycle %llu (net V%d H%d half%llu, fast V%d H%d ph%d): %s\n", (unsigned long long)cycles, net.V(), net.H(),
               (unsigned long long)net.half, ppu->scanline(), ppu->dot(), ppu->debug().phase, buf);
        for (auto& s : history) printf("   | %s\n", s.c_str());
        failures++;
    }
    void compareBus() {
        // events are compared once both sides have produced them
        while (!netEv.empty() && !fastEv.empty()) {
            Ev a = netEv.front(), b = fastEv.front();
            if (a.tick != b.tick || a.kind != b.kind || a.addr != b.addr) {
                std::string ns, fs;
                for (size_t i = 0; i < std::min<size_t>(6, netEv.size()); i++) ns += evs(netEv[i]) + ", ";
                for (size_t i = 0; i < std::min<size_t>(6, fastEv.size()); i++) fs += evs(fastEv[i]) + ", ";
                fail("bus event: net {%s} fast {%s}", ns.c_str(), fs.c_str());
                netEv.clear(); fastEv.clear();
                return;
            }
            netEv.pop_front(); fastEv.pop_front();
        }
        // a side that is far ahead without the other producing anything
        uint64_t now = net.half / 2;
        if (!netEv.empty() && netEv.front().tick + 64 < now && fastEv.empty()) { fail("bus event only in net: %s", evs(netEv.front()).c_str()); netEv.clear(); }
        if (!fastEv.empty() && fastEv.front().tick + 64 < now && netEv.empty()) { fail("bus event only in fast: %s", evs(fastEv.front()).c_str()); fastEv.clear(); }
    }
    void comparePixels() {
        // fast pixels: read from its framebuffer once the netlist emitted them
        while (!netPx.empty()) {
            Px p = netPx.front();
            // the fast PPU may lag up to one CPU cycle behind; only compare
            // pixels well in the past
            if (p.tick + 16 > net.half / 2) break;
            netPx.pop_front();
            uint16_t f = ppu->frame()[p.y * 256 + p.x];
            if (f != p.c) {
                fail("pixel x=%d y=%d net=%03X fast=%03X", p.x, p.y, p.c, f);
                if (quiet) { netPx.clear(); return; }
                printf("   net :"); for (int x = std::max(0, p.x - 12); x <= p.x; x++) printf(" %03X", net.fb[p.y * 256 + x]);
                printf("%c   fast:", 10); for (int x = std::max(0, p.x - 12); x <= std::min(255, p.x + 4); x++) printf(" %03X", ppu->frame()[p.y * 256 + x]);
                printf("%c", 10);
                netPx.clear(); return;
            }
        }
    }
    void compareState() {
        auto d = ppu->debug();
        int nv = net.bits("vramaddr_v", 15), nt = net.bits("vramaddr_t", 15), nx = net.bits("finex", 3), nw = net.hi("hvtog");
        int na = net.bits("spr_addr", 8);
        int nvbl = net.hi("vbl_flag"), ns0 = net.hi("spr0_hit"), novf = net.hi("spr_overflow");
        if (nv != d.v && !ptrOnly) fail("v net=%04X fast=%04X", nv, d.v);
        else if (nt != d.t) fail("t net=%04X fast=%04X", nt, d.t);
        else if (nx != d.x) fail("x net=%d fast=%d", nx, d.x);
        else if (nw != d.w) fail("w net=%d fast=%d", nw, d.w);
        else if (na != d.oamAddr) fail("oamaddr net=%02X fast=%02X", na, d.oamAddr);
        else if (checkPtr && int(net.bits("spr_ptr", 5)) != d.oam2Addr) fail("ptr net=%02X fast=%02X", net.bits("spr_ptr", 5), d.oam2Addr);
        else if (nvbl != d.vbl || ns0 != d.spr0 || novf != d.ovf) fail("flags net vbl%d s0%d ovf%d fast vbl%d s0%d ovf%d", nvbl, ns0, novf, d.vbl, d.spr0, d.ovf);
    }
    int lastOamCheckLine = -1; bool oamAll = false;
    void compareOam() {
        // primary OAM once per line at the start of the line, secondary at the end of evaluation
        int V = net.V(), H = net.H();
        if (!oamAll && (H < 4 || H > 12 || V == lastOamCheckLine)) return;
        lastOamCheckLine = V;
        for (int i = 0; i < 256; i++) {
            int n = net.oam(i), f = ppu->oam(i);
            if (n != f) {
                fail("OAM[%02X] net=%02X fast=%02X (line %d)", i, n, f, V);
                if (!quiet) for (int r = 0; r < 32; r++) {
                    printf("   row %2d net:", r); for (int k = 0; k < 8; k++) printf(" %02X", net.oam(r * 8 + k));
                    printf("   fast:"); for (int k = 0; k < 8; k++) printf(" %02X", ppu->oam(r * 8 + k)); putchar('\n');
                }
                return;
            }
        }
        for (int a = 0; a < 0x3000; a++) {
            if (a >= 0x2800) break;
            uint8_t n = net.mem(uint16_t(a)), f = (a & 0x2000) ? map->ci(uint16_t(a)) : map->chr[a];
            if (n != f) { fail("VRAM[%04X] net=%02X fast=%02X (line %d)", a, n, f, V); return; }
        }
        for (int i = 0; i < 32; i++) {
            if (getenv("PALDUMP") && i == 0 && V == atoi(getenv("PALDUMP"))) { printf("fast pal:"); for (int k = 0; k < 32; k++) printf(" %02X", ppu->palette(k)); printf("%c", 10); }
        }
        if (getenv("O2DUMP") && V == atoi(getenv("O2DUMP"))) { static int done; if (!done++) { printf("O2 V%d H%d:", V, net.H()); for (int k = 0; k < 32; k++) printf(" %02X", ppu->oam(256 + k)); printf("%c", 10); } }
        for (int i = 0; i < 32; i++) {
            int n = net.oam(256 + i), f = ppu->oam(256 + i);
            if (n != f) { fail("OAM2[%02X] net=%02X fast=%02X (line %d)", i, n, f, V); return; }
        }
    }
    // One CPU cycle on both sides.
    void cycle(char kind, int reg, int val) {
        bool access = kind == 'w' || kind == 'r';
        bool read = kind == 'r';
        static const bool nmit = getenv("NMIT") != nullptr;
        static int halfIdx; static bool lastNet;
        static const long emphAt = getenv("EMPHT") ? atol(getenv("EMPHT")) : -1;
        static const int emphN = getenv("EMPHN") ? atoi(getenv("EMPHN")) : 2;
        if (long(cycles) + emphN >= emphAt && long(cycles) < emphAt) { halfIdx = 0; net.onHalf = [this] { halfIdx++; printf("EMPHT half %d H%d px %03X pclk0 %d latch %02X cur %04X :", halfIdx, net.H(), net.pending, net.hi("pclk0"), net.latch, net.curAddr);
            { std::string l = getenv("EMPHNODE") ? getenv("EMPHNODE") : "pclk0"; size_t st = 0;
              while (st <= l.size()) { size_t e = l.find(',', st); if (e == std::string::npos) e = l.size(); std::string nmx = l.substr(st, e - st);
                size_t star = nmx.find('*'); if (star != std::string::npos) { int nb = atoi(nmx.c_str() + star + 1); if (!nb) nb = 5; nmx.resize(star); printf(" %s=%X", nmx.c_str(), net.bits(nmx.c_str(), nb)); } else printf(" %d", net.hi(nmx.c_str())); st = e + 1; } }
            if (getenv("EMPHO2")) printf(" o2=%02X %02X", net.oam(256), net.oam(256 + 31));
            printf("%c", 10); }; }
        else if (emphAt >= 0) net.onHalf = nullptr;
        if (nmit) { halfIdx = 0; lastNet = net.nmi(); net.onHalf = [this] { halfIdx++; if (net.nmi() != lastNet) { lastNet = net.nmi(); printf("NMIT net -> %d at half %d (V%d H%d)%c", lastNet, halfIdx, net.V(), net.H(), 10); } }; }
        static const int stale = getenv("STALE") ? int(strtol(getenv("STALE"), nullptr, 16)) : -1;   // bus value before every write
        if (stale >= 0 && access && !read) { net.cpuBus = uint8_t(stale); nes.setOpenBus(uint8_t(stale)); ppu->setBusPrev(uint8_t(stale)); }
        uint8_t nv = net.cpuCycle(access, read, uint8_t(reg), uint8_t(val));
        bool lastFast = ppu->nmiLine();
        for (int i = 0; i < fast::Ppu2C02::kAccessTick; i++) { ppu->masterTick(); if (onFast) onFast(); if (nmit && ppu->nmiLine() != lastFast) { lastFast = ppu->nmiLine(); printf("NMIT fast -> %d after tick %d%c", lastFast, i + 1, 10); } }
        uint8_t fv = 0;
        if (access) {
            if (read) { fv = ppu->read(uint16_t(0x2000 + reg)); nes.setOpenBus(fv); }
            else { nes.setOpenBus(uint8_t(val)); ppu->write(uint16_t(0x2000 + reg), uint8_t(val)); }
        }
        for (int i = fast::Ppu2C02::kAccessTick; i < 12; i++) { ppu->masterTick(); if (onFast) onFast(); if (nmit && ppu->nmiLine() != lastFast) { lastFast = ppu->nmiLine(); printf("NMIT fast -> %d after tick %d%c", lastFast, i + 1, 10); } }
        cycles++;
        char hb[256];
        snprintf(hb, sizeof hb, "cyc%llu V%d H%d %c%d:%02X -> net %02X fast %02X", (unsigned long long)cycles, net.V(), net.H(), kind, reg, val & 0xFF, nv, fv);
        if (access || histAll) {
            if (histAll) { auto dd = ppu->debug(); char x[96]; snprintf(x, sizeof x, " | addr n%02X f%02X ptr n%02X f%02X", net.bits("spr_addr", 8), dd.oamAddr, net.bits("spr_ptr", 6), dd.oam2Addr); strcat(hb, x); }
            history.push_back(hb); if (history.size() > (histAll ? 40u : (getenv("HISTN") ? unsigned(atoi(getenv("HISTN"))) : 12u))) history.pop_front();
        }
        if (read && getenv("PRH")) printf("READ %s%c", hb, 10);
        if (access && !read && getenv("PRW")) printf("WRITE %s%c", hb, 10);
        if (read && nv != fv) fail("read $200%d net=%02X fast=%02X", reg, nv, fv);
        if (net.nmi() != ppu->nmiLine()) fail("nmi net=%d fast=%d", net.nmi(), ppu->nmiLine());
        if (checkState && !(access && net.ceDelay)) compareState();   // (net /CE still low for half a period)
        if (checkBus) compareBus();
        if (checkOam) compareOam();
        comparePixels();
    }
    void tickBoth() {
        net.tick(); ppu->masterTick();
    }
    bool run(const std::vector<Op>& prog) {
        for (auto& op : prog) {
            if (failures >= maxFailures) return false;
            switch (op.kind) {
            case 'w': case 'r': case 'i': cycle(op.kind, op.reg, op.val); break;
            case 'o':
                // $2003 write whose stale (previous bus) value equals the new
                // data: with differing bits the zero-delay simulation walks the
                // OAM row decoder through intermediate rows (no hardware basis)
                {
                    int V = net.V(); bool rnd = (ppu->debug().mask & 0x18) != 0;
                    if (rnd && (V < 241 || V > 259) && !getenv("CHAOS_2003")) { cycle('i', 0, 0); break; }
                }
                net.cpuBus = uint8_t(op.val); nes.setOpenBus(uint8_t(op.val));
                cycle('w', 3, op.val);
                break;
            case 'p': case 'q': {
                // $2007 access only where the VRAM bus cannot fight (ALE + /RD
                // feedback loops with random memory have no defined result)
                int V = net.V(); bool rnd = (ppu->debug().mask & 0x18) != 0;
                bool safe = !rnd || (V >= 241 && V <= 259);
                if (safe) cycle(op.kind == 'p' ? 'r' : 'w', 7, op.val);
                else cycle(op.kind == 'p' ? 'r' : 'i', 2, 0);
                break;
            }
            case 'R': while (!(net.V() == op.v && net.H() >= op.h) && failures < maxFailures) cycle('i', 0, 0); break;
            case 'T': for (int i = 0; i < op.val; i++) tickBoth(); break;
            case 'x':   // write with the stale bus value of the real CPU (replay)
                net.cpuBus = uint8_t(op.v); nes.setOpenBus(uint8_t(op.v));
                cycle('w', op.reg, op.val);
                break;
            }
        }
        return failures == 0;
    }
};

static std::vector<Op> P;
static void W(int r, int v) { P.push_back({'w', r, v, 0, 0}); }
static void Rd(int r) { P.push_back({'r', r, 0, 0, 0}); }
static void I(int n = 1) { for (int i = 0; i < n; i++) P.push_back({'i', 0, 0, 0, 0}); }
static void RunTo(int v, int h) { P.push_back({'R', 0, 0, v, h}); }

#ifndef DIFF_NO_MAIN
int main(int argc, char** argv) {
    std::string scen = argc > 1 ? argv[1] : "regs";
    unsigned seed = argc > 2 ? unsigned(atoi(argv[2])) : 1;
    int align = 0, frames = 1, mask = 0x1E;
    Diff d;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--align")) align = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--frames")) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--nostate")) d.checkState = false;
        else if (!strcmp(argv[i], "--nobus")) d.checkBus = false;
        else if (!strcmp(argv[i], "--nooam")) d.checkOam = false;
        else if (!strcmp(argv[i], "--hist")) d.histAll = true;
        else if (!strcmp(argv[i], "--oamall")) d.oamAll = true;
        else if (!strcmp(argv[i], "--max")) d.maxFailures = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--mask")) mask = int(strtol(argv[++i], nullptr, 16));
    }
    if (!d.init()) return 1;
    for (int i = 3; i < argc; i++) if (!strcmp(argv[i], "--trace")) {
        // --trace V,H1,H2,sig1,sig2,...   (bus signals as name#n or name%suffix#n)
        static int tv, th1, th2; static std::vector<std::pair<std::string, std::vector<sw::NodeId>>> sigs;
        std::string spec = argv[++i]; std::vector<std::string> parts; size_t pos = 0;
        while (true) { size_t c = spec.find(',', pos); parts.push_back(spec.substr(pos, c == std::string::npos ? c : c - pos)); if (c == std::string::npos) break; pos = c + 1; }
        tv = atoi(parts[0].c_str()); th1 = atoi(parts[1].c_str()); th2 = atoi(parts[2].c_str());
        for (size_t k = 3; k < parts.size(); k++) {
            std::string sname = parts[k]; std::vector<sw::NodeId> nodes;
            auto hash = sname.find('#');
            if (hash != std::string::npos) {
                int n = atoi(sname.c_str() + hash + 1); std::string b = sname.substr(0, hash);
                for (int j = 0; j < n; j++) { auto pc = b.find('%'); nodes.push_back(d.net.c.node(pc == std::string::npos ? b + std::to_string(j) : b.substr(0, pc) + std::to_string(j) + b.substr(pc + 1))); }
            } else nodes.push_back(isdigit(sname[0]) ? sw::NodeId(atoi(sname.c_str())) : d.net.c.node(sname));
            sigs.push_back({sname, nodes});
        }
        static Diff* dp = &d;
        d.net.onHalf = [] {
            NetPpu& n = dp->net;
            if (n.V() != tv || n.H() < th1 || n.H() > th2 || (!n.clkHigh && !getenv("TRALL"))) return;
            auto dd = dp->ppu->debug();
            printf("TR V%d H%d pc0=%d |", n.V(), n.H(), n.hi("pclk0"));
            for (auto& sg : sigs) { uint32_t v = 0; for (size_t j = 0; j < sg.second.size(); j++) v |= uint32_t(n.c.isHigh(sg.second[j])) << j; printf(" %s=%X", sg.first.c_str(), v); }
            printf(" | fast addr=%02X ptr=%02X d=%02X pp=%X lo=%04X hi=%04X%c", dd.oamAddr, dd.oam2Addr, dd.oamBus, dd.palPtr, dd.bgLo, dd.bgHi, 10);
        };
    }
    std::mt19937 rng(seed);
    for (int i = 0; i < 0x2000; i++) d.setMem(i, uint8_t(rng()));
    for (int i = 0; i < 0x800; i++) d.setMem(0x2000 + i, uint8_t(rng()));
    for (int i = 0; i < align; i++) d.tickBoth();

    if (scen == "regs") {
        // register basics while not rendering
        W(0, 0); W(1, 0); Rd(2); I(); W(5, 0x7D); I(); W(5, 0x5E); W(6, 0x21); I(); W(6, 0x47); I(3);
        Rd(7); I(); Rd(7); I(); W(6, 0x3F); W(6, 0x00);
        for (int i = 0; i < 32; i++) { W(7, i * 5 + 1); I(); }
        W(6, 0x3F); W(6, 0x00); for (int i = 0; i < 32; i++) { Rd(7); I(); }
        W(3, 0x10); for (int i = 0; i < 16; i++) { W(4, i * 9); I(); }
        W(3, 0x10); for (int i = 0; i < 16; i++) { Rd(4); W(3, 0x11 + i); }
        Rd(0); Rd(1); Rd(3); Rd(5); Rd(6);
        RunTo(241, 0);
        for (int i = 0; i < 20; i++) { Rd(2); I(rng() % 3); }
        W(0, 0x80); I(10); W(0, 0); I(10); W(0, 0x80); Rd(2); I(10);
        RunTo(261, 0);
        for (int i = 0; i < 6; i++) { Rd(2); }
    } else if (scen == "palup") {
        // palette upload and $2007 reads/writes around $3Fxx in the picture, rendering off
        W(0, (seed & 1) ? 4 : 0); W(1, (seed & 2) ? 1 : 0); Rd(2);
        W(6, 0x3F); W(6, 0); for (int i = 0; i < 32; i++) { W(7, int(rng()) & 0x3F); I(); }
        RunTo(2, 10);
        for (int n = 0; n < 60; n++) {
            Rd(2); I(int(rng() % 4)); W(6, (rng() % 5) ? 0x3F : 0x3E); I(int(rng() % 5)); W(6, (rng() % 3) ? int(rng() & 0x1F) : 0xF8); I(1 + int(rng() % 5));   // (never right in the next cycle)
            for (int k = 0; k < 10; k++) { if (seed < 8 || (rng() & 3)) W(7, int(rng()) & 0x3F); else Rd(7); I(3 + int(rng() % 12)); }
        }
    } else if (scen == "offon") {
        // one line each: off at OFFH.., on again GAP cycles later, random tiles
        W(0, 0); W(1, 0); W(3, 0);
        for (int i = 0; i < 256; i++) { W(4, 0xFF); I(3); }
        W(6, 0x3F); I(3); W(6, 0); I(3); for (int i = 0; i < 32; i++) { W(7, i + 1); I(3); }   // (real code writes at most every 4th cycle)
        RunTo(241, 2); W(6, 0x2C); I(3); W(6, 0x00); I(3); W(0, 0); I(3); W(1, 0x1E);
        int off = getenv("OFFH") ? atoi(getenv("OFFH")) : 20 + int(rng() % 200), gap = getenv("GAP") ? atoi(getenv("GAP")) : int(rng() % 30);
        for (int ln = 1; ln < 30; ln++) { RunTo(ln, off + (ln % 3)); W(1, 0); if (gap) I(gap); W(1, 0x1E); }
        RunTo(34, 0); Rd(2);
    } else if (scen == "firston") {
        // the very first switch-on after power-up, in mid-picture (power-on contents of the pipeline)
        W(0, 0); Rd(2); W(6, 0x3F); W(6, 0); for (int i = 0; i < 32; i++) { W(7, i + 1); I(); }
        Rd(2); W(6, 0x20); W(6, 0x40); W(5, 0); W(5, 0); if (!(seed & 1)) { W(6, 0x20); W(6, 0x40); }
        RunTo(int(seed % 7) * 20 + 10, int(rng() % 250)); W(1, getenv("FM") ? atoi(getenv("FM")) : 0x1E);
        I(120 * 3); Rd(2);
    } else if (scen == "misal") {
        // AccuracyCoin "Misaligned OAM behavior": $2003 = off just before evaluation
        static const uint8_t lut2[] = {0xFF, 0xFF, 0,0xE3,0x10,0, 0,0xE3,0x20,0, 0,0xE3,0x30,0, 0,0xE3,0x40,0, 0,0xE3,0x50,0, 0,0xE3,0x60,0, 0,0xE3,0x70,0, 0,0xE3,0,0x80, 0};
        int off = getenv("MOFF") ? atoi(getenv("MOFF")) : 2;
        W(0, 0); W(1, 0); W(3, 0);
        for (int i = 0; i < 256; i++) { W(4, i < int(sizeof lut2) ? lut2[i] : 0xFF); I(); }
        RunTo(241, 2); W(1, 0x1E);
        RunTo(0, 20 + int(seed % 16) * 3);
        W(3, off);
        RunTo(2, 0); Rd(2);
    } else if (scen == "sprstale") {
        // AccuracyCoin "Stale sprite shift regs" 2: rendering off for a few dots
        int sx = getenv("SX") ? atoi(getenv("SX")) : 0xFE, sline = getenv("SL") ? atoi(getenv("SL")) : 6;
        if (getenv("SXD")) {
            for (int i = 0; i < 8; i++) { d.setMem(0xC50 + i, 0x80); d.setMem(0xC58 + i, 0); d.setMem(0xFE0 + i, 0xFF); d.setMem(0xFE8 + i, 0xFF); }
            for (int i = 0; i < 0x3C0; i++) d.setMem(0x2000 + i, 0xFE);
        }
        W(0, 0); W(1, 0); W(3, 0);
        for (int i = 0; i < 256; i++) { int v = 0xFF; if (i == 0) v = 5; else if (i == 1) v = 0xC5; else if (i == 2) v = 3; else if (i == 3) v = sx; W(4, v); I(); }
        RunTo(241, 2); W(6, 0x20); W(6, 0x00); W(5, getenv("SCX") ? atoi(getenv("SCX")) : 0); W(5, 0); W(0, getenv("SNT") ? atoi(getenv("SNT")) : 0); W(1, 0x1E);
        RunTo(sline, 12 + int(seed % 8) * 2); W(1, 0);
        RunTo(sline, 30 + int(seed % 8) * 2); W(1, 0x1E);
        RunTo(20, 0); Rd(2);
    } else if (scen == "sprstale2") {
        // AccuracyCoin "Stale sprite shift regs" 3: off from the end of line 4 to the end of line 14
        for (int i = 0; i < 8; i++) { d.setMem(0xC50 + i, 0x80); d.setMem(0xC58 + i, 0); d.setMem(0xFE0 + i, 0xFF); d.setMem(0xFE8 + i, 0xFF); }
        for (int i = 0; i < 0x3C0; i++) d.setMem(0x2000 + i, getenv("NTE") ? 0x24 : 0xFE);
        d.setMem(0x2000, 0xFE);
        W(0, 0); W(1, 0); W(3, 0);
        for (int i = 0; i < 256; i++) { int v = i == 0 ? 4 : i == 1 ? 0xC5 : i == 2 ? 3 : i == 3 ? (getenv("SPX") ? atoi(getenv("SPX")) : 0x30) : 0xFF; W(4, v); I(); }
        RunTo(241, 2); W(6, 0x20); W(6, 0x00); W(5, 0); W(5, 0); W(0, 0); W(1, 0x1E);
        RunTo(4, 330 + int(seed % 4) * 2); W(1, 0);
        RunTo(14, 328 + int((seed / 4) % 4) * 2); W(1, 0x1E);
        RunTo(30, 0); Rd(2);
    } else if (scen == "bgser") {
        // AccuracyCoin "BG Serial In": rendering off for ~18 dots on each line
        W(0, 0); W(1, 0); W(3, 0);
        for (int i = 0; i < 256; i++) { int v = i == 0 ? 0 : i == 1 ? 0xC0 : i == 2 ? 3 : i == 3 ? 0x92 : 0xFF; W(4, v); I(); }
        RunTo(241, 2); W(6, 0x2C); W(6, 0x00); W(0, 0); W(1, 0x1E);
        int off = 108 + int(seed % 8);
        for (int ln = 1; ln < 12; ln++) { RunTo(ln, off + (ln % 3)); W(1, 0); I(1); W(1, 0x1E); }
        RunTo(20, 0); Rd(2);
    } else if (scen == "replay") {
        // REPLAY=file: PPU accesses recorded from the fast core (core_probe --ppulog):
        //   "T v h" run to, "I n" idle cycles, "R reg", "W reg val stale"; CHR from REPLAY_CHR (iNES)
        if (const char* cf = getenv("REPLAY_CHR")) {
            FILE* fp = fopen(cf, "rb"); std::vector<uint8_t> rom(16 + 32768 + 8192);
            if (fp) { fread(rom.data(), 1, rom.size(), fp); fclose(fp); }
            for (int i = 0; i < 0x2000; i++) d.setMem(i, rom[16 + 32768 + i]);
            for (int i = 0x2000; i < 0x2800; i++) d.setMem(i, 0);
        }
        FILE* fp = fopen(getenv("REPLAY"), "r");
        char k; int a, b2, c2;
        while (fp && fscanf(fp, " %c", &k) == 1) {
            if (k == 'T') { fscanf(fp, "%d %d", &a, &b2); RunTo(a, b2); }
            else if (k == 'I') { fscanf(fp, "%d", &a); I(a); }
            else if (k == 'R') { fscanf(fp, "%d", &a); Rd(a); }
            else if (k == 'W') { fscanf(fp, "%d %x %x", &a, &b2, &c2); P.push_back({'x', a, b2, c2, 0}); }
        }
        if (fp) fclose(fp);
    } else if (scen == "frozenac") {
        // "Frozen OAM2 increment" 2 with AccuracyCoin's CHR and nametable
        { FILE* fp = fopen("roms/AccuracyCoin.nes", "rb"); std::vector<uint8_t> rom(16 + 32768 + 8192);
          if (fp) { fread(rom.data(), 1, rom.size(), fp); fclose(fp); }
          for (int i = 0; i < 0x2000; i++) d.setMem(i, rom[16 + 32768 + i]); }
        for (int i = 0x2000; i < 0x3000; i++) d.setMem(i, (i & 0x3FF) >= 0x3C0 ? 0 : 0x24);
        d.setMem(0x2F18, 0xCB); d.setMem(0x2B18, 0xCB);
        W(0, 0); W(1, 0); W(3, 0);
        for (int i = 0; i < 256; i++) { int v = i < 3 ? (i == 0 ? 0xC1 : i == 1 ? 0x24 : 0) : (i < 0xE4 ? 0xFF : 0xBF); W(4, v); I(); }
        RunTo(241, 2); W(6, 0x2C); W(6, 0x00); W(5, 0); W(5, 0); W(1, 0x1E);
        RunTo(194, getenv("FOFF") ? atoi(getenv("FOFF")) : 242); W(1, 0);
        RunTo(196, getenv("FON") ? atoi(getenv("FON")) : 240 + int(seed % 12) * 2); W(1, 0x1E);
        RunTo(198, 300); Rd(2);
    } else if (scen == "frozen") {
        // AccuracyCoin "Frozen OAM2 increment" 2
        W(0, 0); W(1, 0); W(3, 0);
        for (int i = 0; i < 256; i++) { int v = i < 3 ? (i == 0 ? 0xC1 : i == 1 ? 0x24 : 0) : (i < 0xE4 ? 0xFF : 0xBF); W(4, v); I(); }
        RunTo(241, 2); W(1, 0x1E);
        RunTo(194, 242); W(1, 0);
        RunTo(196, 240 + int(seed % 12) * 2); W(1, 0x1E);
        RunTo(199, 0); Rd(2);
    } else if (scen == "nmiend") {
        // $2000 NMI enable toggles around the end of vblank (and the start)
        W(0, 0); W(1, 0);
        RunTo(240, 330);
        for (int i = 0; i < 12; i++) { W(0, 0x80); I(int(seed % 3)); W(0, 0x00); }
        RunTo(260, 300);
        for (int i = 0; i < 30; i++) { W(0, 0x80); I(int(seed % 3)); W(0, 0x00); }
    } else if (scen == "frame") {
        // full rendered frame with sprites
        W(0, 0); W(1, 0);
        W(6, 0x3F); W(6, 0x00);
        for (int i = 0; i < 32; i++) { W(7, uint8_t(rng() & 0x3F)); I(); }
        W(3, 0);
        for (int i = 0; i < 64; i++) {
            int y = i < 24 ? int(rng() % 230) : (i < 40 ? int(20 + (rng() % 8)) : 0xF0 + int(rng() % 16));
            W(4, y); I(); W(4, int(rng() & 0xFF)); I(); W(4, int(rng() & 0xFF)); I(); W(4, int(rng() % 256)); I();
        }
        RunTo(241, 2);
        W(6, 0x20); W(6, 0x00);
        W(5, int(rng() & 0xFF)); W(5, int(rng() % 240));
        W(0, 0x80 | int(rng() & 0x3B));
        W(1, mask);
        for (int f = 0; f < frames; f++) { RunTo(240, 0); RunTo(241, 2); Rd(2); }
    } else if (scen == "chaos" || scen == "chaos2") {
        // random register traffic while rendering (chaos2: no $2001 changes)
        W(0, 0); W(1, 0);
        W(6, 0x3F); W(6, 0x00);
        for (int i = 0; i < 32; i++) { W(7, uint8_t(rng() & 0x3F)); I(); }
        W(3, 0);
        for (int i = 0; i < 256; i++) { W(4, (i & 3) == 0 ? int(rng() % 240) : int(rng() & 0xFF)); I(); }
        RunTo(241, 2);
        W(6, 0x20); W(6, 0x00); W(5, int(rng() & 0xFF)); W(5, int(rng() % 240));
        W(0, 0x80 | int(rng() & 0x3B)); W(1, mask);
        RunTo(261, 0);
        int nops = frames * 400;
        for (int k = 0; k < nops; k++) {
            int r = int(rng() % 100);
            int idle = int(rng() % 4 == 0 ? rng() % 400 : rng() % 8);
            I(idle);
            if (r < 12) Rd(2);
            else if (r < 22) Rd(4);
            else if (r < 32) P.push_back({'p', 7, 0, 0, 0});
            else if (r < 38) W(0, int(rng() & 0x7F) | 0x80 * int(rng() & 1));
            else if (r < 46) { if (scen == "chaos") { static const int m[] = {0x1E, 0x1E, 0x18, 0x0A, 0x14, 0x00, 0x08, 0x10, 0xFF, 0x3E}; W(1, m[rng() % 10]); } else Rd(2); }
            else if (r < 54) P.push_back({'o', 3, int(rng() & 0xFF), 0, 0});
            else if (r < 62) W(4, int(rng() & 0xFF));
            else if (r < 74) W(5, int(rng() & 0xFF));
            else if (r < 86) W(6, int(rng() & 0xFF));
            else P.push_back({'q', 7, int(rng() & 0xFF), 0, 0});
        }
    } else {
        printf("unknown scenario\n"); return 2;
    }
    bool ok = d.run(P);
    printf("%s: %s after %llu cycles (net V%d H%d)\n", scen.c_str(), ok ? "PASS" : "FAIL", (unsigned long long)d.cycles, d.net.V(), d.net.H());
    return ok ? 0 : 1;
}
#endif
