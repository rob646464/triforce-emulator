// Watch netlist nodes: probe_watch <hexprog at $8000> <cycles> node1 node2 ... (or prefix:N for buses)
// Prints, at the end of each CPU cycle (index from the $FFFC read = 0), any watched value that changed.
#include "net2a03.h"
#include <cstring>
#include <cstdlib>
#include <cctype>
#include <cstdio>
#include <vector>
static Net2A03 n;
int main(int argc, char** argv) {
    if (!n.init()) return 1;
    std::string hex = argv[1]; int cycles = atoi(argv[2]);
    if (hex[0] == '@') { FILE* f = fopen(hex.c_str() + 1, "r"); hex.clear(); int ch; while ((ch = fgetc(f)) != EOF) if (isxdigit(ch)) hex += char(ch); fclose(f); }
    memset(n.mem, 0xEA, sizeof n.mem);
    for (size_t i = 0; i + 1 < hex.size(); i += 2) n.mem[0x8000 + i / 2] = uint8_t(strtoul(hex.substr(i, 2).c_str(), nullptr, 16));
    n.mem[0xFFFC] = 0x00; n.mem[0xFFFD] = 0x80;
    struct W { std::string name; int bits; long last = -1; };
    std::vector<W> ws;
    bool everyHalf = false;
    for (int i = 3; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--half") { everyHalf = true; continue; }
        size_t c = a.find(':');
        if (c == std::string::npos) ws.push_back({a, 0}); else ws.push_back({a.substr(0, c), atoi(a.c_str() + c + 1)});
    }
    auto val = [&](W& w) -> long { return w.bits ? (long)n.bits(w.name.c_str(), w.bits) : (long)n.node(w.name.c_str()); };
    n.powerOn(); n.setReset(false);
    int base = -1, cyc = -100;
    int half = 0;
    n.onHalf = [&] {
        if (!everyHalf || base < 0) return;
        half++;
        std::string out;
        for (auto& w : ws) { long v = val(w); if (v != w.last) { char b[64]; snprintf(b, sizeof b, " %s=%lX", w.name.c_str(), v); out += b; w.last = v; } }
        if (!out.empty()) printf("  cyc %d half %d m2=%d:%s\n", cyc + 1, half % 24, n.m2High(), out.c_str());
    };
    for (int k = 0; k < cycles + 20; k++) {
        NetCycle c = n.step();
        if (base < 0 && c.addr == 0xFFFC) base = k;
        if (base < 0) continue;
        cyc = k - base;
        half = 0;
        if (everyHalf) continue;
        std::string out;
        for (auto& w : ws) { long v = val(w); if (v != w.last) { char b[64]; snprintf(b, sizeof b, " %s=%lX", w.name.c_str(), v); out += b; w.last = v; } }
        if (!out.empty()) printf("%6d %c %04X %02X:%s\n", cyc, c.read ? 'R' : 'W', c.addr, c.data, out.c_str());
        if (cyc >= cycles) break;
    }
}
