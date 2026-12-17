// The line renderer (src/core/ppu.h) against the dot-by-dot renderer it replaced (tests/ref/ppu_dot.h),
// which was compared with the chips' netlists. Random scenes with register writes in mid line.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <initializer_list>
#include <random>
#include <memory>
#include "ref/ppu_dot.h"
#include "../src/core/ppu.h"
int main(int ac, char** av) {
    const int from = ac > 1 ? atoi(av[1]) : 0, n = ac > 2 ? atoi(av[2]) : 2000; long bad = 0, colours[4] = {}; long modes[8] = {}, hires = 0, math = 0, mosaic = 0, window = 0, mid = 0, dcol = 0;
    for (int seed = from; seed < from + n; seed++) {
        std::mt19937 g(seed); auto a = std::make_unique<ref::Ppu>(); auto b = std::make_unique<snes::Ppu>(); auto R = [&](int k) { return int(g() % unsigned(k)); };
        auto wr = [&](int r, int d) { a->write(r, uint8_t(d)); b->write(r, uint8_t(d)); }; a->reset(); b->reset();
        const int dense = R(4); for (int i = 0; i < 0x8000; i++) { uint16_t q = uint16_t(g()); if (dense == 1 && i & 0x1000) q &= uint16_t(g()); if (dense == 2 && R(3)) q = 0; if (dense == 3) q &= 0x3fff; a->vram[i] = b->vram[i] = q; } for (int i = 0; i < 256; i++) a->cgram[i] = b->cgram[i] = uint16_t(g() & 0x7fff); for (int i = 0; i < 544; i++) a->oam[i] = b->oam[i] = uint8_t(g());
        const int mode = R(8); modes[mode]++; const bool win = R(2), mth = R(3), mos = !R(3), chg = R(2); a->pal = b->pal = R(2);
        auto reg = [&](int r) { switch (r) {
            case 0: return R(4) ? 15 : R(20) ? R(16) : 0x80 | R(16); case 1: return R(256); case 5: return mode | (R(16) << 4) | (R(2) << 3); case 6: return mos ? R(256) : 0; case 0x1a: return R(4) | (R(4) << 6); case 0x2c: return R(3) ? 31 : R(32); case 0x2d: return R(32);
            case 0x23: case 0x24: case 0x25: return win ? R(256) : 0; case 0x2e: case 0x2f: return win ? R(32) : 0; case 0x30: return (win ? R(16) << 4 : 0) | R(4); case 0x31: return mth ? R(256) : 0; case 0x33: return (R(5) ? 0 : 1) | (R(4) ? 0 : 2) | (R(4) ? 0 : 4) | (R(3) ? 0 : 8) | (R(2) << 6); default: return R(256); } };
        for (int r = 0; r < 0x34; r++) if (r < 0x15 || r > 0x22 || r == 0x1a) wr(r, reg(r)); for (int k = 0x0d; k < 0x15; k++) wr(k, R(256)); for (int k = 0x1b; k < 0x21; k++) { wr(k, R(256)); wr(k, R(5) ? R(4) - 2 : R(256)); } for (int i = 0; i < 3; i++) wr(0x32, R(256));
        hires += mode == 5 || mode == 6 || (a->r[0x33] & 8); math += mth; mosaic += mos; window += win; mid += chg; dcol += a->r[0x30] & 1;
        a->field = b->field = R(2);
        for (int v = 0; v < 40; v++) { const int line = v ? v + (seed % 5) * 44 : 0; a->v = b->v = line; a->lineStart(); b->lineStart();
            if (chg) for (int k = R(4), x = 0; k > 0; k--) { x += R(120); a->drawTo(x); b->drawTo(x); int r = R(0x34); if (r >= 0x16 && r <= 0x19) r = 0x2c; wr(r, reg(r)); if (r == 0x22) wr(r, R(128)); }
            a->lineEnd(); b->lineEnd(); }
        if (a->frame != b->frame) { if (bad++ < 5) { size_t i = 0; long c = 0; for (size_t k = 0; k < a->frame.size(); k++) if (a->frame[k] != b->frame[k]) { if (!c) i = k; c++; } printf("seed %d mode %d: %ld dots differ, first line %zu half dot %zu: %04x %04x  r33 %02x r30 %02x r31 %02x r6 %02x\n", seed, mode, c, i / 1024 + 1, i % 512, a->frame[i], b->frame[i], a->r[0x33], a->r[0x30], a->r[0x31], a->r[6]); } }
        int distinct = 0; std::vector<uint8_t> seen(32768); for (uint16_t c : a->frame) if (!seen[c]) { seen[c] = 1; distinct++; } colours[distinct < 3 ? 0 : distinct < 50 ? 1 : distinct < 1000 ? 2 : 3]++;
    }
    printf("%d scenes, %ld differ | modes", n, bad); for (long m : modes) printf(" %ld", m); printf(" | hi-res %ld math %ld mosaic %ld windows %ld mid-line %ld direct %ld | pictures with <3 / <50 / <1000 / more colours: %ld %ld %ld %ld\n", hires, math, mosaic, window, mid, dcol, colours[0], colours[1], colours[2], colours[3]); return bad != 0;
}
