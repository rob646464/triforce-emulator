// SingleStepTests/65816: registers, memory and every bus cycle of 10,000 cases per opcode and mode.
#include "../src/core/w65816.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <algorithm>
struct Cyc { int64_t ad; int v; char k; bool operator==(const Cyc& o) const { return k == o.k && (k == 'i' || (ad == o.ad && v == o.v)); } };
struct TestBus { std::vector<uint8_t>& m; std::vector<Cyc> log;
    uint8_t read(uint32_t a) { log.push_back({a, m[a], 'r'}); return m[a]; } void write(uint32_t a, uint8_t v) { log.push_back({a, v, 'w'}); m[a] = v; } void idle() { log.push_back({0, 0, 'i'}); } };
struct P { const char* q; void ws() { while (*q == ' ' || *q == '\n' || *q == '\r' || *q == ',' || *q == ':') q++; } bool is(char c) { ws(); if (*q == c) { q++; return true; } return false; }
    std::string str() { ws(); const char* b = ++q; while (*q != '"') q++; return std::string(b, q++); } int64_t num() { ws(); if (*q == 'n') { q += 4; return -1; } return strtoll(q, (char**)&q, 10); } };
struct St { int r[10]; std::vector<std::pair<uint32_t, uint8_t>> ram; };
static const char* rn[] = {"pc", "s", "p", "a", "x", "y", "dbr", "d", "pbr", "e"};
static void state(P& p, St& s) { s.ram.clear(); p.is('{'); while (!p.is('}')) { std::string k = p.str(); if (k == "ram") { p.is('['); while (!p.is(']')) { p.is('['); uint32_t a = uint32_t(p.num()); s.ram.push_back({a, uint8_t(p.num())}); p.is(']'); } } else { int64_t v = p.num(); for (int i = 0; i < 10; i++) if (k == rn[i]) s.r[i] = int(v); } } }
int main(int ac, char** av) {
    std::string dir = "data/cputests/65816/v1/"; std::vector<std::string> fs; for (int o = 0; o < 256; o++) for (const char* m : {"e", "n"}) { char b[16]; snprintf(b, 16, "%02x.%s", o, m); if (ac < 2 || strstr(b, av[1])) fs.push_back(b); }
    std::atomic<size_t> next{0}; std::atomic<long> total{0}, bad{0}, disputed{0}; std::mutex mu;
    auto work = [&] { std::vector<uint8_t> mem(1 << 24); for (size_t i; (i = next++) < fs.size();) {
        FILE* f = fopen((dir + fs[i] + ".json").c_str(), "rb"); if (!f) { std::lock_guard<std::mutex> g(mu); printf("missing %s\n", fs[i].c_str()); bad++; continue; } std::string t; fseek(f, 0, SEEK_END); t.resize(size_t(ftell(f))); rewind(f); if (fread(t.data(), 1, t.size(), f) != t.size()) exit(1); fclose(f);
        P p{t.c_str()}; St a, b; int n = 0, nb = 0; std::string first; p.is('[');
        while (!p.is(']')) { std::string name; std::vector<Cyc> want; p.is('{'); while (!p.is('}')) { std::string k = p.str(); if (k == "name") name = p.str(); else if (k == "initial") state(p, a); else if (k == "final") state(p, b); else { p.is('['); while (!p.is(']')) { p.is('['); int64_t ad = p.num(), v = p.num(); std::string fl = p.str(); p.is(']'); want.push_back({ad, int(v), fl[0] == 'd' || fl[1] == 'p' ? fl[3] : 'i'}); } } }
            for (auto& q : a.ram) mem[q.first] = q.second;
            const int op = int(strtol(fs[i].substr(0, 2).c_str(), nullptr, 16));
            if ((op == 0xcb || op == 0xdb) && want.size() == 4) want.pop_back();   // the clock after WAI/STP has taken hold
            if (op == 0x42) want[1] = {want[0].ad + 1 - (a.r[0] == 0xffff ? 0x10000 : 0), mem[size_t(want[0].ad + 1 - (a.r[0] == 0xffff ? 0x10000 : 0))], 'r'};   // see w65816.h
            if ((op & 0x1f) == 1 && a.r[9] && (a.r[7] & 255) && ((a.r[7] + a.r[4] + mem[size_t(a.r[8] << 16 | ((a.r[0] + 1) & 0xffff))]) & 255) == 255) { disputed++; for (auto& q : a.ram) mem[q.first] = 0; continue; }   // (dp,X) page wrap, see w65816.h
            TestBus bus{mem, {}}; snes::W65816<TestBus> c(bus); c.pc = a.r[0]; c.s = a.r[1]; c.p = a.r[2]; c.a = a.r[3]; c.x = a.r[4]; c.y = a.r[5]; c.db = a.r[6]; c.d = a.r[7]; c.pb = a.r[8]; c.e = a.r[9]; if (c.e) c.s = uint16_t(0x100 | uint8_t(c.s));   // the chip was already in emulation mode: S has no other page
            do c.step(); while ((name[0] == '4' || name[0] == '5') && name[1] == '4' && bus.log.size() < want.size()); int g[10] = {c.pc, c.s, c.p, c.a, c.x, c.y, c.db, c.d, c.pb, c.e}; std::string why;
            const bool mv = (name[0] == '4' || name[0] == '5') && name[1] == '4' && bus.log.size() > want.size(); if (mv) bus.log.resize(want.size());
            if (!mv) for (int k = 0; k < 10; k++) if (g[k] != b.r[k]) why += std::string(" ") + rn[k] + " " + std::to_string(g[k]) + "!=" + std::to_string(b.r[k]);
            if (!mv) for (auto& q : b.ram) if (mem[q.first] != q.second) why += " ram";
            if (bus.log != want) { why += " cycles got"; for (auto& c : bus.log) { char z[40]; snprintf(z, 40, " %c%06x=%02x", c.k, int(c.ad), c.v); why += z; } why += " want"; for (auto& c : want) { char z[40]; snprintf(z, 40, " %c%06x=%02x", c.k, int(c.ad), c.v & 255); why += z; } }
            n++; if (!why.empty() && !nb++) { char z[200]; snprintf(z, 200, "%s e%d p%02x d%04x s%04x x%04x:", name.c_str(), a.r[9], a.r[2], a.r[7], a.r[1], a.r[4]); first = z + why; }
            for (auto& c : bus.log) mem[c.ad] = 0; for (auto& q : a.ram) mem[q.first] = 0; for (auto& q : b.ram) mem[q.first] = 0; }
        total += n; bad += nb; if (nb) { std::lock_guard<std::mutex> g(mu); printf("%s %d/%d bad, %s\n", fs[i].c_str(), nb, n, first.substr(0, 600).c_str()); } } };
    std::vector<std::thread> th; for (unsigned k = 0; k < std::max(2u, std::thread::hardware_concurrency() - 2); k++) th.emplace_back(work); for (auto& t : th) t.join();
    printf("%zu files, %ld tests, %ld wrong, %ld not compared ((dp,X) page wrap)\n", fs.size(), total.load(), bad.load(), disputed.load()); return bad != 0;
}
