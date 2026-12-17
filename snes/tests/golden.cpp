// Hash of every frame and all sound of a list of games; two builds must print the same hashes.
// golden <list of rom paths> <frames> [threads]
#include "../src/core/snes.h"
#include <cstdio>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <chrono>
#include <memory>
#include <fstream>
#include <iostream>
using namespace snes;
int main(int ac, char** av) {
    std::vector<std::string> g; std::ifstream f(av[1]); for (std::string l; std::getline(f, l);) { if (!l.empty() && l.back() == '\r') l.pop_back(); if (!l.empty()) g.push_back(l); }
    const int n = atoi(av[2]), th = ac > 3 ? atoi(av[3]) : 1; uint8_t boot[64]; FILE* b = fopen("data/spc700.rom", "rb"); if (!b || fread(boot, 1, 64, b) != 64) return 1; fclose(b);
    std::vector<std::string> out(g.size()); std::atomic<size_t> at{0}; double total = 0; std::atomic<int> fails{0};
    auto work = [&] { for (size_t i; (i = at++) < g.size();) { auto s = std::make_unique<Snes>(); if (!s->load(g[i])) { out[i] = "cannot load " + g[i]; fails++; continue; } memcpy(s->apu.bootRom, boot, 64); s->power(); uint64_t h = 1469598103934665603ull; auto t = std::chrono::steady_clock::now(); double busy = 0;
        for (int k = 0; k < n; k++) { static const uint16_t p[4] = {0x1000, 0x80, 0x8000, 0x0100}; s->pad[0] = k > 200 && k % 90 < 6 ? p[k / 90 % 4] : k > 1500 ? 0x0100 : 0; s->runFrame(); const uint64_t* q = (const uint64_t*)s->ppu.frame.data(); for (size_t j = 0; j < s->ppu.frame.size() / 4; j++) h = (h ^ q[j]) * 1099511628211ull, h ^= h >> 29; }
        busy = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); uint64_t a = 7; for (int16_t v : s->apu.audio) a = (a ^ uint16_t(v)) * 1099511628211ull; char c[300]; snprintf(c, 300, "%016llx %016llx %6.0f fps  %s", (unsigned long long)h, (unsigned long long)a, n / busy, g[i].c_str() + g[i].find_last_of('/') + 1); out[i] = c; } };
    auto t = std::chrono::steady_clock::now(); std::vector<std::thread> v; for (int i = 0; i < th; i++) v.emplace_back(work); for (auto& x : v) x.join(); total = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
    for (auto& o : out) puts(o.c_str()); printf("total %.2f s\n", total); return fails;
}
