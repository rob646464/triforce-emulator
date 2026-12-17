// attr <mode> <bg> <0 main | 1 sub>: which words on the video memory bus make up background bg on the dot before the
// picture (fine scroll 0). Every replay forces the bus, dot by dot, and looks at the colour math of the first half pixel.
#include "vb.h"
#include <functional>
#include <memory>
using namespace sw; using Samp = std::vector<int>;
struct Snap { std::vector<uint8_t> a, b; std::vector<int> last; int vout, pipe[4], db; uint64_t hv; };
static Snap save(VideoBoard& b) { Snap s; b.p1.saveState(s.a); b.p2.saveState(s.b); for (auto& w : b.wires) s.last.push_back(w.last); s.vout = b.vout; memcpy(s.pipe, b.pipe, sizeof s.pipe); s.db = b.dataBus; s.hv = b.halves; return s; }
static void load(VideoBoard& b, const Snap& s) { const uint8_t* p = s.a.data(); b.p1.loadState(p, p + s.a.size()); p = s.b.data(); b.p2.loadState(p, p + s.b.size()); for (size_t i = 0; i < b.wires.size(); i++) b.wires[i].last = s.last[i]; b.vout = s.vout; memcpy(b.pipe, s.pipe, sizeof s.pipe); b.dataBus = s.db; b.halves = s.hv; }
static VideoBoard* B; static NodeId hn[9], vn[9]; static int ctr(NodeId* n) { int v = 0; for (int i = 0; i < 9; i++) v |= B->p2.isHigh(n[i]) << i; return v; }
static std::function<int(int)> word; static int cur(void*) { return word(ctr(hn) + 341 * (ctr(vn) - 3)); }
int main(int ac, char** av) {
    const int mode = atoi(av[1]), bg = atoi(av[2]), sub = atoi(av[3]); static VideoBoard b; B = &b; setvbuf(stdout, 0, _IONBF, 0);
    for (int i = 0; i < 9; i++) { hn[i] = b.p2.node("_ophct" + std::to_string(i)); vn[i] = b.p2.node("_opvct" + std::to_string(i)); }
    auto sync = [&] { b.p1.pullLow(b.p1.node("/extsync")); b.p1.recalc(); for (int i = 0; i < 4000 && ctr(vn); i++) b.half(); b.p1.pullHigh(b.p1.node("/extsync")); b.p1.recalc(); }; bool held = false;
    auto W = [&](int a, int v) { if (held && ctr(vn)) sync(); b.write(a, v & 255); }; b.idle = 2;
    W(0, 0x80); for (int r = 1; r < 0x34; r++) if (r != 4 && r != 0x18 && r != 0x19 && r != 0x22) { W(r, 0); if (r >= 0x0d && r < 0x15) W(r, 0); }
    W(0x33, 0x80); sync(); held = true; W(0x21, 0); for (int i = 0; i < 512; i++) W(0x22, 0); for (int i = 0; i < 128; i++) { W(4, 0); W(4, 240); W(4, 0); W(4, 0); } for (int i = 0; i < 32; i++) W(4, 0);
    W(2, 0); W(3, 0); W(5, mode | 8); for (int i = 0x0d; i < 0x15; i++) { W(i, 0); W(i, 0); } W(0x2c, sub ? 0 : 1 << bg); W(0x2d, sub ? 1 << bg : 0); W(0x30, sub ? 2 : 0); W(0x31, sub ? 0x20 : 1 << bg); W(0x32, 0xff); W(0, 0x0f); if (ctr(vn)) sync(); b.write(0x33, 8); held = false;
    word = [](int) { return 0; }; b.ov = cur; while (ctr(vn) != 3 || ctr(hn) < 2) b.half(); const Snap s = save(b);
    auto play = [&](std::function<int(int)> f) { load(b, s); word = f; Samp o; while (ctr(vn) == 3) b.half(); while (ctr(hn) < 12) b.half(); for (int i = 0; i < 104; i++) { b.half(); o.push_back(b.color()); } return o; };
    auto str = [](const Samp& o) { std::string t; for (size_t i = 40; i < o.size(); i++) t += o[i] ? (o[i] == 0x7fff ? '#' : '+') : '.'; return t; };
    const int H[7][4][5] = {{{342}, {341}, {335}, {334}}, {{341, 342}, {334, 335}, {333}}, {{341, 342}, {334, 335}}, {{334, 335, 341, 342}, {332, 333}}, {{334, 335, 341, 342}, {333}}, {{341, 342}, {333}}, {{341, 342}}};
    for (int pat : {mode >= 5 && sub ? 0x0202 : 0x0101, mode >= 5 && sub ? 0x4040 : 0x8080}) { auto f0 = [&](int x) { for (int h : H[mode][bg]) if (h && x == h) return pat; return 0; }; const Samp q = play(f0); printf("pat %04x %s\n", pat, str(q).c_str()); auto same = [](const Samp& a, const Samp& b) { for (int i = 79; i < 87; i++) if (a[i] != b[i]) return false; return true; };
        for (int bit : {0x4000, 0x8000}) for (int d = 2; d < 350; d += 8) { const Samp o = play([&](int x) { return f0(x) | (x >= d && x < d + 8 ? bit : 0); }); if (!same(o, q)) for (int e = d; e < d + 8; e++) { const Samp u = play([&](int x) { return f0(x) | (x == e ? bit : 0); }); if (!same(u, q)) printf("pat %04x word bit %04x dot %3d  %s\n", pat, bit, e, str(u).c_str()); } } }
    printf("done\n");
}
