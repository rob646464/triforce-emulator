// Headless runner for the transistor-level NES.
//   tl_run <rom> [frames] [--align N] [--shot-every N] [--press frame:buttons ...]
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

#include "../common/cart.h"
#include "../common/palette.h"
#include "../tlnes/board.h"

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: tl_run <rom> [frames] [--align N] [--shot-every N] [--press F:BTN] [--data dir] [--out prefix]\n"); return 2; }
    std::string rom = argv[1], data = "data", out = "tl";
    int frames = 3, align = 0, shotEvery = 1;
    std::map<int, uint8_t> presses;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--align")) align = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shot-every")) shotEvery = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--data")) data = argv[++i];
        else if (!strcmp(argv[i], "--out")) out = argv[++i];
        else if (!strcmp(argv[i], "--press")) { int f; unsigned b; sscanf(argv[++i], "%d:%x", &f, &b); presses[f] = uint8_t(b); }
        else frames = atoi(argv[i]);
    }
    common::Cart cart; std::string err;
    if (!cart.load(rom, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    tl::Board b;
    if (!b.init(data, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    b.insert(&cart);
    auto t0 = std::chrono::steady_clock::now();
    b.powerOn(align);
    uint8_t pad = 0;
    for (int f = 0; f < frames; f++) {
        if (presses.count(f)) pad = presses[f];
        b.setPad(0, pad);
        auto ts = std::chrono::steady_clock::now();
        b.runFrame();
        double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - ts).count();
        printf("frame %d: %.2fs, cpu cycles %llu, recalcs cpu=%llu ppu=%llu\n", f, s, (unsigned long long)b.cpuCycles(),
               (unsigned long long)b.cpu.recalcCount(), (unsigned long long)b.ppu.recalcCount());
        fflush(stdout);
        if (shotEvery > 0 && (f + 1) % shotEvery == 0) common::writePpm(out + "_" + std::to_string(f) + ".ppm", b.frame());
    }
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("total %.1fs\n$0400:", s);
    for (int i = 0; i < 0x40; i++) printf(" %02X", b.ram()[0x400 + i]);
    printf("\n");
    return 0;
}
