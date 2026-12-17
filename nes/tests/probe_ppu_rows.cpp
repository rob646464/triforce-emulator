// Probe: print OAM row selection (which row lines are high), spr_ptr, spr_addr
// per half step over a dot range with rendering enabled.
//   probe_ppu_rows fromV fromH toV toH [mask] [oamaddr]
#define private public
#include "probe_ppu_common.h"
int main(int argc, char** argv) {
    int fv = atoi(argv[1]), fh = atoi(argv[2]), tv = atoi(argv[3]), th = atoi(argv[4]);
    int mask = argc > 5 ? strtol(argv[5], 0, 16) : 0x1E, oa = argc > 6 ? strtol(argv[6], 0, 16) : 0;
    NetPpu p; if (!netReady(p)) return 1;
    p.write(0, 0); p.write(1, 0);
    p.write(3, 0);
    for (int i = 0; i < 256; i++) { p.write(4, uint8_t(i)); p.idle(); }
    runTo(p, 241, 2);
    p.write(3, uint8_t(oa));
    p.write(0, 0x08); p.write(1, uint8_t(mask));
    runTo(p, fv == 0 ? 261 : fv - 1, 300);
    tickTo(p, fv, fh);
    // map row node -> index (primary rows 0..31, secondary 32..35)
    std::vector<int> rowIdx(p.rows.size(), -1);
    for (size_t r = 0; r < p.rows.size(); r++) for (int i = 0; i < 288; i++) if (p.rows[r].second[0].n0 == p.oamNode[i][0][0] || p.rows[r].second[0].n0 == p.oamNode[i][7][0]) { rowIdx[r] = i / 8; break; }
    std::string last;
    while (!(p.V() == tv && p.H() >= th)) {
        p.halfStep();
        char b[256]; std::string rs;
        for (size_t r = 0; r < p.rows.size(); r++) if (p.c.isHigh(p.rows[r].first)) { snprintf(b, sizeof b, "%d,", rowIdx[r]); rs += b; }
        snprintf(b, sizeof b, "V%d H%d pc0=%d ptr=%02X addr=%02X rows=%s spr_d=%02X", p.V(), p.H(), p.hi("pclk0"), p.bits("spr_ptr", 6), p.bits("spr_addr", 8), rs.c_str(), p.bits("spr_d", 8));
        std::string cur = b;
        std::string key = cur.substr(cur.find("pc0"));
        if (key != last) { printf("h%llu clk%d %s  row0=%02X row3=%02X\n", (unsigned long long)p.half, p.clkHigh, b, p.oam(0), p.oam(24)); last = key; }
    }
}
