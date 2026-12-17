// Extract a transistor netlist from the traced 5C77 / 5C78 layer images (run
// tools/ppu_masks.py first). Diffusion green = GND, red = VCC, yellow =
// signal; transistors cyan = N-channel, pink = P-channel.
// Usage: extract_ppu1 <dir with *.npy> <out.net> <pads.txt out>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>
using namespace std;
typedef uint32_t u32;
static int W, H;   // from the .npy header
static bool is77;
static string dir;
static vector<u32> load(const char* n) {
    FILE* f = fopen((dir + "/" + n + ".npy").c_str(), "rb"); if (!f) { perror(n); exit(1); }
    uint8_t h[10]; fread(h, 1, 10, f); int hl = h[8] | h[9] << 8; string hd(hl, ' '); fread(hd.data(), 1, hl, f);
    sscanf(hd.c_str() + hd.find("'shape': (") + 10, "%d, %d", &H, &W);
    vector<u32> v(size_t(W) * H);
    if (fread(v.data(), 4, v.size(), f) != v.size()) { puts("short"); exit(1); } fclose(f); return v;
}
struct UF { vector<int> p; int find(int x) { while (p[x] != x) x = p[x] = p[p[x]]; return x; }
    void join(int a, int b) { a = find(a); b = find(b); if (a < b) p[b] = a; else p[a] = b; } int add() { p.push_back(int(p.size())); return int(p.size()) - 1; } };
struct Lab { vector<int> l; int n = 0; vector<int> x0, y0, x1, y1, area; };
// 4-connected components of pixels with m != 0, equal values joined only
static Lab label(const vector<uint8_t>& m) {
    Lab r; r.l.assign(m.size(), 0); UF u; u.add();
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        size_t i = size_t(y) * W + x; if (!m[i]) continue;
        int a = x && m[i - 1] == m[i] ? r.l[i - 1] : 0, b = y && m[i - W] == m[i] ? r.l[i - W] : 0;
        if (a && b) { r.l[i] = a; if (a != b) u.join(a, b); } else r.l[i] = a ? a : b ? b : u.add();
    }
    vector<int> id(u.p.size(), 0);
    for (size_t i = 1; i < id.size(); i++) if (u.find(int(i)) == int(i)) id[i] = ++r.n;
    r.x0.assign(r.n + 1, W); r.y0.assign(r.n + 1, H); r.x1.assign(r.n + 1, 0); r.y1.assign(r.n + 1, 0); r.area.assign(r.n + 1, 0);
    for (size_t i = 0; i < m.size(); i++) if (r.l[i]) { int q = r.l[i] = id[u.find(r.l[i])], x = int(i % W), y = int(i / W);
        r.x0[q] = min(r.x0[q], x); r.x1[q] = max(r.x1[q], x); r.y0[q] = min(r.y0[q], y); r.y1[q] = max(r.y1[q], y); r.area[q]++; }
    return r;
}
static map<string, pair<int, string>> bad;
static void note(const string& k, const Lab& l, int i) { auto& b = bad[k]; if (b.first++ < 6) b.second += " (" + to_string((l.x0[i] + l.x1[i]) / 2) + "," + to_string((l.y0[i] + l.y1[i]) / 2) + ")"; }
// labels of `to` under shape i of `sh`
static vector<pair<int, int>> under(const Lab& sh, int i, const Lab& to) {
    map<int, int> c;
    for (int y = sh.y0[i]; y <= sh.y1[i]; y++) for (int x = sh.x0[i]; x <= sh.x1[i]; x++) { size_t k = size_t(y) * W + x; if (sh.l[k] == i && to.l[k]) c[to.l[k]]++; }
    vector<pair<int, int>> v; for (auto& p : c) v.push_back({p.second, p.first}); sort(v.rbegin(), v.rend()); return v;
}
int main(int, char** av) {
    dir = av[1]; is77 = dir.find("5c77") != string::npos;
    auto op = [](u32 v) { return (v >> 24) >= 128; };
    auto tv = load("transistors"); vector<uint8_t> m(tv.size()), tm(m.size());
    auto mk = [&](const char* n) { auto v = load(n); for (size_t i = 0; i < m.size(); i++) m[i] = op(v[i]); return label(m); };
    for (size_t i = 0; i < m.size(); i++) tm[i] = op(tv[i]) ? ((tv[i] & 255) > 128 ? 2 : 1) : 0;
    vector<u32>().swap(tv);
    Lab tr = label(tm);
    auto dv = load("diffusion"); size_t ov = 0, tp = 0;
    for (size_t i = 0; i < m.size(); i++) { m[i] = op(dv[i]); tp += tm[i] != 0; ov += tm[i] && m[i]; if (tm[i]) m[i] = 0; }
    printf("transistor shapes %d, diffusion under %.1f%% of their area\n", tr.n, 100.0 * ov / tp);
    Lab df = label(m); vector<char> rail(df.n + 1, 0);
    for (size_t i = 0; i < m.size(); i++) if (df.l[i]) { if (dv[i] == 0xff4dff4d) rail[df.l[i]] |= 1; if (dv[i] == 0xff4d4dff) rail[df.l[i]] |= 2; }
    vector<u32>().swap(dv);
    Lab po = mk("polysilicon"), m1 = mk("metal1"), m2 = mk("metal2");
    printf("diffusion %d, poly %d, metal1 %d, metal2 %d shapes\n", df.n, po.n, m1.n, m2.n); fflush(stdout);
    UF u; const int oP = df.n, oM1 = oP + po.n, oM2 = oM1 + m1.n, N = oM2 + m2.n + 1; for (int i = 0; i < N; i++) u.add();
    { Lab v = mk("vias1"); printf("vias1 %d\n", v.n);
      for (int i = 1; i <= v.n; i++) { auto t = under(v, i, m1), p = under(v, i, po), d = under(v, i, df);
        if (t.empty()) { note("via1 without metal", v, i); continue; } if (t.size() > 1) note("via1 two metals", v, i);
        if (p.empty() && d.empty()) { note("via1 nothing below", v, i); continue; }
        if (!p.empty() && !d.empty()) note("via1 poly and diffusion", v, i);
        if (p.size() > 1 || d.size() > 1) note("via1 two shapes below", v, i);
        for (auto& q : p) u.join(oM1 + t[0].second, oP + q.second); for (auto& q : d) u.join(oM1 + t[0].second, q.second); } }
    vector<int> m2v(m2.n + 1, 0);
    { Lab v = mk("vias2"); printf("vias2 %d\n", v.n);
      for (int i = 1; i <= v.n; i++) { if (v.area[i] < 15 || v.x1[i] - v.x0[i] < 3 || v.y1[i] - v.y0[i] < 3 || v.y1[i] - v.y0[i] > 30) { note("via2 ignored (label text)", v, i); continue; }
        auto t = under(v, i, m2), p = under(v, i, m1);
        if (t.empty() || p.empty()) { note("via2 unconnected", v, i); continue; } if (t.size() > 1 || p.size() > 1) note("via2 two shapes", v, i);
        u.join(oM2 + t[0].second, oM1 + p[0].second); m2v[t[0].second]++; } }
    // rails
    map<int, int> rn[2]; int rs[2] = {0, 0}; for (int i = 1; i <= df.n; i++) { if (rail[i] == 3) note("diffusion on both rails", df, i); for (int k = 0; k < 2; k++) if (rail[i] >> k & 1) { rn[k][u.find(i)]++; rs[k] = i; } }
    for (int k = 0; k < 2; k++) { printf("%s: %zu nets:", k ? "VCC" : "GND", rn[k].size()); int c = 0; vector<pair<int, int>> v; for (auto& p : rn[k]) v.push_back({p.second, p.first}); sort(v.rbegin(), v.rend()); for (auto& p : v) if (c++ < 8) printf(" %d(at %d,%d)", p.first, df.x0[min(p.second, df.n)], df.y0[min(p.second, df.n)]); puts(""); }
    printf("rails connected before joining: %d\n", u.find(rs[0]) == u.find(rs[1]));
    for (int i = 1; i <= df.n; i++) for (int k = 0; k < 2; k++) if (rail[i] == k + 1) u.join(i, rs[k]);
    // polysilicon colour marks gates tied to a rail: magenta = GND, red-purple = VCC
    { auto v = load("polysilicon"); int c[2] = {0, 0}; vector<char> done(po.n + 1, 0);
      for (size_t i = 0; i < v.size(); i++) { int k = v[i] == 0xffff00ff ? 0 : v[i] == 0xff651acb ? 1 : -1; if (k < 0 || !po.l[i]) continue;
        if (!done[po.l[i]]) { done[po.l[i]] = 1; c[k]++; u.join(oP + po.l[i], rs[k]); } }
      printf("poly tied to GND %d, VCC %d\n", c[0], c[1]); }
    if (is77) {
    // Gaps in the tracing, fixed by hand. Spare inputs of adder bits / NOR
    // gates (e.g. the carry into the lowest bit of OPVCT + vertical scroll,
    // bit 9 of OPHCT + horizontal scroll) have no driver and are not coloured
    // as tied; the only sensible level is GND. One metal2 wire has a 6-pixel break.
    for (auto [x, y] : {pair{15942, 4172}, {16006, 5330}, {7874, 6382}, {7874, 6711}, {9105, 7410}, {9051, 7470}, {3565, 14249}}) {
        const int l = po.l[size_t(y) * W + x]; if (!l) { printf("fix: no poly at %d,%d\n", x, y); return 1; } u.join(oP + l, rs[0]); }
    // The +1 of the sprite row subtractor (line + ~Y + 1) has no driver either, but must be high:
    // a sprite with Y = 0 starts on the first visible line (nesdev wiki "Sprites"; bsnes object.cpp).
    { const int l = po.l[size_t(6651) * W + 5923]; if (!l) { puts("fix: no row carry"); return 1; } u.join(oP + l, rs[1]); }
    { const int a = m2.l[size_t(11798) * W + 4744], b = m2.l[size_t(11806) * W + 4744]; if (!a || !b) { puts("fix: no metal2"); return 1; } u.join(oM2 + a, oM2 + b); }
    // via2 not drawn at the bump of the BG2 map-slot select (its gate had no pull-down)
    { const int a = m2.l[size_t(11612) * W + 4849], b = m1.l[size_t(11612) * W + 4856]; if (!a || !b) { puts("fix: no BG2 select via"); return 1; } u.join(oM2 + a, oM1 + b); }
    // Seven copies of the multiplier's Booth-digit XOR lack the metal stub from
    // the middle P-diffusion contact up to the output wire (its twin cell has it).
    for (int y : {11729, 12111, 12493, 12876, 13257, 13640, 14022}) {
        const int d = df.l[size_t(y) * W + 12497], w = m1.l[size_t(y - 14) * W + 12497]; if (!d || !w) { printf("fix: stub at %d\n", y); return 1; } u.join(d, oM1 + w); }
    }
    const int gnd = u.find(rs[0]), vcc = u.find(rs[1]); printf("rails connected after joining: %d\n", gnd == vcc);
    struct T { int g, a, b, p, x, y; float wl; }; vector<T> ts;
    for (int i = 1; i <= tr.n; i++) {
        auto g = under(tr, i, po); if (g.empty()) { note("no gate", tr, i); continue; } if (g.size() > 1) note("two gates", tr, i);
        map<int, int> e;
        for (int y = max(0, tr.y0[i] - 1); y <= min(H - 1, tr.y1[i] + 1); y++) for (int x = max(0, tr.x0[i] - 1); x <= min(W - 1, tr.x1[i] + 1); x++) {
            size_t k = size_t(y) * W + x; if (!df.l[k]) continue;
            if ((x && tr.l[k - 1] == i) || (x < W - 1 && tr.l[k + 1] == i) || (y && tr.l[k - W] == i) || (y < H - 1 && tr.l[k + W] == i)) e[df.l[k]]++; }
        int edge = 0; for (auto& p : e) edge += p.second;
        const float wd = edge / 2.0f, wl = wd * wd / tr.area[i];      // W / L, L = area / W
        vector<int> s; for (auto& p : e) if (p.second >= 3) s.push_back(p.first);
        if (s.size() < 2) { note("transistor with " + to_string(s.size()) + " ends", tr, i); continue; } if (s.size() > 2) note("transistor with " + to_string(s.size()) + " ends", tr, i);
        vector<int> n; for (int x : s) { x = u.find(x); if (find(n.begin(), n.end(), x) == n.end()) n.push_back(x); }
        if (n.size() < 2) { note("both ends on one net", tr, i); continue; }
        size_t k0 = 0; while (tr.l[k0 = size_t(tr.y0[i]) * W + k0 % W + 0] != i) k0++;   // first pixel of the shape
        for (size_t k = 1; k < n.size(); k++) ts.push_back({u.find(oP + g[0].second), n[0], n[k], tm[k0] == 2, (tr.x0[i] + tr.x1[i]) / 2, (tr.y0[i] + tr.y1[i]) / 2, wl});
    }
    for (auto& b : bad) printf("%-32s %6d%s\n", b.first.c_str(), b.second.first, b.second.second.c_str());
    // number the nets
    map<int, u32> id; id[vcc] = 1; id[gnd] = 2; auto net = [&](int x) { return id.emplace(x, u32(id.size() + 1)).first->second; };
    for (auto& t : ts) { net(t.g); net(t.a); net(t.b); }
    size_t np = 0; for (auto& t : ts) np += t.p; printf("%zu transistors (%zu P), %zu nets\n", ts.size(), np, id.size());
    vector<uint64_t> area(id.size() + 1, 0);
    auto add = [&](const Lab& l, int o) { for (int i = 1; i <= l.n; i++) { auto f = id.find(u.find(o + i)); if (f != id.end()) area[f->second] += 2 * l.area[i]; } };
    add(df, 0); add(po, oP); add(m1, oM1); add(m2, oM2);
    { ofstream f(av[2], ios::binary); auto w = [&](auto v) { f.write((char*)&v, sizeof v); };
      f.write("NETL", 4); w(u32(1)); w(u32(id.size() + 1)); w(u32(ts.size())); w(u32(2)); w(u32(1)); w(uint8_t(1)); w(u32(0));
      for (size_t i = 0; i <= id.size(); i++) { w(uint8_t(i > 0)); w(uint8_t(0)); w(uint64_t(i < 3 ? 0 : area[i])); }
      for (auto& t : ts) { u32 a = net(t.a), b = net(t.b); if (a < 3) swap(a, b); w(u32(net(t.g))); w(a); w(b); w(uint8_t(t.p)); }
      w(u32(0)); f.write("GEOM", 4); for (auto& t : ts) w(t.wl); }
    // pads: large metal1 shapes at the edge; and a position table for naming nets
    { FILE* f = fopen(av[3], "w"); for (int i = 1; i <= m1.n; i++) if (m1.area[i] > 100000) { auto q = id.find(u.find(oM1 + i)); fprintf(f, "%d %d %d %d area %d net %u\n", m1.x0[i], m1.y0[i], m1.x1[i], m1.y1[i], m1.area[i], q == id.end() ? 0 : q->second); } fclose(f); }
    { FILE* f = fopen((dir + "/trans.txt").c_str(), "w"); for (auto& t : ts) fprintf(f, "%u %u %u %d %d %d\n", net(t.g), net(t.a), net(t.b), t.p, t.x, t.y); fclose(f); }
    { FILE* f = fopen((dir + "/m2single.txt").c_str(), "w"); for (int i = 1; i <= m2.n; i++) if (m2v[i] < 2) { auto q = id.find(u.find(oM2 + i)); fprintf(f, "%u vias %d box %d %d %d %d\n", q == id.end() ? 0 : q->second, m2v[i], m2.x0[i], m2.y0[i], m2.x1[i], m2.y1[i]); } fclose(f); }
    // net number per pixel for metal1/poly (used to attach the author's labels)
    for (int k = 0; k < 4; k++) { const Lab& l = k == 3 ? m2 : k == 0 ? m1 : k == 1 ? po : df; int o = k == 3 ? oM2 : k == 0 ? oM1 : k == 1 ? oP : 0; vector<u32> v(l.l.size());
      vector<u32> nm(l.n + 1, 0); for (int i = 1; i <= l.n; i++) { auto q = id.find(u.find(o + i)); nm[i] = q == id.end() ? 0 : q->second; }
      for (size_t i = 0; i < v.size(); i++) v[i] = nm[l.l[i]]; FILE* f = fopen((dir + (k == 3 ? "/net_m2.bin" : k == 0 ? "/net_m1.bin" : k == 1 ? "/net_po.bin" : "/net_df.bin")).c_str(), "wb"); fwrite(v.data(), 4, v.size(), f); fclose(f); }
}
