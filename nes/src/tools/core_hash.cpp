// Equivalence fingerprint of the fast core, for checking speed work: every
// optimization must leave all of these unchanged.
//   core_hash <rom> [frames] [--align N] [--seed N] [--fc] [--bios FILE] [--quiet-bus]
//   core_hash --list FILE [...]        one ROM path per line; prints one line per ROM
//   core_hash --bench <rom> [frames]   speed only
//   core_hash --profile <rom> [frames] sampled hot spots (addresses for llvm-symbolizer)
// Hashes: every CPU bus cycle (address, data, direction, PPU position and
// register state, NMI/IRQ lines), each frame's picture, audio samples, RAM,
// VRAM, OAM and palette. Controller 1 is driven by a seeded random sequence.
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "../fast/cpu2a03.h"
#include "../fast/input.h"
#include "../fast/nes.h"
#include "../fast/ppu2c02.h"

static inline void mix(uint64_t& h, uint64_t v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }

struct Opt { int frames = 300, align = 0; unsigned seed = 1; bool fc = false, noHook = false, sync = false; std::vector<uint8_t> bios; };

static std::string run(const std::string& rom, const Opt& o) {
    auto nes = std::make_unique<fast::Nes>();
    nes->setFdsBios(o.bios);
    std::string err;
    if (!nes->load(rom, &err)) return "load-error";
    auto pd = std::make_unique<fast::StandardPad>(); auto* pad = pd.get();
    nes->setInput(0, std::move(pd));
    nes->setConsole(o.fc ? fast::Nes::Console::Famicom : fast::Nes::consoleForFile(rom, false));
    uint64_t hb = 1, hf = 1, ha = 1, hs = 1;
    nes->lazyPpu = !o.sync;
    nes->powerOn(o.align);
    if (!o.noHook) nes->onCpuCycle = [&](const common::CpuCycleTrace& t) {
        mix(hb, uint64_t(t.addr) | uint64_t(t.data) << 16 | uint64_t(t.read) << 24 | uint64_t(nes->irqLine()) << 25 | (nes->ppu().nmiHistory() & 0xFFFF) << 32);
        auto d = nes->ppu().debug();
        mix(hb, uint64_t(d.v) | uint64_t(d.t) << 16 | uint64_t(d.oamAddr) << 32 | uint64_t(d.oam2Addr) << 40 | uint64_t(d.oamBus) << 48 | uint64_t(d.ioLatch) << 56);
        mix(hb, uint64_t(d.bgLo) | uint64_t(d.bgHi) << 16 | uint64_t(d.palPtr) << 32 | uint64_t(d.readBuf) << 40 | uint64_t(d.phase) << 48 | uint64_t(d.vbl | d.spr0 << 1 | d.ovf << 2 | d.w << 3) << 52);
        mix(hb, d.ticks ^ uint64_t(nes->ppuDot()) << 48 ^ uint64_t(nes->ppuScanline()) << 36);
    };
    uint32_t r = o.seed * 2654435761u + 1; uint8_t btn = 0;
    for (int f = 0; f < o.frames; f++) {
        if (f % 7 == 0) { r ^= r << 13; r ^= r >> 17; r ^= r << 5; btn = uint8_t(r & r >> 8); if (f % 98 < 7) btn |= 8; pad->setButtons(btn); }
        if (f == o.frames * 2 / 3) nes->reset();
        // a jammed CPU still runs cycles, so frames always end
        nes->runFrame();
        const uint16_t* fb = nes->frame();
        for (int i = 0; i < 256 * 240; i += 4) { uint64_t v; memcpy(&v, fb + i, 8); mix(hf, v); }
        for (float a : nes->audioBuffer()) { uint32_t u; memcpy(&u, &a, 4); mix(ha, u); }
        nes->audioBuffer().clear();
        { auto d = nes->ppu().debug(); mix(hs, uint64_t(d.v) | uint64_t(d.t) << 16 | uint64_t(d.oamAddr) << 32 | uint64_t(nes->ppuDot()) << 40 | uint64_t(nes->ppuScanline()) << 52); mix(hs, nes->cpuCycles() ^ uint64_t(nes->cpu().pc()) << 40 ^ d.ticks << 20); }
    }
    for (int i = 0; i < 2048; i++) mix(hs, nes->ram()[i]);
    for (int i = 0; i < 4096; i++) mix(hs, nes->ciram()[i]);
    for (int i = 0; i < 288; i++) mix(hs, nes->ppu().oam(i));
    for (int i = 0; i < 32; i++) mix(hs, nes->ppu().palette(i));
    mix(hs, nes->cpuCycles()); mix(hs, nes->cpu().pc());
    char b[120];
    snprintf(b, sizeof b, "%016llx %016llx %016llx %016llx", (unsigned long long)hb, (unsigned long long)hf, (unsigned long long)ha, (unsigned long long)hs);
    return b;
}

int main(int argc, char** argv) {
    Opt o; std::string rom, list; bool bench = false, prof = false; int threads = 4;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--align") o.align = atoi(argv[++i]);
        else if (a == "--seed") o.seed = unsigned(atoi(argv[++i]));
        else if (a == "--fc") o.fc = true;
        else if (a == "--no-hook") o.noHook = true;   // no bus trace: the PPU may lag (first hash is empty)
        else if (a == "--sync") o.sync = true;       // never let the PPU lag
        else if (a == "--bench") bench = true;
        else if (a == "--profile") prof = true;
        else if (a == "--list") list = argv[++i];
        else if (a == "--threads") threads = atoi(argv[++i]);
        else if (a == "--bios") { std::ifstream f(argv[++i], std::ios::binary); o.bios.assign(std::istreambuf_iterator<char>(f), {}); }
        else if (rom.empty() && list.empty()) rom = a;
        else o.frames = atoi(a.c_str());
    }
    if (!list.empty()) {
        std::vector<std::string> roms; std::ifstream f(list); std::string l;
        while (std::getline(f, l)) { while (!l.empty() && (l.back() == '\r' || l.back() == '\n')) l.pop_back(); if (!l.empty()) roms.push_back(l); }
        std::vector<std::string> out(roms.size()); std::atomic<size_t> next{0};
        std::vector<std::thread> th;
        for (int t = 0; t < threads; t++) th.emplace_back([&] { for (size_t i; (i = next++) < roms.size();) out[i] = run(roms[i], o); });
        for (auto& t : th) t.join();
        for (size_t i = 0; i < roms.size(); i++) printf("%s %s\n", out[i].c_str(), roms[i].c_str());
        return 0;
    }
    if (!bench && !prof) { printf("%s\n", run(rom, o).c_str()); return 0; }
    fast::Nes nes; std::string err;
    nes.setFdsBios(o.bios);
    if (!nes.load(rom, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    auto pd = std::make_unique<fast::StandardPad>(); auto* pad = pd.get();
    nes.setInput(0, std::move(pd)); nes.powerOn(o.align);
    auto go = [&] { for (int f = 0; f < o.frames; f++) { pad->setButtons(f % 120 < 5 ? 8 : 0); nes.runFrame(); nes.audioBuffer().clear(); } };
    if (bench) {
        // best of 5 runs of `frames` on one pinned P-core
        SetThreadAffinityMask(GetCurrentThread(), 1); SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
        double best = 1e9;
        for (int k = 0; k < 5; k++) {
            auto t0 = std::chrono::steady_clock::now(); go();
            best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        }
        printf("%.1f fps (%.3f ms/frame)\n", o.frames / best, best * 1000 / o.frames);
        return 0;
    }
    HANDLE me; DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &me, 0, FALSE, DUPLICATE_SAME_ACCESS);
    std::atomic<bool> stop{false}; std::map<uint64_t, int> hist; int n = 0;
    uint64_t base = uint64_t(GetModuleHandleW(nullptr));
    std::thread s([&] { while (!stop) { Sleep(1); if (SuspendThread(me) == DWORD(-1)) continue; CONTEXT c{}; c.ContextFlags = CONTEXT_CONTROL; GetThreadContext(me, &c); ResumeThread(me); hist[c.Rip - base]++; n++; } });
    go(); stop = true; s.join();
    for (auto& [a, k] : hist) printf("%llx %d\n", (unsigned long long)(a + 0x140000000ull), k);
    return 0;
}
