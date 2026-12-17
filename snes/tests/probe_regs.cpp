// Which write strobes of both PPUs fire for each register address.
#include "../src/switch/snes_video_board.h"
#include <set>
using namespace sw;
int main() {
    static VideoBoard b; b.idle = 2; static std::set<std::string> hit;
    static std::vector<std::pair<std::string, std::pair<Chip*, NodeId>>> w;
    for (Chip* c : {&b.p1, &b.p2}) for (auto& n : c->names()) { auto& s = n.first; if (s[0] == '_' && s[1] != '/' && ((s.size() > 2 && s.substr(s.size() - 2) == "_w") || s.find("_w#") != s.npos || s == "_obsel" || s == "_inidisp")) w.push_back({(c == &b.p1 ? "1" : "2") + s, {c, n.second}}); }
    b.clocks(60);
    b.onHalf = [](void*) { for (auto& q : w) if (q.second.first->isHigh(q.second.second)) hit.insert(q.first); };
    for (int r = 0; r < 0x34; r++) { hit.clear(); b.write(r, 0x15); printf("%02x:", r); for (auto& s : hit) printf(" %s", s.c_str()); puts(""); }
}
