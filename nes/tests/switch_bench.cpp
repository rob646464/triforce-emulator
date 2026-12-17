// Speed benchmark for the switch-level NES: load a savestate, run CPU cycles,
// report time and board stateHash.
//   switch_bench <rom> <state> <cpuCycles> [--frames N]
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#endif
#include "../src/common/cart.h"
#include "../src/tlnes/board.h"

int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: switch_bench <rom> <state> <cpuCycles> [--frames N]\n"); return 2; }
    common::Cart cart; std::string err;
    if (!cart.load(argv[1], &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    tl::Board b;
    if (!b.init("data", &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    b.insert(&cart);
    if (!b.loadState(argv[2])) { fprintf(stderr, "cannot load state\n"); return 1; }
    uint64_t cyc = strtoull(argv[3], nullptr, 10);
    int frames = (argc > 5 && !strcmp(argv[4], "--frames")) ? atoi(argv[5]) : 0;
#ifdef _WIN32
    // optional: pin to a logical CPU (env SWB_CPU) for fair A/B runs on hybrid CPUs
    if (const char* c = getenv("SWB_CPU")) SetThreadAffinityMask(GetCurrentThread(), 1ull << atoi(c));
    ULONG64 cyc0 = 0; QueryThreadCycleTime(GetCurrentThread(), &cyc0);
#endif
    auto t0 = std::chrono::steady_clock::now();
    uint64_t h0 = b.masterHalfSteps();
    if (frames) for (int i = 0; i < frames; i++) b.runFrame();
    else b.runCpuCycles(cyc);
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    uint64_t hs = b.masterHalfSteps() - h0;
    double mcyc = 0;
#ifdef _WIN32
    ULONG64 cyc1 = 0; QueryThreadCycleTime(GetCurrentThread(), &cyc1); mcyc = double(cyc1 - cyc0) / 1e6;
#endif
    printf("skips cpu %llu ppu %llu  ", (unsigned long long)b.cpu.skipCount(), (unsigned long long)b.ppu.skipCount());
    printf("thread Mcycles %.0f (%.0f cyc/halfstep)  ", mcyc, mcyc * 1e6 / hs);
    printf("halfsteps %llu  time %.3fs  %.2f us/halfstep  %.1f s/frame(est, 714732 hs)  recalcs cpu %llu ppu %llu  hash %016llx\n",
           (unsigned long long)hs, s, s * 1e6 / hs, s / hs * 714732.0,
           (unsigned long long)b.cpu.recalcCount(), (unsigned long long)b.ppu.recalcCount(),
           (unsigned long long)b.stateHash());
    return 0;
}
