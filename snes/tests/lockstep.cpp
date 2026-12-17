// Run two netlists of the same chip side by side and report the first nets that differ.
#include <cstring>
#include <algorithm>
#include "../src/switch/ppu2_board.h"
using namespace sw;
int main(int ac, char** av) {
    Ppu2Board a(av[1]), b(av[2]); std::vector<std::pair<int,int>> m; FILE* f = fopen("build/web2our.txt", "r"); int x, y; while (fscanf(f, "%d %d", &x, &y) == 2) if (x > 2 && y > 2) m.push_back({x, y});
    std::vector<char> seen(m.size()); int shown = -60;
    auto cmp = [&](const char* w, int k) { int n = 0; for (size_t i = 0; i < m.size(); i++) if (a.c.isHigh(m[i].first) != b.c.isHigh(m[i].second)) { n++; if (!seen[i]) { seen[i] = 1; if (strcmp(w,"reset") && shown++ < 100) printf("%s %d: web %d=%d ours %d=%d\n", w, k, m[i].first, a.c.isHigh(m[i].first), m[i].second, b.c.isHigh(m[i].second)); } } return n; };
    for (auto& q : m) b.c.forceState(q.second, a.c.isHigh(q.first)); b.c.recalcAll(); a.c.recalcAll(); b.dot = a.dot; std::fill(seen.begin(), seen.end(), 0); shown = -60;
    printf("after reset differ %d\n", cmp("reset", 0));
    for (int i = 0; i < 24; i++) { a.half(); b.half(); cmp("half", i); }
    a.write(0, 0x8f); b.write(0, 0x8f); printf("inidisp %d\n", cmp("inidisp", 0));
    a.write(0x21, 0); b.write(0x21, 0); printf("cgadd %d\n", cmp("cgadd", 0));
    for (int i = 0; i < 4; i++) { a.write(0x22, 0x35 + i); b.write(0x22, 0x35 + i); printf("w %d\n", cmp("w", i)); }
    a.write(0x21, 0); b.write(0x21, 0); for (int i = 0; i < 4; i++) { int p = a.read(0x3b), q = b.read(0x3b); printf("r %02x %02x differ %d\n", p, q, cmp("r", i)); }
}
