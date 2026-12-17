// Shared setup for 2C02 probes: a snapshot taken on the pre-render line of the
// first frame (reset flag already cleared), cached on disk.
#pragma once
#include "ppu_net.h"
#include <chrono>
inline bool netReady(NetPpu& p, const char* snap = "build/ppu_prerender.snap") {
    if (!p.init()) return false;
    p.loadTables();
    p.powerOn();
    if (p.loadFile(snap)) return true;
    auto t0 = std::chrono::steady_clock::now();
    // run until scanline 261, dot 8 (CPU-cycle aligned: stop on a cycle boundary)
    while (!(p.V() == 261 && p.H() >= 8)) p.idle();
    fprintf(stderr, "reached prerender in %.1fs (half=%llu H=%d)\n",
            std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), (unsigned long long)p.half, p.H());
    p.saveFile(snap);
    return true;
}
// Run idle CPU cycles until (V,H) is reached or passed.
inline void runTo(NetPpu& p, int v, int h) {
    while (!(p.V() == v && p.H() >= h)) p.idle();
}
// Advance by single master clocks until (V,H) exactly reached at phase 0 (just after hpos changed).
inline void tickTo(NetPpu& p, int v, int h) {
    while (!(p.V() == v && p.H() == h)) p.tick();
}
