// Which register bits of both PPUs survive the reset pin? Two boards get the same history except for one bit of one
// register; if their circuits still differ after the reset, that bit survived.
#include "../src/switch/snes_video_board.h"
#include <memory>
using namespace sw;
static int diff(VideoBoard& a, VideoBoard& b, int& one, int& two) { one = two = 0; for (size_t i = 0; i < a.p1.nodeCount(); i++) one += a.p1.isHigh(NodeId(i)) != b.p1.isHigh(NodeId(i)); for (size_t i = 0; i < a.p2.nodeCount(); i++) two += a.p2.isHigh(NodeId(i)) != b.p2.isHigh(NodeId(i)); return one + two; }
// nodes that differ at any moment of a whole line
static std::vector<char> line(VideoBoard& a, VideoBoard& b) { std::vector<char> u(a.p1.nodeCount() + a.p2.nodeCount()); for (int k = 0; k < 1364 * 2; k++) { a.half(); b.half(); if (k % 8 < 2) { size_t o = 0; for (size_t i = 0; i < a.p1.nodeCount(); i++) u[o++] |= a.p1.isHigh(NodeId(i)) != b.p1.isHigh(NodeId(i)); for (size_t i = 0; i < a.p2.nodeCount(); i++) u[o++] |= a.p2.isHigh(NodeId(i)) != b.p2.isHigh(NodeId(i)); } } return u; }
int main(int ac, char** av) {
    auto a = std::make_unique<VideoBoard>(), b = std::make_unique<VideoBoard>(); a->idle = b->idle = 2; const int lo = ac > 1 ? atoi(av[1]) : 0, hi = ac > 2 ? atoi(av[2]) : 0x34;
    auto both = [&](auto f) { f(*a); f(*b); }; auto W = [&](int r, int v) { both([&](VideoBoard& x) { x.write(r, v); }); };
    auto rst = [&] { both([&](VideoBoard& x) { x.p2.pullLow(x.p2.node("/reset")); x.settle(); for (int i = 0; i < 64; i++) x.half(); x.p2.pullHigh(x.p2.node("/reset")); x.settle(); for (int i = 0; i < 64; i++) x.half(); }); };
    W(0, 0x80); for (int r = 1; r < 0x34; r++) if (r != 4 && r != 0x18 && r != 0x19 && r != 0x22) { W(r, 0); W(r, 0); } W(0, 0x80); rst(); both([](VideoBoard& x) { x.clocks(60); });
    int p, q; printf("start: differ %d\n", diff(*a, *b, p, q));
    for (int r = lo; r < hi; r++) { if (r == 4 || r == 0x18 || r == 0x19 || r == 0x22) continue; printf("%02x:", r); const bool pal = r == 0x21;
        for (int bit = 7; bit >= 0; bit--) { const int base = r == 0 ? 0x80 : 0; if (base >> bit & 1) { printf(" [7 n/a]"); continue; }
            if (r == 0x32) { a->write(r, 0xe0); b->write(r, bit < 5 ? 0xe0 | 1 << bit : 0xe0); } else if (pal) { a->write(r, 0); b->write(r, 1 << bit); } else { a->write(r, base); b->write(r, base | 1 << bit); if ((r >= 0x0d && r < 0x15) || (r >= 0x1b && r < 0x21)) { a->write(r, 0); b->write(r, 0); } }
            const auto u0 = line(*a, *b); rst(); line(*a, *b); const auto u1 = line(*a, *b); int n0 = 0, n1 = 0, lost = 0; for (size_t i = 0; i < u0.size(); i++) { n0 += u0[i]; n1 += u1[i]; lost += u0[i] && !u1[i]; } printf(" %d:%d>%d-%d", bit, n0, n1, lost); int p0, q0;
            W(r, base); if (r != 0x22) W(r, base); both([](VideoBoard& x) { x.clocks(1500); }); diff(*a, *b, p0, q0); } puts(""); fflush(stdout); }
}
