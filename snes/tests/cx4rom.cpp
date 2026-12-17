// cx4rom <CX4 dump>: the computed constant table against the dumped one
#include "../src/core/snes.h"
#include <memory>
int main(int, char** av) { auto d = snes::Cart::file(av[1]); std::vector<uint8_t> r(0x100000); auto c = std::make_unique<snes::Cx4>(r); printf("dump %zu bytes\n", d.size()); if (d.size() < 3072) return 1; int bad = 0; for (int i = 0; i < 1024; i++) { const uint32_t w = d[i * 3] | d[i * 3 + 1] << 8 | d[i * 3 + 2] << 16; if (w != c->table[i]) { if (bad++ < 12) printf("%03x computed %06x dumped %06x\n", i, c->table[i], w); } } printf("%d of 1024 differ\n", bad); }
