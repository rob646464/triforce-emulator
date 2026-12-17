// Generic watch probe:
//   probe_ppu_watch V H align "ops" "sig1,sig2,..." [setup ops]
// From the prerender snapshot: perform setup ops (CPU cycles), run to (V,H) at
// cycle granularity, idle `align` extra master clocks, then perform ops (one per
// CPU cycle: wR:VV write, rR read, i[N] idle, tN N master clocks) and print every
// half step where a watched signal changes. Signals: node names, or bus names
// with a '#n' suffix (e.g. vramaddr_v#15).
// Setup ops also accept: O<n> (n sprites at y=0 directly in OAM), RV,H (run to).
#include "probe_ppu_common.h"
#include <sstream>
struct Sig { std::string name; std::vector<sw::NodeId> nodes; };
static void doOps(NetPpu& p, const std::string& ops, bool verbose) {
    std::stringstream ss(ops); std::string op;
    while (ss >> op) {
        if (op[0] == 'w') { int r, v; sscanf(op.c_str() + 1, "%x:%x", &r, &v); p.write(r, uint8_t(v)); }
        else if (op[0] == 'r') { int r; sscanf(op.c_str() + 1, "%x", &r); uint8_t v = p.read(r); if (verbose) printf("  read $200%X -> %02X (half %llu)\n", r, v, (unsigned long long)p.half); }
        else if (op[0] == 'i') p.idle();
        else if (op[0] == 't') { int n = atoi(op.c_str() + 1); for (int i = 0; i < n; i++) p.tick(); }
        else if (op[0] == 'O') {
            int n = atoi(op.c_str() + 1);
            for (int i = 0; i < 64; i++) { p.setOam(i * 4, i < n ? 0 : 0xF0); p.setOam(i * 4 + 1, 0x10 + i); p.setOam(i * 4 + 2, i & 0xE3); p.setOam(i * 4 + 3, i * 8); }
        }
        else if (op[0] == 'R') { int v, h; sscanf(op.c_str() + 1, "%d,%d", &v, &h); runTo(p, v, h); }
    }
}
int main(int argc, char** argv) {
    if (argc < 6) { fprintf(stderr, "usage\n"); return 2; }
    NetPpu p; if (!netReady(p)) return 1;
    for (int i = 0; i < 0x2000; i++) p.chr[i] = uint8_t(i * 7 + (i >> 4));
    for (int i = 0; i < 0x800; i++) p.ciram[i] = uint8_t(i);
    if (argc > 6) doOps(p, argv[6], false);
    int V = atoi(argv[1]), H = atoi(argv[2]), align = atoi(argv[3]);
    runTo(p, V, H);
    for (int i = 0; i < align; i++) p.tick();
    std::vector<Sig> sigs;
    std::stringstream ss(argv[5]); std::string s;
    while (std::getline(ss, s, ',')) {
        Sig g; g.name = s;
        auto hash = s.find('#');
        if (hash != std::string::npos) { int n = atoi(s.c_str() + hash + 1); std::string b = s.substr(0, hash); for (int i = 0; i < n; i++) { auto pc = b.find('%'); g.nodes.push_back(p.c.node(pc == std::string::npos ? b + std::to_string(i) : b.substr(0, pc) + std::to_string(i) + b.substr(pc + 1))); } }
        else g.nodes.push_back(p.c.node(s));
        sigs.push_back(g);
    }
    auto val = [&](Sig& g) { uint32_t v = 0; for (size_t i = 0; i < g.nodes.size(); i++) v |= uint32_t(p.c.isHigh(g.nodes[i])) << i; return v; };
    std::vector<uint32_t> last(sigs.size(), 0xFFFFFFFF);
    auto show = [&](const char* tag) {
        bool any = false; std::string line;
        char buf[160];
        for (size_t i = 0; i < sigs.size(); i++) {
            uint32_t v = val(sigs[i]);
            if (v != last[i]) any = true;
            snprintf(buf, sizeof buf, " %s=%X%s", sigs[i].name.c_str(), v, v != last[i] ? "*" : "");
            line += buf; last[i] = v;
        }
        if (any) printf("h%llu %s V%d H%d clk=%d pc0=%d ce=%d |%s\n", (unsigned long long)p.half, tag, p.V(), p.H(), p.clkHigh, p.hi("pclk0"), !p.ceLow, line.c_str());
    };
    show("start");
    std::stringstream os(argv[4]); std::string op;
    while (os >> op) {
        bool access = op[0] == 'w' || op[0] == 'r';
        bool read = op[0] == 'r'; int r = 0, v = 0;
        if (op[0] == 'w') sscanf(op.c_str() + 1, "%x:%x", &r, &v);
        if (op[0] == 'r') sscanf(op.c_str() + 1, "%x", &r);
        int n = 1;
        if (op[0] == 'i' && op.size() > 1) n = atoi(op.c_str() + 1);
        if (op[0] == 't') { int k = atoi(op.c_str() + 1); for (int i = 0; i < 2 * k; i++) { p.halfStep(); show("t"); } continue; }
        for (int c = 0; c < n; c++) {
            uint8_t stale = p.cpuBus;
            if (access) p.setCpu(false, read, uint8_t(r), read ? 0 : stale);
            for (int hs = 1; hs <= 24; hs++) {
                p.halfStep();
                if (hs == 9 && access) p.setCpu(true, read, uint8_t(r), read ? 0 : stale);
                if (hs == 12 && access && !read) p.setCpu(true, read, uint8_t(r), uint8_t(v));
                show(hs == 9 && access ? "CE0" : "");
                if (hs == 24 && access) {
                    uint8_t rv = p.cpuBus;
                    p.setCpu(false, true, uint8_t(r), 0);
                    show("CE1");
                    if (read) printf("  -> read %02X\n", rv);
                }
            }
        }
    }
}
