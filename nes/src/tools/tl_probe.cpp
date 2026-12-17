// Probe the TL board half-step by half-step over a CPU-cycle window.
//   tl_probe <rom> <fromCycle> <toCycle> [--align N] [node ...]
// Prints m2, rw, address, cpu data bus and the listed CPU nodes (prefix p: for PPU nodes).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <regex>
#include "../common/cart.h"
#include "../tlnes/board.h"

int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage\n"); return 2; }
    common::Cart cart; std::string err;
    if (!cart.load(argv[1], &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    uint64_t from = strtoull(argv[2], 0, 10), to = strtoull(argv[3], 0, 10);
    int align = 0; long long oamAt = -1;
    // OAM cell node pairs from the Visual2C02 sprtable.js (value = second node of each pair)
    std::vector<int> oamN;
    {
        std::ifstream f("third_party/netlists/2c02/sprtable.js"); std::stringstream ss; ss << f.rdbuf(); std::string s = ss.str();
        size_t q = s.find('['); std::regex num("-?[0-9]+"); std::string body = s.substr(q);
        // strip // comments
        std::string clean; for (size_t i = 0; i < body.size(); i++) { if (body[i] == '/' && i + 1 < body.size() && body[i+1] == '/') { while (i < body.size() && body[i] != 10) i++; } else clean += body[i]; }
        for (std::sregex_iterator it(clean.begin(), clean.end(), num), e; it != e; ++it) oamN.push_back(std::stoi(it->str()));
    }
    std::vector<std::pair<bool, std::string>> nodes;
    for (int i = 4; i < argc; i++) {
        if (!strcmp(argv[i], "--oam-at")) { oamAt = atoll(argv[++i]); continue; }
        if (!strcmp(argv[i], "--align")) { align = atoi(argv[++i]); continue; }
        std::string s = argv[i];
        if (s.rfind("p:", 0) == 0) nodes.push_back({true, s.substr(2)}); else nodes.push_back({false, s});
    }
    tl::Board b;
    if (!b.init("data", &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    b.insert(&cart);
    b.powerOn(align);
    std::vector<sw::NodeId> ids;
    // name ending in '*' = 8-bit value of name0..name7 (printed hex)
    for (auto& [p, n] : nodes) ids.push_back(n.back() == '*' ? 0 : n[0] == '#' ? sw::NodeId(atoi(n.c_str() + 1)) : p ? b.ppu.node(n) : b.cpu.node(n));
    uint64_t vec = 0;
    b.onCpuCycle = [&](const common::CpuCycleTrace& t) { if (!vec && t.addr == 0xFFFC) vec = b.cpuCycles(); };
    while (b.cpuCycles() < 100000000) {
        b.masterHalfStep();
        uint64_t c = vec ? b.cpuCycles() - vec : 0;
        if (vec && (long long)c == oamAt) {
            for (int i = 0; i < 288; i++) {
                int v = 0;
                for (int bt = 0; bt < 8; bt++) { int n = oamN[(i * 8 + bt) * 2 + 1]; if (n >= 0) v |= b.ppu.isHigh(n) << bt; }
                printf("%02X%c", v, (i % 32 == 31) ? 10 : 32);
            }
            oamAt = -1;
        }
        if (vec && c > to) break;
        if (vec && c >= from) {
            uint16_t a = 0; for (int i = 0; i < 16; i++) a |= b.cpu.isHigh(b.cpu.node("ab" + std::to_string(i))) << i;
            uint8_t d = 0; for (int i = 0; i < 8; i++) d |= b.cpu.isHigh(b.cpu.node("db" + std::to_string(i))) << i;
            printf("c%llu h%llu m2=%d rw=%d a=%04X db=%02X", (unsigned long long)c, (unsigned long long)b.masterHalfSteps(),
                   b.cpu.isHigh(b.cpu.node("phi2")), b.cpu.isHigh(b.cpu.node("rw")), a, d);
            for (size_t i = 0; i < ids.size(); i++) {
                sw::Chip& ch = nodes[i].first ? b.ppu : b.cpu;
                const std::string& nm = nodes[i].second;
                if (nm.back() == '*') { std::string base = nm.substr(0, nm.size() - 1); int v = 0; for (int k = 0; k < 8; k++) v |= ch.isHigh(ch.node(base + std::to_string(k))) << k; printf(" %s=%02X", base.c_str(), v); }
                else printf(" %s=%d", nm.c_str(), ch.isHigh(ids[i]));
            }
            printf("\n");
        }
    }
}
