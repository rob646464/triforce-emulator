// Run one AccuracyCoin page on the transistor-level NES, starting from a
// savestate taken at the menu. Navigates with real controller presses.
//   tl_page <rom> <boot.state> <page> [--max-frames N] [--out prefix]
//   tl_page <rom> --make-boot <boot.state> <frames> [--align N]
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "../common/cart.h"
#include "../common/palette.h"
#include "../tlnes/board.h"

struct Test { int page; uint16_t addr; std::string name; };

static std::vector<Test> loadTests(const std::string& path) {
    std::vector<Test> t;
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream s(line);
        Test x; std::string a;
        if (!(s >> x.page >> a)) continue;
        x.addr = uint16_t(strtoul(a.c_str(), nullptr, 16));
        std::getline(s, x.name);
        if (!x.name.empty() && x.name[0] == ' ') x.name.erase(0, 1);
        t.push_back(x);
    }
    return t;
}

enum { BTN_A = 1, BTN_B = 2, BTN_SELECT = 4, BTN_START = 8, BTN_UP = 16, BTN_DOWN = 32, BTN_LEFT = 64, BTN_RIGHT = 128 };

int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: tl_page <rom> <boot.state> <page> [--max-frames N] [--out prefix]\n       tl_page <rom> --make-boot <boot.state> <frames>\n"); return 2; }
    std::string rom = argv[1], data = "data", out = "page";
    common::Cart cart; std::string err;
    if (!cart.load(rom, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    tl::Board b;
    if (!b.init(data, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    b.insert(&cart);
    auto now = [] { return std::chrono::steady_clock::now(); };
    auto t0 = now();

    if (!strcmp(argv[2], "--make-boot")) {
        int frames = atoi(argv[4]);
        int align = argc > 6 && !strcmp(argv[5], "--align") ? atoi(argv[6]) : 0;   // CPU/PPU alignment lottery
        b.powerOn(align);
        for (int f = 0; f < frames; f++) { b.runFrame(); printf("boot frame %d\n", f); fflush(stdout); }
        b.saveState(argv[3]);
        common::writePpm(std::string(argv[3]) + ".ppm", b.frame());
        return 0;
    }

    int page = atoi(argv[3]), maxFrames = 3000;
    for (int i = 4; i < argc; i++) {
        if (!strcmp(argv[i], "--max-frames")) maxFrames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--out")) out = argv[++i];
    }
    if (!b.loadState(argv[2])) { fprintf(stderr, "cannot load state %s\n", argv[2]); return 1; }
    FILE* trace = getenv("TL_TRACE") ? fopen((out + ".trace").c_str(), "w") : nullptr;
    if (trace) b.onCpuCycle = [&](const common::CpuCycleTrace& t) {
        if ((t.addr >= 0x2000 && t.addr < 0x4000) || (t.addr >= 0x4014 && t.addr <= 0x4017))
            fprintf(trace, "%llu f%llu %c %04X %02X\n", (unsigned long long)b.cpuCycles(), (unsigned long long)b.frames(), t.read ? 'R' : 'W', t.addr, t.data);
    };
    // TL_ACTRACE: same format as tests/ac_page AC_TRACE ($2001 writes, $2002
    // reads; PPU vpos/hpos counters sampled at the end of the CPU cycle = M2 fall).
    std::vector<sw::NodeId> hposN, vposN;
    for (int i = 0; i < 9; i++) { hposN.push_back(b.ppu.node("hpos" + std::to_string(i))); vposN.push_back(b.ppu.node("vpos" + std::to_string(i))); }
    if (!trace && getenv("TL_ACTRACE")) b.onCpuCycle = [&](const common::CpuCycleTrace& c) {
        if (c.addr >= 0x2000 && c.addr < 0x4000 && ((c.addr & 7) == 1 || ((c.addr & 7) == 2 && c.read))) {
            int h = 0, v = 0;
            for (int i = 0; i < 9; i++) { h |= b.ppu.isHigh(hposN[i]) << i; v |= b.ppu.isHigh(vposN[i]) << i; }
            printf("f%llu L%d H%d %c %04X %02X\n", (unsigned long long)b.frames(), v, h, c.read ? 'R' : 'W', c.addr, c.data);
            fflush(stdout);
        }
    };
    auto tests = loadTests(data + "/accuracycoin_tests.txt");
    std::vector<Test> mine;
    for (auto& t : tests) if (t.page == page) mine.push_back(t);

    // Closed-loop navigation: hold a button until the game's own RAM shows it
    // was seen, then release until its controller byte reads back 0. (The menu
    // disables NMI while redrawing, so fixed-length presses get lost.)
    const uint8_t* ram = b.ram();
    auto settleRelease = [&] {
        b.setPad(0, 0);
        for (int i = 0; i < 40 && ram[0x18] != 0; i++) b.runFrame();
        b.runFrame();
    };
    auto pressUntil = [&](uint8_t btn, auto cond) {
        b.setPad(0, btn);
        bool ok = false;
        for (int i = 0; i < 40 && !(ok = cond()); i++) b.runFrame();
        settleRelease();
        return ok;
    };
    const int nPages = 22;
    for (int guard = 0; guard < 40 && ram[0x14] != page; guard++) {
        uint8_t before = ram[0x14];
        int fwd = (page - before + nPages) % nPages;
        pressUntil(fwd <= nPages / 2 ? BTN_RIGHT : BTN_LEFT, [&] { return ram[0x14] != before; });
    }
    if (ram[0x14] != page) { fprintf(stderr, "navigation failed: menu page %d\n", ram[0x14]); return 1; }
    // let the redraw finish, then A on the page header runs every test on the page
    for (int i = 0; i < 3; i++) b.runFrame();
    pressUntil(BTN_A, [&] { return (ram[0x18] & 0x80) != 0; });
    printf("page %d: navigation done at %.0fs\n", page, std::chrono::duration<double>(now() - t0).count());
    fflush(stdout);

    int frames = 0, settle = -1;
    for (; frames < maxFrames; frames++) {
        b.runFrame();
        bool done = true;
        for (auto& t : mine) {
            // 0 = not started; x3 = "....", the ROM's marker for the test still running
            // (final values are 4n+1 = pass, 4n+2 = fail, $FF = skipped).
            uint8_t r = b.ram()[t.addr & 0x7FF];
            if (r == 0 || ((r & 3) == 3 && r != 0xFF)) done = false;
        }
        if (frames % 10 == 0) common::writePpm(out + "_progress.ppm", b.frame());
        if (frames % 10 == 0) {
            printf("page %d frame %d (%.0fs):", page, frames, std::chrono::duration<double>(now() - t0).count());
            for (auto& t : mine) printf(" %02X", b.ram()[t.addr & 0x7FF]);
            printf("\n"); fflush(stdout);
        }
        if (done && settle < 0) settle = 3;
        if (settle >= 0 && settle-- == 0) break;
    }
    common::writePpm(out + ".ppm", b.frame());
    if (trace) fclose(trace);
    int pass = 0, total = 0;
    for (auto& t : mine) {
        uint8_t r = b.ram()[t.addr & 0x7FF];
        bool draw = (t.addr >> 8) == 3;
        const char* verdict = draw ? "DRAW" : r == 0 ? "NOT RUN" : r == 0xFF ? "SKIPPED" : (r & 3) == 3 ? "RUNNING" : (r & 1) ? "PASS" : "FAIL";
        if (!draw) { total++; if ((r & 3) == 1) pass++; }
        printf("RESULT page %2d  %-32s %-7s $%02X", page, t.name.c_str(), verdict, r);
        if (!draw && r && !(r & 1) && r != 0xFF) printf(" (error code %X)", r >> 2);
        printf("\n");
    }
    printf("ZP:");
    for (int i = 0; i < 0x100; i++) printf("%s%02X", (i & 15) ? " " : "\n  ", b.ram()[i]);
    printf("\n");
    printf("SUMMARY page %d: %d/%d passed, %d frames, %.0fs\n", page, pass, total, frames,
           std::chrono::duration<double>(now() - t0).count());
    return 0;
}
