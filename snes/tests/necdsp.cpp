// DSP-1B program on the simulated chip against the function-level version: random commands, byte for byte.
#include "../src/core/necdsp.h"
#include "../src/core/dsp.h"
#include <cstdio>
#include <cstdlib>
#include <string>
using namespace snes;
int main(int ac, char** av) {
    FILE* q = fopen(av[1], "rb"); std::vector<uint8_t> fw(8192); if (!q || fread(fw.data(), 1, 8192, q) != 8192) { puts("no firmware"); return 1; } fclose(q);
    NecDsp d(fw, 7600000, false, false, false); Dsp1 h(false, false); d.power(); h.power(); int64_t t = 0; long bad = 0, n = 0; long badC[64] = {}, nC[64] = {};
    auto wait = [&] { int g = 0; do { t += 20; d.runTo(t); } while (!(d.read(0x20c000, 0) & 0x80) && ++g < 200000); if (g >= 200000) { printf("stuck pc %03x\n", d.pc); exit(1); } };
    auto wr = [&](uint8_t v) { wait(); d.write(0x208000, v); h.write(0x208000, v); }; auto rd = [&] { wait(); const int a = d.read(0x208000, 0), b = h.read(0x208000, 0); return a << 8 | b; };
    srand(1); static const int rw[16] = {1, 1, 4, 3, 2, 0, 3, 1, 2, 3, 0, 3, 2, 3, 2, 1}; const int N = ac > 2 ? atoi(av[2]) : 100000;
    auto send = [&](int c, std::string* in) { wr(uint8_t(c)); const int w = Dsp1::words(uint8_t(c)); for (int k = 0; k < w; k++) { int v = (rand() << 8 ^ rand()) & 0xffff; if (rand() & 1) v = int16_t(v) >> (rand() % 10); char b[8]; snprintf(b, 8, " %04x", v & 0xffff); if (in) *in += b; wr(uint8_t(v)); wr(uint8_t(v >> 8)); } };
    for (int i = 0; i < N; i++) {
        int c = rand() & 63; const int lo = c & 15; if (lo == 10 || lo == 15 || lo == 7) continue; int out = rw[lo]; if (lo == 1 || lo == 5) continue; if (lo == 8) out = c == 8 ? 2 : 1; if (lo == 12) out = c & 16 ? 3 : 2; if (lo == 4) out = c & 16 ? 3 : 2;
        d.power(); h.power(); t = 0; std::string in;
        if (lo == 3 || lo == 9 || lo == 11 || lo == 13) { send((c & 0x30) == 0x30 ? 1 : (c & 0x30) | 1, &in); in += " |"; } if (lo == 6 || lo == 14) { send(2, &in); for (int k = 0; k < 4; k++) if (const int a = rd(), b = rd(); (a >> 8) != (a & 255) || (b >> 8) != (b & 255)) in += " *"; in += " |"; }
        send(c, &in);
        std::string o; bool x = false; for (int k = 0; k < out; k++) { const int a = rd(), b = rd(); const int p = (a >> 8) | (b >> 8) << 8, r = (a & 255) | (b & 255) << 8; x |= p != r; char s[16]; snprintf(s, 16, " %04x/%04x", p, r); o += s; }
        n++; nC[c]++; if (x) { if (!badC[c]++) printf("cmd %02x in%s chip/function%s\n", c, in.c_str(), o.c_str()); bad++; }
    }
    printf("%ld commands, %ld differ\n", n, bad); for (int i = 0; i < 64; i++) if (badC[i]) printf("  %02x: %ld of %ld\n", i, badC[i], nC[i]);
}
