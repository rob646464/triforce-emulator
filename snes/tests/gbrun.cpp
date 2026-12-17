// gbrun <boot rom> <game> <frames> <out.bmp> [frame:buttons(hex, A B Sel St R L U D from bit 0)[:hold] ...]   the Game Boy alone
#include "../src/core/gb.h"
#include <cstdio>
#include <cstdlib>
#include <memory>
using namespace snes;
struct H { GameBoy<H> gb{*this}; uint8_t fb[144][160] = {}; int x = 0, y = 0; long frames = 0; int keys = 0; void pixel(int c) { if (y < 144 && x < 160) fb[y][x] = uint8_t(c); x++; } void hreset() { x = 0; y++; } void vreset() { if (y >= 143) frames++; x = y = 0; } void pins(bool, bool) {} void sound() {}
    uint8_t joy() const { int r = 15; if (!(gb.p1 & 0x20)) r &= ~keys; if (!(gb.p1 & 0x10)) r &= ~(keys >> 4); return uint8_t(r & 15); } };
int main(int ac, char** av) {
    auto h = std::make_unique<H>(); auto rd = [](const char* f) { std::vector<uint8_t> v; FILE* q = fopen(f, "rb"); if (!q) return v; fseek(q, 0, SEEK_END); v.resize(size_t(ftell(q))); rewind(q); fread(v.data(), 1, v.size(), q); fclose(q); return v; };
    auto b = rd(av[1]); memcpy(h->gb.boot, b.data(), 256); if (!h->gb.cart.load(rd(av[2]))) { puts("cannot load"); return 1; } h->gb.power(); const long n = atol(av[3]);
    while (h->gb.t < n * 70224) { const long f = long(h->gb.t / 70224); h->keys = 0; for (int i = 5; i < ac; i++) { int a, k, d = 6; sscanf(av[i], "%d:%x:%d", &a, &k, &d); if (f >= a && f < a + d) h->keys |= k; } h->gb.step(); }
    FILE* o = fopen(av[4], "wb"); const int sz = 160 * 144 * 3; uint8_t hd[54] = {'B', 'M'}; auto p4 = [&](int a, int v) { memcpy(hd + a, &v, 4); }; p4(2, 54 + sz); p4(10, 54); p4(14, 40); p4(18, 160); p4(22, -144); p4(26, 1 | 24 << 16); fwrite(hd, 1, 54, o); for (auto& r : h->fb) for (uint8_t c : r) { const uint8_t v = uint8_t(255 - c * 85); fputc(v, o); fputc(v, o); fputc(v, o); } fclose(o); printf("pc %04x frames %ld locked %d\n", h->gb.pc, h->frames, h->gb.locked);
}
