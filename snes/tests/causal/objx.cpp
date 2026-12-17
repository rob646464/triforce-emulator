// objx <x>... <bg> <0 main | 1 sub>: which words on the video memory bus make up background bg on the dot before the
// picture (fine scroll 0). Every replay forces the bus, dot by dot, and looks at the colour math of the first half pixel.
#include "vb.h"
#include <functional>
#include <memory>
using namespace sw; using Samp = std::vector<int>;
struct Snap { std::vector<uint8_t> a, b; std::vector<int> last; int vout, pipe[4], db; uint64_t hv; };
static Snap save(VideoBoard& b) { Snap s; b.p1.saveState(s.a); b.p2.saveState(s.b); for (auto& w : b.wires) s.last.push_back(w.last); s.vout = b.vout; memcpy(s.pipe, b.pipe, sizeof s.pipe); s.db = b.dataBus; s.hv = b.halves; return s; }
static void load(VideoBoard& b, const Snap& s) { const uint8_t* p = s.a.data(); b.p1.loadState(p, p + s.a.size()); p = s.b.data(); b.p2.loadState(p, p + s.b.size()); for (size_t i = 0; i < b.wires.size(); i++) b.wires[i].last = s.last[i]; b.vout = s.vout; memcpy(b.pipe, s.pipe, sizeof s.pipe); b.dataBus = s.db; b.halves = s.hv; }
static VideoBoard* B; static NodeId hn[9], vn[9]; static int ctr(NodeId* n) { int v = 0; for (int i = 0; i < 9; i++) v |= B->p2.isHigh(n[i]) << i; return v; }
static std::function<int(int)> word; static int cur(void*) { return word(ctr(hn)); }
int main(int ac, char** av) {
    static VideoBoard b; B = &b; setvbuf(stdout, 0, _IONBF, 0); memset(b.vram, 0xff, sizeof b.vram);
    for (int i = 0; i < 9; i++) { hn[i] = b.p2.node("_ophct" + std::to_string(i)); vn[i] = b.p2.node("_opvct" + std::to_string(i)); }
    auto sync = [&] { b.p1.pullLow(b.p1.node("/extsync")); b.p1.recalc(); for (int i = 0; i < 4000 && ctr(vn); i++) b.half(); b.p1.pullHigh(b.p1.node("/extsync")); b.p1.recalc(); }; bool held = false;
    auto W = [&](int a, int v) { if (held && ctr(vn)) sync(); b.write(a, v & 255); }; b.idle = 2; const int n = ac - 1; int hi[32] = {};
    W(0, 0x80); for (int r = 1; r < 0x34; r++) if (r != 4 && r != 0x18 && r != 0x19 && r != 0x22) { W(r, 0); if (r >= 0x0d && r < 0x15) W(r, 0); }
    W(0x33, 0x80); sync(); held = true; W(0x21, 0); for (int i = 0; i < 512; i++) W(0x22, 0); for (int i = 0; i < 128; i++) { const int x = i < n ? atoi(av[i + 1]) & 511 : 0; hi[i >> 2] |= (x >> 8) << (i & 3) * 2; W(4, x); W(4, i < n ? 2 + i * 10 : 240); W(4, 0); W(4, 0x38); } for (int i = 0; i < 32; i++) W(4, hi[i]);
    W(2, 0); W(3, 0); W(5, 9); W(0x2c, 0x10); W(0x31, 0x10); W(0x32, 0xff); W(0, 0x0f); if (ctr(vn)) sync(); b.write(0x33, 8); held = false;
    for (int v = 1; v < 4 + n * 10; v++) { while (ctr(vn) != v) b.half(); while (ctr(hn) < 12) b.half(); std::string t; for (int i = 0; i < 120; i++) { b.half(); if (i >= 70 ) t += b.color() ? '#' : '.'; } const int k = (v - 3) / 10; printf("line %3d x %4s row %d %s\n", v, v >= 3 && k < n ? av[k + 1] : "-", (v - 3) % 10, t.c_str()); }
}
