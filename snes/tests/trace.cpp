// trace <rom> <frames>: every instruction address the first time it runs, with registers and beam position
#include "../src/core/snes.h"
#include <memory>
#include <unordered_set>
using namespace snes;
int main(int ac, char** av) {
    auto s = std::make_unique<Snes>(); if (ac < 3 || !s->load(av[1])) return 1; FILE* b = fopen("data/spc700.rom", "rb"); if (!b || fread(s->apu.bootRom, 1, 64, b) != 64) return 1; fclose(b); s->power(); std::unordered_set<uint32_t> seen; const uint64_t n = strtoull(av[2], 0, 10);
    while (s->frames < n) { auto& c = s->cpu; const uint32_t pc = c.pb << 16 | c.pc; if (seen.insert(pc).second) printf("f%llu v%d h%d %06x: %02x %02x %02x %02x a%04x x%04x y%04x d%04x db%02x p%02x\n", (unsigned long long)s->frames, s->vc, s->hc, pc, s->peek(pc), s->peek(pc + 1), s->peek(pc + 2), s->peek(pc + 3), c.a, c.x, c.y, c.d, c.db, c.p); s->step(); }
}
