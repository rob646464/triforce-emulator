// 2133 and 2100: which storage nodes does the reset pin clear? Nodes that differ all the time before the reset, and never after it.
#include "../src/switch/snes_video_board.h"
#include <memory>
using namespace sw;
int main() {
    auto a = std::make_unique<VideoBoard>(), b = std::make_unique<VideoBoard>(); a->idle = b->idle = 2; auto both = [&](auto f) { f(*a); f(*b); };
    auto rst = [&] { both([&](VideoBoard& x) { x.p2.pullLow(x.p2.node("/reset")); x.settle(); for (int i = 0; i < 64; i++) x.half(); x.p2.pullHigh(x.p2.node("/reset")); x.settle(); for (int i = 0; i < 64; i++) x.half(); }); };
    std::map<NodeId, std::string> nm[2]; for (auto& n : a->p1.names()) nm[0][n.second] = n.first; for (auto& n : a->p2.names()) nm[1][n.second] = n.first;
    struct S { std::vector<char> any, all; }; auto line = [&] { S s; s.any.assign(a->p1.nodeCount() + a->p2.nodeCount(), 0); s.all.assign(s.any.size(), 1); for (int k = 0; k < 700; k++) { a->clocks(1); b->clocks(1); size_t o = 0; for (int c = 0; c < 2; c++) { Chip &x = c ? a->p2 : a->p1, &y = c ? b->p2 : b->p1; for (size_t i = 0; i < x.nodeCount(); i++, o++) { const bool d = x.isHigh(NodeId(i)) != y.isHigh(NodeId(i)); s.any[o] |= d; s.all[o] &= d; } } } return s; };
    both([](VideoBoard& x) { x.write(0, 0x80); for (int r = 1; r < 0x34; r++) if (r != 4 && r != 0x18 && r != 0x19 && r != 0x22) { x.write(r, 0); x.write(r, 0); } x.write(0, 0x80); });
    auto test = [&](int r, int va, int vb) { a->write(r, va); b->write(r, vb); both([](VideoBoard& x) { x.write(0x21, 0xff); x.write(0x21, 0); x.clocks(24); }); S u = line(); rst(); line(); S v = line(); printf("%02x %02x/%02x: kept", r, va, vb); int kept = 0; for (int t = 0; t < 2; t++) { if (t) printf("\n        gone"); for (size_t i = 0; i < u.any.size(); i++) if (u.all[i] && (t ? !v.any[i] : v.all[i])) { const int c = i >= a->p1.nodeCount(); const NodeId n = NodeId(i - (c ? a->p1.nodeCount() : 0)); if (nm[c].count(n)) printf(" %d:%s", c + 1, nm[c][n].c_str()); else printf(" ."); } } puts(""); fflush(stdout); both([&](VideoBoard& x) { x.write(r, r ? 0 : 0x80); x.write(0x21, 0xff); x.write(0x21, 0); x.clocks(1400); }); };
    for (int i = 0; i < 8; i++) test(0x33, 0, 1 << i); test(0, 0x80, 0x00); test(0, 0x80, 0x8f); test(5, 0, 7);
}
