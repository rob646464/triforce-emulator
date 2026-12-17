// massboot <folder> <frames> <threads> <shot dir>: runs every cartridge, presses Start now and then, reports what each one does
#include "../src/core/snes.h"
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <algorithm>
using namespace snes; namespace fs = std::filesystem;
int main(int ac, char** av) {
    if (ac < 5) return 1; std::vector<fs::path> f; for (auto& e : fs::directory_iterator(av[1])) if (e.path().extension() == ".sfc") f.push_back(e.path()); std::sort(f.begin(), f.end());
    uint8_t boot[64]; FILE* b = fopen("data/spc700.rom", "rb"); if (!b || fread(boot, 1, 64, b) != 64) return 1; fclose(b); const int n = atoi(av[2]); std::atomic<size_t> next{0}; std::mutex mu; const std::string out = av[4];
    auto work = [&] { for (size_t i; (i = next++) < f.size();) {
        auto s = std::make_unique<Snes>(); if (!s->cart.load(f[i].string())) { std::lock_guard<std::mutex> g(mu); printf("%zu\tNOLOAD\t%s\n", i, f[i].filename().string().c_str()); continue; }
        s->load(f[i].string()); memcpy(s->apu.bootRom, boot, 64); s->power(); std::set<uint32_t> pics; int lit = 0; double snd = 0; size_t na = 0; const auto t = std::chrono::steady_clock::now();
        for (int k = 0; k < n; k++) { s->pad[0] = k > 300 && k % 240 < 6 ? 0x1000 : k > 420 && k % 240 > 120 && k % 240 < 126 ? 0x0080 : 0; s->runFrame(); if (k % 30 == 29) { uint32_t h = 2166136261u; bool any = false; const uint16_t c0 = s->ppu.frame[0]; for (int y = 0; y < 448; y += 2) for (int x = 0; x < 512; x += 2) { const uint16_t c = s->ppu.frame[size_t(y * 512 + x)]; h = (h ^ c) * 16777619u; any |= c != c0; } pics.insert(h); lit += any; }
            for (int16_t v : s->apu.audio) snd += std::abs(v); na += s->apu.audio.size(); s->apu.audio.clear(); }
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); const auto u = f[i].filename().u8string();
        std::lock_guard<std::mutex> g(mu); printf("%zu\t%s\tlit %d\tpics %zu\tsnd %.0f\tmap %d\tchip %02x\tfps %.0f\tpc %02x%04x\t%s\n", i, s->cpu.stopped ? "STOP" : lit == 0 ? "BLACK" : "ok", lit, pics.size(), na ? snd / double(na) : 0, s->cart.map, s->cart.chip, n / sec, s->cpu.pb, s->cpu.pc, (const char*)u.c_str());
        FILE* o = fopen((out + "/" + std::to_string(i) + ".raw").c_str(), "wb"); for (int y = 0; y < 448; y += 4) for (int x = 0; x < 512; x += 4) fwrite(&s->ppu.frame[size_t(y * 512 + x)], 2, 1, o); fclose(o); fflush(stdout); } };
    std::vector<std::thread> th; for (int k = 0; k < atoi(av[3]); k++) th.emplace_back(work); for (auto& t : th) t.join();
}
