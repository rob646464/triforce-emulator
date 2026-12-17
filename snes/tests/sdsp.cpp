// Self-made checks of the S-DSP against its documented behaviour. NOT a comparison with hardware:
// expected values come from public documentation, worked out here separately from sdsp.h.
#define private public
#include "../src/core/sdsp.h"
#undef private
#include <cstdio>
#include <vector>
#include <cstdlib>
#include <new>
using namespace snes;
static int bad = 0, total = 0; static void check(const char* n, long got, long want) { total++; if (got != want) bad++; printf("%-46s got %6ld want %6ld %s\n", n, got, want, got == want ? "ok" : "WRONG"); }
static uint8_t ram[65536];
static void sample(Sdsp& d) { while (!d.step()) {} }
static void base(Sdsp& d) { memset(ram, 0, sizeof ram); d.~Sdsp(); new (&d) Sdsp(ram); d.write(0x6c, 0x20); d.write(0x0c, 127); d.write(0x1c, 127); d.write(0x5d, 2); d.write(0x7d, 0); d.write(0x6d, 0x80); }
static void dir(int n, int a, int l) { ram[0x200 + n * 4] = uint8_t(a); ram[0x201 + n * 4] = uint8_t(a >> 8); ram[0x202 + n * 4] = uint8_t(l); ram[0x203 + n * 4] = uint8_t(l >> 8); }
int main() {
    Sdsp d(ram); const auto* g = Sdsp::gauss();
    { static const int head[96] = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,2,2,2,3,3,3,3,3,4,4,4,4,4,5,5,5,5,6,6,6,6,7,7,7,8,8,8,9,9,9,10,10,10,11,11,11,12,12,13,13,14,14,15,15,15,16,16,17,17,18,19,19,20,20,21,21,22,23,23,24,24,25,26,27,27}; int e = 0; for (int i = 0; i < 96; i++) e += g[i] != head[i]; check("interpolation table, first 96 entries wrong", e, 0); check("interpolation table, last entry", g[511], 1305); }
    // --- attack/gain times in samples (documented: linear up at rate 31 = 64 steps of 32; 2 samples per step at rate 30, ...)
    static const int per[32] = {0, 2048, 1536, 1280, 1024, 768, 640, 512, 384, 320, 256, 192, 160, 128, 96, 80, 64, 48, 40, 32, 24, 20, 16, 12, 10, 8, 6, 5, 4, 3, 2, 1};
    int rateBad = 0; for (int rt = 1; rt < 32; rt++) { base(d); dir(0, 0x300, 0x300); ram[0x300] = 0x02 | 0x01; d.write(5, 0); d.write(7, uint8_t(0xc0 | rt)); d.write(0x4c, 1); int prev = 0, last = -1, ok = 0, n = 0; for (int i = 0; i < per[rt] * 8 + 40; i++) { sample(d); const int e = d.voice[0].env; if (e != prev) { if (last >= 0) { n++; ok += i - last == per[rt] && e - prev == 32; } last = i; prev = e; } if (n == 5) break; } if (n != 5 || ok != 5) { rateBad++; printf("  rate %d: %d steps %d right\n", rt, n, ok); } } check("gain rates with a wrong period or step", rateBad, 0);
    // exponential decrease from 0x7ff, written out from the formula
    { base(d); dir(0, 0x300, 0x300); ram[0x300] = 3; d.write(5, 0); d.write(7, 0x7f); d.write(0x4c, 1); for (int i = 0; i < 30; i++) sample(d); check("direct gain 7f", d.voice[0].env, 0x7f0); d.write(7, 0xbf); int e = 0x7f0, w = 0; sample(d); if (d.voice[0].env != 0x7f0) e = d.voice[0].env; for (int i = 0; i < 1500; i++) { sample(d); e = e > 0 ? e - 1 - ((e - 1) >> 8) : 0; w += d.voice[0].env != e; } check("exponential decrease, wrong samples", w, 0); }
    // key off: 8 per sample -> 0x7f0 down to 0 in 254 samples
    { base(d); dir(0, 0x300, 0x300); ram[0x300] = 3; d.write(7, 0x7f); d.write(0x4c, 1); for (int i = 0; i < 30; i++) sample(d); d.write(0x5c, 1); int n = 0, seen = 0; for (int i = 0; i < 400; i++) { const int b = d.voice[0].env; sample(d); if (d.voice[0].env < b) { seen++; n += b - d.voice[0].env == 8; } } check("release steps of 8", n, 254); check("release steps in all", seen, 254); }
    // noise: 15-bit shift register, full period
    { base(d); d.write(0x6c, 0x3f); sample(d); const int st = d.noise; long n = 0; do { sample(d); n++; } while (d.noise != st && n < 70000); check("noise period in samples", n, 32767); }
    // BRR: random blocks through all shifts and filters against a separate decoder in plain arithmetic
    { int w = 0, n = 0; srand(5); for (int t = 0; t < 400; t++) { base(d); dir(0, 0x300, 0x300); std::vector<int> want; int p1 = 0, p2 = 0; for (int b = 0; b < 6; b++) { const int sh = rand() % 16, f = b ? rand() % 4 : 0, h = sh << 4 | f << 2; ram[0x300 + b * 9] = uint8_t(h); for (int i = 0; i < 8; i++) { const int v = rand() & 255; ram[0x301 + b * 9 + i] = uint8_t(v); for (int k : {v >> 4, v & 15}) { int s = k > 7 ? k - 16 : k; s = sh < 13 ? (s * (1 << sh)) >> 1 : s < 0 ? -2048 : 0; const int a = p1 >> 0, c = p2 >> 0; // a, c: 15-bit samples doubled
                    const int A = a / 2 * 1, C = c >> 1; if (f == 1) s += A + ((-A) >> 4); else if (f == 2) s += A * 2 + ((-A * 3) >> 5) - C + (C >> 4); else if (f == 3) s += A * 2 + ((-A * 13) >> 6) - C + ((C * 3) >> 4); s = s > 32767 ? 32767 : s < -32768 ? -32768 : s; s = int16_t(s * 2); want.push_back(s); p2 = p1; p1 = s; } } }
            d.write(7, 0x7f); d.write(2, 0); d.write(3, 0x10); d.write(0x4c, 1); std::vector<int> got; int lp = -1; for (int i = 0; i < 110; i++) { sample(d); auto& v = d.voice[0]; if (v.konDelay) { got.clear(); lp = -1; } (void)lp; } // count decoded samples by replaying decode()
            d.voice[0].bufPos = 0; memset(d.voice[0].buf, 0, sizeof d.voice[0].buf); size_t q = 0; for (int b = 0; b < 6; b++) for (int o = 1; o < 9; o += 2) { auto& v = d.voice[0]; v.brrAddr = 0x300 + b * 9; v.brrOff = o; d.tHead = ram[v.brrAddr]; d.tBrr = ram[v.brrAddr + o]; const int at = v.bufPos; d.decode(v); for (int i = 0; i < 4; i++) { n++; w += v.buf[at + i] != want[q++]; } } } printf("  (%d samples)\n", n); check("decoded samples wrong", w, 0); }
    // echo: an impulse comes back after EDL*512 samples, once per round, scaled by feedback
    for (int tap : {0, 7}) for (int edl : {1, 3, 15}) { base(d); d.write(0x7d, uint8_t(edl)); d.write(0x6c, 0); d.write(tap * 16 + 15, 0x7f); d.write(0x2c, 127); d.write(0x3c, 127); d.write(0x0d, 0x40); for (int i = 0; i < 16384; i++) sample(d); for (int i = 0; i < 65536; i++) ram[i] = 0; const int at = 0x8000 + (d.echoOff + 64) % d.echoLen; ram[at] = 0; ram[at + 1] = 0x40; std::vector<int> hit; for (int i = 0; i < edl * 512 * 2 + 40; i++) { sample(d); if (abs(d.outL) > 500) hit.push_back(i); } char nm[60]; snprintf(nm, 60, "echo spacing, EDL %d, filter tap %d", edl, tap); check(nm, hit.size() > 1 ? hit[1] - hit[0] : -1, edl * 512 + 7 - tap); }
    // key on: documented, the first sample is heard after 5 silent ones; ENDX cleared at key on, set at the block's end
    { base(d); dir(0, 0x300, 0x300); ram[0x300] = 0xc3; memset(ram + 0x301, 0x77, 8); d.write(0, 127); d.write(1, 127); d.write(7, 0x7f); d.write(3, 0x10); for (int i = 0; i < 8; i++) sample(d); d.write(0x4c, 1); int first = -1, kon = -1; for (int i = 0; i < 60; i++) { sample(d); if (kon < 0 && d.voice[0].konDelay == 5) kon = i; if (kon < 0 && d.voice[0].konDelay) kon = i - 1; if (first < 0 && d.outL) first = i; } printf("  key-on seen at %d, sound at %d\n", kon, first); check("ENDX after the block", d.read(0x7c) & 1, 1); }
    printf("%d of %d checks wrong\n", bad, total); return bad != 0;
}
