// Raw speed of both CPU cores on a small mixed loop with flat memory.
#include "../src/core/w65816.h"
#include "../src/core/spc700.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>
struct B { uint8_t* m; uint64_t n = 0; uint8_t read(uint32_t a) { n++; return m[a]; } void write(uint32_t a, uint8_t v) { n++; m[a] = v; } void idle() { n++; } };
template <class C> void run(const char* nm, C& c, B& b, double hz) { auto t = std::chrono::steady_clock::now(); long k = 0; for (; k < 200000000; k++) c.step(); double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); printf("%s: %.0f M instructions/s, %.0f M cycles/s, %.0f x real time\n", nm, k / s / 1e6, b.n / s / 1e6, b.n / s / hz); }
int main() {
    std::vector<uint8_t> m(1 << 24), r(1 << 16);
    const uint8_t p[] = {0xbd, 0, 0x10, 0x69, 0x34, 0x12, 0x9d, 0, 0x20, 0xe6, 0x10, 0xa5, 0x10, 0x29, 0xff, 0, 0xe8, 0xe8, 0xd0, 0xec, 0x80, 0xea}; memcpy(&m[0x8000], p, sizeof p);
    B b{m.data()}; snes::W65816<B> c(b); c.e = false; c.p = 4; c.pc = 0x8000; run("65C816", c, b, 3.58e6);
    const uint8_t q[] = {0xf5, 0, 0x10, 0x88, 0x21, 0xd5, 0, 0x20, 0xab, 0x10, 0xeb, 0x10, 0xcf, 0x3d, 0xd0, 0xf0, 0x2f, 0xee}; memcpy(&r[0x400], q, sizeof q);
    B d{r.data()}; snes::Spc700<B> s(d); s.pc = 0x400; run("SPC700", s, d, 1.024e6);
}
