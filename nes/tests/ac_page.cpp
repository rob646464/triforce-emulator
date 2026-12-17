// Fast-core twin of src/tools/tl_page (core agent): run ONE AccuracyCoin page
// from the menu with the same closed-loop navigation, so results can be
// compared with the transistor-level runs in results/tl_run*/pageN.log.
//   ac_page <rom> <page> [--align N] [--netlist] [--boot FRAMES] [--max-frames N]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "../src/fast/input.h"
#include "../src/fast/nes.h"
#include "../src/fast/ppu2c02.h"

struct Test { int page; uint16_t addr; std::string name; };


static void dumpFrozen(fast::Nes& nes) {
    auto& p = nes.ppu(); auto d = p.debug();
    printf("DUMP v=%04X t=%04X x=%d w=%d oamAddr=%02X oam2=%02X bus=%02X ctrl=%02X mask=%02X spr0=%d ovf=%d io=%02X\nOAM:", d.v, d.t, d.x, d.w, d.oamAddr, d.oam2Addr, d.oamBus, d.ctrl, d.mask, d.spr0, d.ovf, d.ioLatch);
    for (int i = 0; i < 288; i++) printf("%s%02X", i % 32 ? " " : "\n ", p.oam(i));
    printf("\nPAL:"); for (int i = 0; i < 32; i++) printf(" %02X", p.palette(i)); printf("\n");
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: ac_page <rom> <page> [--align N] [--netlist] [--boot F]\n"); return 2; }
    std::string rom = argv[1];
    int page = atoi(argv[2]), align = 0, boot = 120, maxFrames = 3000;
    bool netlist = false;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--align")) align = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--netlist")) netlist = true;
        else if (!strcmp(argv[i], "--boot")) boot = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--max-frames")) maxFrames = atoi(argv[++i]);
    }
    std::vector<Test> mine;
    {
        std::ifstream f("data/accuracycoin_tests.txt");
        std::string line;
        while (std::getline(f, line)) {
            std::istringstream s(line); Test x; std::string a;
            if (!(s >> x.page >> a)) continue;
            x.addr = uint16_t(strtoul(a.c_str(), nullptr, 16));
            std::getline(s, x.name);
            if (!x.name.empty() && x.name[0] == ' ') x.name.erase(0, 1);
            if (x.page == page) mine.push_back(x);
        }
    }
    fast::Nes nes;
    std::string err;
    if (!nes.load(rom, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    auto padOwner = std::make_unique<fast::StandardPad>();
    fast::StandardPad* pad = padOwner.get();
    nes.setInput(0, std::move(padOwner));
    if (netlist) nes.setPowerOnState(fast::Nes::PowerOnState::Netlist);
    nes.powerOn(align);
    for (int i = 0; i < boot; i++) nes.runFrame();
    const uint8_t* ram = nes.ram();
    auto settleRelease = [&] {
        pad->setButtons(0);
        for (int i = 0; i < 40 && ram[0x18] != 0; i++) nes.runFrame();
        nes.runFrame();
    };
    auto pressUntil = [&](uint8_t btn, auto cond) {
        pad->setButtons(btn);
        bool ok = false;
        for (int i = 0; i < 40 && !(ok = cond()); i++) nes.runFrame();
        settleRelease();
        return ok;
    };
    const int nPages = 22;
    for (int guard = 0; guard < 40 && ram[0x14] != page; guard++) {
        uint8_t before = ram[0x14];
        int fwd = (page - before + nPages) % nPages;
        pressUntil(fwd <= nPages / 2 ? 0x80 : 0x40, [&] { return ram[0x14] != before; });
    }
    if (ram[0x14] != page) { fprintf(stderr, "navigation failed: menu page %d\n", ram[0x14]); return 1; }
    for (int i = 0; i < 3; i++) nes.runFrame();
    pressUntil(0x01, [&] { return (ram[0x18] & 0x80) != 0; });
    // --trace-writes: print PPU register writes / $2002 reads with the PPU position
    if (getenv("AC_TRACE")) nes.onCpuCycle = [&](const common::CpuCycleTrace& c) {
        if (c.addr >= 0x2000 && c.addr < 0x4000 && ((c.addr & 7) == 1 || ((c.addr & 7) == 2 && c.read)))
            printf("f%llu L%d H%d %c %04X %02X\n", (unsigned long long)nes.frames(), nes.ppuScanline(), nes.ppuDot(), c.read ? 'R' : 'W', c.addr, c.data);
        if (!c.read && (c.addr & 7) == 1 && c.data == 0 && nes.ppuScanline() == 194) dumpFrozen(nes);
    };
    int frames = 0, settle = -1;
    for (; frames < maxFrames; frames++) {
        nes.runFrame();
        bool done = true;
        // x3 is the ROM's marker for a test still running, not a result
        for (auto& t : mine) { uint8_t r = ram[t.addr & 0x7FF]; if (r == 0 || ((r & 3) == 3 && r != 0xFF)) done = false; }
        if (done && settle < 0) settle = 3;
        if (settle >= 0 && settle-- == 0) break;
    }
    int pass = 0, total = 0;
    for (auto& t : mine) {
        uint8_t r = ram[t.addr & 0x7FF];
        bool draw = (t.addr >> 8) == 3;
        const char* verdict = draw ? "DRAW" : r == 0 ? "NOT RUN" : r == 0xFF ? "SKIPPED" : (r & 3) == 3 ? "RUNNING" : (r & 1) ? "PASS" : "FAIL";
        if (!draw) { total++; if ((r & 3) == 1) pass++; }
        printf("RESULT page %2d  %-32s %-7s $%02X\n", page, t.name.c_str(), verdict, r);
    }
    printf("SUMMARY page %d: %d/%d passed, %d frames\n", page, pass, total, frames);
    return 0;
}
