// SingleStepTests/spc700: registers, memory and every bus cycle of 1,000 cases per opcode.
#include "../src/core/spc700.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <algorithm>
struct Cyc { int64_t ad; int v; char k; bool operator==(const Cyc& o) const { return k == o.k && (k == 'i' || (ad == o.ad && (v == o.v || v == -1 || o.v == -1)))   /* -1: the test leaves the dropped byte open */; } };
struct TestBus { std::vector<uint8_t>& m; std::vector<Cyc> log;
    uint8_t read(uint32_t a) { log.push_back({a, m[a], 'r'}); return m[a]; } void write(uint32_t a, uint8_t v) { log.push_back({a, v, 'w'}); m[a] = v; } void idle() { log.push_back({0, 0, 'i'}); } };
struct P { const char* q; void ws() { while (*q == ' ' || *q == '\n' || *q == '\r' || *q == ',' || *q == ':') q++; } bool is(char c) { ws(); if (*q == c) { q++; return true; } return false; }
    std::string str() { ws(); const char* b = ++q; while (*q != '"') q++; return std::string(b, q++); } int64_t num() { ws(); if (*q == 'n') { q += 4; return -1; } return strtoll(q, (char**)&q, 10); } };
struct St { int r[10]; std::vector<std::pair<uint32_t, uint8_t>> ram; };
static const char* rn[] = {"pc", "a", "x", "y", "sp", "psw"};
static void state(P& p, St& s) { s.ram.clear(); p.is('{'); while (!p.is('}')) { std::string k = p.str(); if (k == "ram") { p.is('['); while (!p.is(']')) { p.is('['); uint32_t a = uint32_t(p.num()); s.ram.push_back({a, uint8_t(p.num())}); p.is(']'); } } else { int64_t v = p.num(); for (int i = 0; i < 6; i++) if (k == rn[i]) s.r[i] = int(v); } } }
int main(int ac, char** av) {
    std::string dir = "data/cputests/spc700/v1/"; std::vector<std::string> fs; for (int o = 0; o < 256; o++) { char b[16]; snprintf(b, 16, "%02x", o); if (ac < 2 || strstr(b, av[1])) fs.push_back(b); }
    std::atomic<size_t> next{0}; std::atomic<long> total{0}, bad{0}; std::mutex mu;
    auto work = [&] { std::vector<uint8_t> mem(1 << 16); for (size_t i; (i = next++) < fs.size();) {
        FILE* f = fopen((dir + fs[i] + ".json").c_str(), "rb"); if (!f) { std::lock_guard<std::mutex> g(mu); printf("missing %s\n", fs[i].c_str()); bad++; continue; } std::string t; fseek(f, 0, SEEK_END); t.resize(size_t(ftell(f))); rewind(f); if (fread(t.data(), 1, t.size(), f) != t.size()) exit(1); fclose(f);
        P p{t.c_str()}; St a, b; int n = 0, nb = 0; std::string first; p.is('[');
        while (!p.is(']')) { std::string name; std::vector<Cyc> want; p.is('{'); while (!p.is('}')) { std::string k = p.str(); if (k == "name") name = p.str(); else if (k == "initial") state(p, a); else if (k == "final") state(p, b); else { p.is('['); while (!p.is(']')) { p.is('['); int64_t ad = p.num(), v = p.num(); std::string fl = p.str(); p.is(']'); want.push_back({ad, int(v), fl[0] == 'w' && fl[1] == 'a' ? 'i' : fl[0]}); } } }
            for (auto& q : a.ram) mem[q.first] = q.second;
            TestBus bus{mem, {}}; snes::Spc700<TestBus> c(bus); c.pc = a.r[0]; c.a = a.r[1]; c.x = a.r[2]; c.y = a.r[3]; c.sp = a.r[4]; c.psw = a.r[5]; do c.step(); while (c.stopped && bus.log.size() < want.size()); int g[6] = {c.pc, c.a, c.x, c.y, c.sp, c.psw}; std::string why;
            for (int k = 0; k < 6; k++) if (g[k] != b.r[k]) why += std::string(" ") + rn[k] + " " + std::to_string(g[k]) + "!=" + std::to_string(b.r[k]);
            for (auto& q : b.ram) if (mem[q.first] != q.second) why += " ram";
            if (bus.log != want) { why += " cycles got"; for (auto& c : bus.log) { char z[40]; snprintf(z, 40, " %c%06x=%02x", c.k, int(c.ad), c.v); why += z; } why += " want"; for (auto& c : want) { char z[40]; snprintf(z, 40, " %c%06x=%02x", c.k, int(c.ad), c.v & 255); why += z; } }
            n++; if (!why.empty() && !nb++) { char z[200]; snprintf(z, 200, "%s a%02x x%02x y%02x sp%02x psw%02x:", name.c_str(), a.r[1], a.r[2], a.r[3], a.r[4], a.r[5]); first = z + why; }
            for (auto& c : bus.log) mem[c.ad] = 0; for (auto& q : a.ram) mem[q.first] = 0; for (auto& q : b.ram) mem[q.first] = 0; }
        total += n; bad += nb; if (nb) { std::lock_guard<std::mutex> g(mu); printf("%s %d/%d bad, %s\n", fs[i].c_str(), nb, n, first.substr(0, 600).c_str()); } } };
    std::vector<std::thread> th; for (unsigned k = 0; k < std::max(2u, std::thread::hardware_concurrency() - 2); k++) th.emplace_back(work); for (auto& t : th) t.join();
    printf("%zu files, %ld tests, %ld wrong\n", fs.size(), total.load(), bad.load()); return bad != 0;
}
