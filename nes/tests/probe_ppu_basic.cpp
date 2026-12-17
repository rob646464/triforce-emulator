// Probe: speed of the bare 2C02 and which nodes change on clk0 falling edges.
#include "ppu_net.h"
#include <chrono>
#include <map>
int main() {
    NetPpu p; if (!p.init()) return 1;
    p.powerOn();
    std::map<uint32_t, std::string> rev;
    for (auto& kv : p.c.names()) rev[kv.second] = kv.first;
    std::map<std::string, int> fallChanged;
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 20000; i++) {
        auto before = p.c.stateVec();
        p.halfStep();
        if (!p.clkHigh) {
            const auto after = p.c.stateVec();
            for (size_t n = 0; n < before.size(); n++) if (before[n] != after[n]) {
                auto it = rev.find(uint32_t(n));
                fallChanged[it == rev.end() ? std::to_string(n) : it->second]++;
            }
        }
    }
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("20000 half steps in %.2fs; H=%d V=%d\n", s, p.H(), p.V());
    printf("nodes changed on falling edges: %zu\n", fallChanged.size());
    int k = 0; for (auto& kv : fallChanged) { if (k++ < 60) printf("  %s x%d\n", kv.first.c_str(), kv.second); }
}
