// Lockstep: fast 2A03 core (on the stub board) vs the Visual2A03 netlist
// (tests/net2a03.h), cycle by cycle on the external bus (address, data, R/W).
//
//   lockstep_2a03 random <seed> [cycles]     random memory image + random /IRQ,/NMI
//   lockstep_2a03 file <image.bin> [cycles]  64 KiB memory image
// Options: --irq-rate N (1/N chance per cycle to toggle /IRQ, 0 = never)
//          --nmi-rate N, --pad1 HEX, --pad2 HEX, --v (print trace)
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <random>

#include "fast_stub_util.h"
#include "net2a03.h"
#include "../src/fast/apu.h"

struct Cyc { uint16_t addr; uint8_t data; bool read; bool dmc = false; };
static bool dmcLoose = false;   // tolerate DMC fetch address differences (netlist DMC/OAM overlap artifact)
struct Regs { uint8_t a, x, y, s, p; };
struct ApuS { uint8_t len[4]; bool frameIrq, dmcIrq; uint16_t dmcBytes, dmcAddr; uint8_t dmcOut; };
static bool dmcLooseApu = false;
static int apuShowA = -1, apuShowB = -1;
static bool operator!=(const ApuS& a, const ApuS& b) {
    return memcmp(a.len, b.len, 4) || a.frameIrq != b.frameIrq || a.dmcIrq != b.dmcIrq || a.dmcBytes != b.dmcBytes ||
           (!dmcLooseApu && (a.dmcAddr != b.dmcAddr || a.dmcOut != b.dmcOut));
}
static void printApu(const char* who, const ApuS& a) {
    printf("%s len %02X %02X %02X %02X firq %d dirq %d dmcBytes %03X dmcAddr %04X dmcOut %02X\n", who, a.len[0], a.len[1], a.len[2], a.len[3], a.frameIrq, a.dmcIrq, a.dmcBytes, a.dmcAddr, a.dmcOut);
}

int main(int argc, char** argv) {
    if (argc < 3) { printf("usage\n"); return 2; }
    std::string mode = argv[1];
    uint64_t seed = strtoull(argv[2], nullptr, 0);
    int cycles = argc > 3 && argv[3][0] != '-' ? atoi(argv[3]) : 20000;
    int irqRate = 0, nmiRate = 0; bool verbose = false; uint8_t pad1 = 0, pad2 = 0;
    bool noJam = true, keepUnstable = false, quiet = false, checkApu = false;
    std::string nmiCode = "EAEA40", irqCode = "EAEA40", nmiSched, irqSched;
    std::vector<std::pair<uint16_t, uint8_t>> pokes;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--irq-rate")) irqRate = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--nmi-rate")) nmiRate = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--pad1")) pad1 = uint8_t(strtoul(argv[++i], nullptr, 16));
        else if (!strcmp(argv[i], "--pad2")) pad2 = uint8_t(strtoul(argv[++i], nullptr, 16));
        else if (!strcmp(argv[i], "--v")) verbose = true;
        else if (!strcmp(argv[i], "--jam")) noJam = false;
        else if (!strcmp(argv[i], "--unstable")) keepUnstable = true;
        else if (!strcmp(argv[i], "--nmi-code")) nmiCode = argv[++i];
        else if (!strcmp(argv[i], "--irq-code")) irqCode = argv[++i];
        else if (!strcmp(argv[i], "--nmi-sched")) nmiSched = argv[++i];
        else if (!strcmp(argv[i], "--irq-sched")) irqSched = argv[++i];
        else if (!strcmp(argv[i], "--poke")) { unsigned a, v; sscanf(argv[++i], "%x=%x", &a, &v); pokes.push_back({uint16_t(a), uint8_t(v)}); }
        else if (!strcmp(argv[i], "--quiet")) quiet = true;
        else if (!strcmp(argv[i], "--apu")) checkApu = true;
        else if (!strcmp(argv[i], "--dmc-loose")) dmcLoose = true;
        else if (!strcmp(argv[i], "--apu-show") && i + 1 < argc) { sscanf(argv[++i], "%d-%d", &apuShowA, &apuShowB); checkApu = true; }
    }
    static uint8_t image[65536];
    std::mt19937_64 rng(seed);
    if (mode == "random") {
        for (auto& b : image) b = uint8_t(rng());
        if (noJam)
            for (auto& b : image) if ((b & 0x0F) == 0x02 && b != 0x82 && b != 0xA2 && b != 0xC2 && b != 0xE2) b = 0xEA;
        // Opcodes whose result depends on internal bus conflicts the switch-level
        // model does not reproduce like silicon (ANC/ALR/ARR/ANE/LXA/SBX, SH*, LAS):
        // replaced unless --unstable.
        if (!keepUnstable)
            for (auto& b : image)
                for (uint8_t u : {0x0B, 0x2B, 0x4B, 0x6B, 0x8B, 0xAB, 0xCB, 0x93, 0x9B, 0x9C, 0x9E, 0x9F, 0xBB})
                    if (b == u) b = 0xEA;
        // prologue at $FFE0: set S, A, X, Y, P from random values, jump to a random address
        const uint8_t pro[] = {0xA2, uint8_t(rng()), 0x9A, 0xA9, uint8_t(rng()), 0x48, 0x28, 0xA9, uint8_t(rng()),
                               0xA2, uint8_t(rng()), 0xA0, uint8_t(rng()), 0x4C, uint8_t(rng()), uint8_t(rng())};
        memcpy(image + 0xFFE0, pro, sizeof pro);
        image[0xFFFC] = 0xE0; image[0xFFFD] = 0xFF;
    } else if (mode == "apu") {
        // Structured random program hammering the APU, DMA and controller ports.
        for (auto& b : image) b = uint8_t(rng());
        for (int i = 0; i < 0x800; i++) image[i] = uint8_t(rng());
        std::vector<uint8_t> code;
        auto e = [&](std::initializer_list<int> bs) { for (int b : bs) code.push_back(uint8_t(b)); };
        auto r = [&](int n) { return int(rng() % n); };
        // init: S, I set, A/X/Y
        e({0x78, 0xA2, 0xFF, 0x9A, 0xA2, 0x00, 0xA0, 0x00});
        const int regs[] = {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x0A,0x0B,0x0C,0x0E,0x0F,0x10,0x11,0x12,0x13,0x15,0x15,0x15,0x17,0x17,0x16,0x10,0x13,0x12,0x03,0x15};
        while (code.size() < 0x3F00) {
            int k = r(100);
            if (k < 25) {                    // register write
                int reg = regs[r(sizeof regs / sizeof *regs)];
                int v = r(256);
                if (reg == 0x10) v &= 0xCF | (r(4) ? 0 : 0x30);
                if (reg == 0x13 && r(2)) v &= 0x03;
                if (reg == 0x17) v &= 0xC0;
                if (reg == 0x16) v &= 0x07;
                // The netlist also clears the frame IRQ on $4017 writes without
                // bit 6 (same /r4015 decode bug as $4017 reads; blargg
                // apu_test 3-irq_flag shows hardware does not): read $4015 first.
                if (reg == 0x17 && !(v & 0x40)) e({0xAD, 0x15, 0x40});
                e({0xA9, v, 0x8D, reg, 0x40});
            } else if (k < 37) {             // $4015 read, store
                e({0xAD, 0x15, 0x40, 0x8D, r(256), 0x03});
            } else if (k < 42) {             // controller reads
                int reg = 0x16;   // NOT $4017: the netlist decodes /r4015 on $4017 reads too (netlist bug)
                e({0xAD, reg, 0x40, 0x8D, r(256), 0x04});
                if (r(3) == 0) e({0xAD, reg, 0x40, 0xAD, reg, 0x40, 0x8D, r(256), 0x04});
            } else if (k < 55) {             // short delay loop
                e({0xA0, 1 + r(255), 0x88, 0xD0, 0xFD});
            } else if (k < 58) {             // long delay
                e({0xA2, 1 + r(40), 0xA0, 0x00, 0x88, 0xD0, 0xFD, 0xCA, 0xD0, 0xF8});
            } else if (k < 60) {             // OAM DMA
                int pg = r(8) == 0 ? 0x40 : r(256);
                // Without --dmc-loose, DMC off first: the netlist corrupts the
                // DMC address register (A14 drops) when a DMC get follows an
                // OAM put to $2004 (switch-level artifact).
                if (!dmcLoose) e({0xA9, 0x00, 0x8D, 0x15, 0x40, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA});
                e({0xA9, pg, 0x8D, 0x14, 0x40});
            } else if (k < 65) {             // RMW on APU/ctrl regs
                const int ops[] = {0x1E, 0x1F, 0xFE, 0x3E, 0x5E, 0xDE, 0x7E};
                int reg = r(2) ? 0x15 : 0x16;
                e({0xA2, 0x00, ops[r(7)], reg, 0x40});
            } else if (k < 68) {
                e({r(2) ? 0x58 : 0x78});
            } else if (k < 74) {             // indexed reads crossing into $40xx
                { int x = r(256), lo = r(256), hi = 0x3F + r(2); if ((((hi << 8) + lo + x) & 0xFFFF) == 0x4017 || (((hi << 8) + ((lo + x) & 0xFF)) == 0x4017)) x ^= 1; e({0xA2, x, 0xBD, lo, hi, 0x8D, r(256), 0x05}); }
            } else if (k < 80) {             // writes to RAM / ALU
                e({0xA9, r(256), 0x6D, r(256), 0x05, 0x8D, r(256), 0x05});
            } else if (k < 85) {             // poll $4015 until a bit changes (bounded)
                e({0xA2, r(256), 0xAD, 0x15, 0x40, 0x29, 1 << r(8), 0xD0, 0x03, 0xCA, 0xD0, 0xF6});
            } else if (k < 90) {             // reads of open bus regs / $4000-$401F mirrors
                { int a = r(0x20); if ((a & 0x1F) == 0x17) a = 0x18; e({0xAD, a, 0x40, 0x8D, r(256), 0x06}); }
            } else if (k < 95) {             // sta abs,x to apu regs
                { int x = r(0x18); if (x == 0x14) x = 0x13; if (x == 0x17) x = 0x16; e({0xA2, x, 0xA9, r(256) & 0x3F, 0x9D, 0x00, 0x40}); }
            } else {
                e({0xEA, 0xEA});
            }
        }
        e({0x4C, 0x00, 0x80});
        memcpy(image + 0x8000, code.data(), code.size());
        // handlers
        const uint8_t irqH[] = {0x48, 0xAD, 0x15, 0x40, 0x8D, 0x00, 0x07, 0xA9, 0x40, 0x8D, 0x17, 0x40, 0xA9, 0x00, 0x8D, 0x10, 0x40, 0x68, 0x40};
        memcpy(image + 0xC100, irqH, sizeof irqH);
        image[0xC000] = 0x40;
        image[0xFFFA] = 0x00; image[0xFFFB] = 0xC0; image[0xFFFC] = 0x00; image[0xFFFD] = 0x80; image[0xFFFE] = 0x00; image[0xFFFF] = 0xC1;
    } else if (mode == "prog") {
        // NOP field; program (hex) at $8000; NMI handler $9000, IRQ handler $A000
        // (handlers: hex from --nmi-code/--irq-code, default NOP NOP RTI)
        memset(image, 0xEA, sizeof image);
        auto put = [&](uint16_t at, const std::string& hex) {
            for (size_t i = 0; i + 1 < hex.size(); i += 2) image[at + i / 2] = uint8_t(strtoul(hex.substr(i, 2).c_str(), nullptr, 16));
        };
        // prologue (19 cycles from the first fetch at cycle 2): S=FD A=X=Y=0 P=06
        put(0x8000, std::string("A2FD9AA9044828A900A200A000") + argv[2]);
        put(0x9000, nmiCode); put(0xA000, irqCode);
        image[0xFFFA] = 0x00; image[0xFFFB] = 0x90; image[0xFFFC] = 0x00; image[0xFFFD] = 0x80; image[0xFFFE] = 0x00; image[0xFFFF] = 0xA0;
        for (auto& [a, v] : pokes) image[a] = v;
        seed = 0;
    } else {
        std::vector<uint8_t> f; if (!loadFile(argv[2], f)) { printf("no file\n"); return 1; }
        memcpy(image, f.data(), std::min<size_t>(f.size(), 65536));
    }
    // interrupt schedules (index = cycle number counted from the $FFFC read)
    std::vector<uint8_t> irqS(cycles + 64, 0), nmiS(cycles + 64, 0);
    {
        bool il = false, nl = false;
        std::mt19937_64 r2(seed ^ 0x9E3779B97F4A7C15ull);
        for (int i = 0; i < cycles + 64; i++) {
            if (irqRate && r2() % irqRate == 0) il = !il;
            if (nmiRate && r2() % nmiRate == 0) nl = !nl;
            irqS[i] = il && i > 40; nmiS[i] = nl && i > 40;   // not during the prologue
        }
        // explicit schedules: "a-b,c-d,e-" (cycle ranges with the line asserted)
        auto apply = [&](const std::string& sc, std::vector<uint8_t>& v) {
            if (sc.empty()) return;
            std::fill(v.begin(), v.end(), 0);
            size_t pos = 0;
            while (pos < sc.size()) {
                size_t e = sc.find(',', pos); if (e == std::string::npos) e = sc.size();
                std::string r = sc.substr(pos, e - pos);
                size_t d = r.find('-');
                int a = atoi(r.c_str()), b = (d == std::string::npos) ? a : (d + 1 < r.size() ? atoi(r.c_str() + d + 1) : (int)v.size() - 1);
                for (int i = a; i <= b && i < (int)v.size(); i++) v[i] = 1;
                pos = e + 1;
            }
        };
        apply(nmiSched, nmiS); apply(irqSched, irqS);
    }

    // ---- netlist
    static Net2A03 net;
    if (!net.init()) return 1;
    memcpy(net.mem, image, sizeof image);
    // RAM is 2 KiB mirrored on both sides
    net.pads[0] = pad1; net.pads[1] = pad2;
    net.powerOn();
    net.setReset(false);
    std::vector<Cyc> nt;
    int fffc = -1;
    for (int i = 0; i < 40 && fffc < 0; i++) { NetCycle c = net.step(); if (c.addr == 0xFFFC && c.read) { fffc = 0; nt.push_back({c.addr, c.data, c.read}); } }
    if (fffc < 0) { printf("no reset vector fetch\n"); return 1; }
    std::map<int, Regs> netRegs, fastRegs;
    std::vector<ApuS> na, fa;
    na.push_back({});   // cycle 0 ($FFFC) not compared   // state at instruction start, keyed by fetch cycle
    int lastSync = -1;
    while ((int)nt.size() < cycles) {
        size_t i = nt.size();
        net.irqLow = irqS[i]; net.nmiLow = nmiS[i];
        NetCycle c = net.step();
        nt.push_back({c.addr, c.data, c.read});
        {
            ApuS a{};
            const char* lens[4] = {"sq0_len", "sq1_len", "tri_len", "noi_len"};
            const char* ons[4] = {"sq0_on", "sq1_on", "tri_on", "noi_on"};
            // Length counters only while enabled: a length write to a disabled
            // channel sets *_on for the write cycle only (netlist transient).
            const char* ens[4] = {"sq0_en", "sq1_en", "tri_en", "noi_en"};
            for (int k = 0; k < 4; k++) a.len[k] = net.node(ons[k]) && net.node(ens[k]) ? uint8_t(net.bits(lens[k], 8) + 1) : 0;
            a.frameIrq = net.node("frame_irq"); a.dmcIrq = net.node("pcm_irq");
            a.dmcBytes = net.node("pcm_en") ? uint16_t(net.bits("pcm_lc", 12) + 1) : 0;
            a.dmcAddr = uint16_t(net.bits("pcm_a", 15) | 0x8000);
            a.dmcOut = uint8_t(net.bits("pcm_out", 7));
            na.push_back(a);
        }
        if (c.sync && i > 22 && i > 4)
            netRegs[(int)i] = {uint8_t(net.bits("a", 8)), uint8_t(net.bits("x", 8)), uint8_t(net.bits("y", 8)), uint8_t(net.bits("s", 8)), uint8_t(net.pReg() & 0xCF)};
        if (c.sync) lastSync = int(i);
    }

    // ---- fast core
    memcpy(stub::mem, image, sizeof image);
    std::vector<Cyc> ft;
    int64_t base = -1;
    auto nes = makeStubNes();
    stub::irq = [&](uint64_t c) { int64_t i = int64_t(c) - base; return base >= 0 && i >= 0 && i < (int64_t)irqS.size() && irqS[i]; };
    stub::nmi = [&](uint64_t c) { int64_t i = int64_t(c) - base; return base >= 0 && i >= 0 && i < (int64_t)nmiS.size() && nmiS[i]; };
    nes->onCpuCycle = [&](const common::CpuCycleTrace& t) {
        if (base < 0 && t.addr == 0xFFFC && t.read) base = int64_t(nes->cpuCycles()) - 1;
        if (base >= 0) {
            auto d = nes->cpu().apu().debug();
            ft.push_back({t.addr, t.data, t.read, t.read && t.addr >= 0x8000 && t.addr == d.dmcAddr});
            ApuS a{};
            for (int k = 0; k < 4; k++) a.len[k] = d.len[k];
            a.frameIrq = d.frameIrq; a.dmcIrq = d.dmcIrq; a.dmcBytes = d.dmcBytes; a.dmcAddr = d.dmcAddr; a.dmcOut = d.dmcOut;
            if (d.dmcLoadPending && !na.empty() && na.size() > fa.size()) a.dmcBytes = na[fa.size()].dmcBytes;   // counter not loaded yet
            fa.push_back(a);
        }
    };
    // pads
    struct Pad : fast::InputDevice {
        uint8_t buttons = 0, shift = 0; bool strobe = false;
        void setStrobe(bool h) override { strobe = h; if (h) shift = buttons; }
        void clock() override { shift = uint8_t((shift >> 1) | 0x80); if (strobe) shift = buttons; }
        uint8_t read() override { return strobe ? (buttons & 1) : (shift & 1); }
    };
    {
        auto p1 = std::make_unique<Pad>(); p1->buttons = pad1; nes->setInput(0, std::move(p1));
        auto p2 = std::make_unique<Pad>(); p2->buttons = pad2; nes->setInput(1, std::move(p2));
    }
    nes->powerOn();
    memcpy(nes->ram(), image, 0x800);
    while ((int)ft.size() < cycles) {
        auto& c = nes->cpu();
        fastRegs[(int)ft.size()] = {c.a(), c.x(), c.y(), c.s(), uint8_t(c.p() & 0xCF)};
        c.runInstruction();
    }
    // register check at instruction boundaries known to both
    int regBad = -1;
    for (auto& [cy, r] : netRegs) {
        auto it = fastRegs.find(cy);
        if (it == fastRegs.end()) continue;
        const Regs& f = it->second;
        if (r.a != f.a || r.x != f.x || r.y != f.y || r.s != f.s || r.p != f.p) {
            printf("REG MISMATCH seed %llu at instruction fetched on cycle %d (%04X op %02X): net A%02X X%02X Y%02X S%02X P%02X fast A%02X X%02X Y%02X S%02X P%02X\n",
                   (unsigned long long)seed, cy, nt[cy].addr, nt[cy].data, r.a, r.x, r.y, r.s, r.p, f.a, f.x, f.y, f.s, f.p);
            regBad = cy;
            break;
        }
    }

    bool apuBad = false;
    dmcLooseApu = dmcLoose;
    for (int j = std::max(1, apuShowA); apuShowA >= 0 && j <= apuShowB && j < cycles; j++) {
        printf("  %6d %c %04X ", j, nt[j].read ? 'R' : 'W', nt[j].addr); printApu("net ", na[j]);
        printf("  %6d        ", j); printApu("fast", fa[j]);
    }
    if (checkApu) {
        for (int i = 1; i < cycles; i++) {
            // Deliberate deviation: the fast core updates the DMC bytes
            // counter / IRQ right after the get (hardware, AccuracyCoin); the
            // netlist 2 cycles later. Accept the netlist value 2 cycles on.
            ApuS lag = fa[i];
            if (i + 2 < (int)na.size()) { lag.dmcBytes = na[i + 2].dmcBytes; lag.dmcIrq = na[i + 2].dmcIrq; }
            bool dmcEarly = !(fa[i] != lag) && fa[i].dmcBytes == lag.dmcBytes && fa[i].dmcIrq == lag.dmcIrq;
            if (na[i] != fa[i] && !dmcEarly) {
                printf("APU MISMATCH seed %llu at cycle %d (bus %c %04X %02X)\n", (unsigned long long)seed, i, nt[i].read ? 'R' : 'W', nt[i].addr, nt[i].data);
                for (int j = std::max(1, i - 3); j <= i; j++) { printf("  %6d ", j); printApu("net ", na[j]); printf("  %6d ", j); printApu("fast", fa[j]); }
                apuBad = true;
                break;
            }
        }
    }
    for (int i = 0; i < cycles; i++) {
        Cyc a = nt[i]; const Cyc& b = ft[i];
        if (dmcLoose && b.dmc && a.read && a.addr >= 0x8000) a = b;
        if (verbose) printf("%6d net %c %04X %02X  fast %c %04X %02X%s\n", i, a.read ? 'R' : 'W', a.addr, a.data, b.read ? 'R' : 'W', b.addr, b.data,
                            (a.addr != b.addr || a.read != b.read || a.data != b.data) ? "  <<<" : "");
        if (a.addr != b.addr || a.read != b.read || a.data != b.data) {
            if (!verbose) {
                printf("MISMATCH seed %llu at cycle %d\n", (unsigned long long)seed, i);
                for (int j = std::max(0, i - 40); j <= std::min(cycles - 1, i + 4); j++)
                    printf("%6d net %c %04X %02X  fast %c %04X %02X  irq%d nmi%d%s\n", j, nt[j].read ? 'R' : 'W', nt[j].addr, nt[j].data,
                           ft[j].read ? 'R' : 'W', ft[j].addr, ft[j].data, irqS[j], nmiS[j],
                           (nt[j].addr != ft[j].addr || nt[j].read != ft[j].read || nt[j].data != ft[j].data) ? "  <<<" : "");
            }
            if (!verbose) return 1;
        }
    }
    if (regBad >= 0) {
        // show the instructions before the divergence
        int shown = 0;
        for (auto it = netRegs.find(regBad); it != netRegs.begin() && shown < 6; shown++) --it, printf("  prev insn @cycle %d: %04X op %02X\n", it->first, nt[it->first].addr, nt[it->first].data);
        return 1;
    }
    if (apuBad) return 1;
    if (!quiet) printf("OK seed %llu: %d cycles match\n", (unsigned long long)seed, cycles);
    return 0;
}
