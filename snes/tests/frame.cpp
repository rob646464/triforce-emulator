// Draw a mode 1 frame (three scrolled backgrounds, 128 sprites) on the simulated
// PPU1 + PPU2 and compare every pixel with a plain software rendering of the same scene.
#include "../src/switch/snes_video_board.h"
#include <chrono>
#include <cstring>
#include <algorithm>
using namespace sw;
static uint32_t rs = 12345; static uint32_t rnd() { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static uint16_t vr[0x8000], pal[256]; static uint8_t oam[544];
static int raw[262][341];
static const int BG3PRIO = 1, HO[3] = {37, 301, 5}, VO[3] = {11, 500, 130}, MAP[3] = {0x0000, 0x0400, 0x0800}, CHR[3] = {0x1000, 0x2000, 0x4000}, OBJ = 0x6000;
static int tilepx(int base, int t, int bpp, int x, int y) { int a = (base + t * bpp * 4 + y) & 0x7fff, c = 0; for (int p = 0; p < bpp; p++) c |= ((vr[(a + (p >> 1) * 8) & 0x7fff] >> (p & 1 ? 15 : 7) - x) & 1) << p; return c; }
static int TM = 0x17;
static int expect(int V, int X) {
    int bg[3], pr[3];
    for (int b = 0; b < 3; b++) { int bpp = b == 2 ? 2 : 4, x = (X + HO[b]) & 255, y = (V + VO[b]) & 255; uint16_t m = vr[MAP[b] + (y >> 3) * 32 + (x >> 3)];
        int c = tilepx(CHR[b], m & 1023, bpp, (m & 0x4000) ? 7 - (x & 7) : x & 7, (m & 0x8000) ? 7 - (y & 7) : y & 7); pr[b] = m >> 13 & 1; bg[b] = c ? (m >> 10 & 7) * (1 << bpp) + c : 0; if (!(TM >> b & 1)) bg[b] = 0; }
    int oc = 0, op = -1, cnt = 0; (void)cnt;
    for (int i = 0; i < 128 && !oc && (TM & 16); i++) { const uint8_t* o = oam + i * 4; int h = oam[512 + i / 4] >> (i & 3) * 2, sz = h & 2 ? 16 : 8, x = o[0] - (h & 1) * 256, dy = (V - 1 - o[1]) & 255 /* nesdev, bsnes: Y = 0 starts on the first visible line */, dx = X - x;
        if (dx < 0 || dx >= sz || dy >= sz) continue; if (o[3] & 0x40) dx = sz - 1 - dx; if (o[3] & 0x80) dy = sz - 1 - dy;
        int t = o[2], tx = (t + (dx >> 3)) & 15, ty = (t >> 4) + (dy >> 3) & 15, c = tilepx(OBJ + (o[3] & 1) * 0x1000, ty * 16 + tx, 4, dx & 7, dy & 7); if (c) { oc = 128 + (o[3] >> 1 & 7) * 16 + c; op = o[3] >> 4 & 3; } }
    if (BG3PRIO && bg[2] && pr[2]) return bg[2]; if (op == 3) return oc; if (bg[0] && pr[0]) return bg[0]; if (bg[1] && pr[1]) return bg[1]; if (op == 2) return oc;
    if (bg[0]) return bg[0]; if (bg[1]) return bg[1]; if (op == 1) return oc; if (op == 0) return oc; return bg[2];
}
static void bmp(const char* f, int w, int h, int (*px)(int, int)) {
    FILE* o = fopen(f, "wb"); int sz = w * h * 3; uint8_t hd[54] = {'B', 'M'}; auto p4 = [&](int a, int v) { memcpy(hd + a, &v, 4); }; p4(2, 54 + sz); p4(10, 54); p4(14, 40); p4(18, w); p4(22, -h); p4(26, 1 | 24 << 16); fwrite(hd, 1, 54, o);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { int c = px(x, y); uint8_t b[3] = {uint8_t((c >> 10 & 31) * 255 / 31), uint8_t((c >> 5 & 31) * 255 / 31), uint8_t((c & 31) * 255 / 31)}; fwrite(b, 1, 3, o); } fclose(o);
}
int main(int ac, char** av) {
    const int lines = ac > 1 ? atoi(av[1]) : 224; const bool replay = ac > 2 && av[2][0] == 'r'; if (ac > 3) TM = strtol(av[3], 0, 16); int first = 1; auto t0 = std::chrono::steady_clock::now();
    for (int i = 0x1000; i < 0x8000; i++) { uint32_t r = rnd(); vr[i] = uint16_t(r & (rnd() | (i & 8 ? 0x3c3c : 0x7e7e))); if (!(rnd() & 3)) vr[i] &= 0x0f0f; }
    for (int i = 0; i < 0x0c00; i++) vr[i] = uint16_t(rnd()) & (i < 0x800 ? 0xfcff : 0xffff); // tiles 0..255 for BG1/2
    for (int i = 0; i < 256; i++) pal[i] = rnd() & 0x7fff;
    for (int i = 0; i < 128; i++) { oam[i * 4] = rnd(); oam[i * 4 + 1] = uint8_t((i * 7) % 224); oam[i * 4 + 2] = rnd(); oam[i * 4 + 3] = rnd(); } for (int i = 512; i < 544; i++) oam[i] = rnd() & 0xaa;
    if (!replay) { VideoBoard b;
    for (int i = 0; i < 0x8000; i++) { b.vram[0][i] = vr[i] & 255; b.vram[1][i] = vr[i] >> 8; }
    b.idle = 2; b.write(0x00, 0x80); for (int r = 1; r < 0x34; r++) if (r != 4 && r != 0x18 && r != 0x19 && r != 0x22 && (r < 0x0d || r > 0x14)) b.write(r, 0);
    b.write(0x30, 0); b.write(0x31, 0); b.write(0x32, 0xe0); b.write(0x33, 0);
    b.write(0x01, OBJ >> 13); b.write(0x05, 1 | BG3PRIO << 3); for (int i = 0; i < 3; i++) b.write(0x07 + i, MAP[i] >> 8); b.write(0x0b, CHR[0] >> 12 | CHR[1] >> 8); b.write(0x0c, CHR[2] >> 12);
    for (int i = 0; i < 3; i++) { b.write(0x0d + 2 * i, HO[i]); b.write(0x0d + 2 * i, HO[i] >> 8); b.write(0x0e + 2 * i, VO[i]); b.write(0x0e + 2 * i, VO[i] >> 8); }
    b.write(0x21, 0); for (int i = 0; i < 256; i++) { b.write(0x22, pal[i]); b.write(0x22, pal[i] >> 8); }
    b.write(0x02, 0); b.write(0x03, 0); for (int i = 0; i < 544; i++) b.write(0x04, oam[i]); b.write(0x02, 0); b.write(0x03, 0);
    b.write(0x2c, TM); b.write(0x2d, 0); b.idle = 18; b.write(0x00, 0x0f);
    NodeId hn[9], vn[9]; for (int i = 0; i < 9; i++) { hn[i] = b.p2.node("_ophct" + std::to_string(i)); vn[i] = b.p2.node("_opvct" + std::to_string(i)); }
    auto ctr = [&](NodeId* n) { int v = 0; for (int i = 0; i < 9; i++) v |= b.p2.isHigh(n[i]) << i; return v; };
    // wait for line 0 of the next frame, then record
    if (TM & 16) for (int pv = ctr(vn);;) { b.clocks(4); int v = ctr(vn); if (v == 0 && pv != 0) break; pv = v; }
    else b.clocks(1364 * 2);
    first = ctr(vn) + 1; if (TM & 16) first = 1;
    for (int n = 0; ctr(vn) < first + lines; n++) { b.half(); int h = ctr(hn), v = ctr(vn); if (h < 341 && v < 262) raw[v][h] = b.color(); }
      FILE* f = fopen("build/frame.raw", "wb"); fwrite(raw, sizeof raw, 1, f); fwrite(&first, 4, 1, f); fclose(f);
    } else { FILE* f = fopen("build/frame.raw", "rb"); fread(raw, sizeof raw, 1, f); fread(&first, 4, 1, f); fclose(f); }
    if (replay && (TM & 16)) for (int i = 0; i < 128; i += 5) {   // which rows of which tile does sprite i show?
        const uint8_t* o = oam + i * 4; int h = oam[512 + i / 4] >> (i & 3) * 2, sz = h & 2 ? 16 : 8; printf("obj %d x%d y%d size%d tile%02x attr%02x:", i, o[0], o[1], sz, o[2], o[3]);
        for (int r = 0; r < sz && o[1] + r < 222; r++) { int V = o[1] + 1 + r, bn = -1, bt = 0, br = 0; for (int t = 0; t < 512; t++) for (int y = 0; y < 8; y++) { int n = 0; for (int x = 0; x < 8 && o[0] + x < 256; x++) { int c = tilepx(OBJ, t * 1 + (t & 256 ? 0 : 0), 4, (o[3] & 0x40) ? 7 - x : x, y); n += c && raw[V][o[0] + x + 23] == pal[128 + (o[3] >> 1 & 7) * 16 + c]; } if (n > bn) bn = n, bt = t, br = y; } printf(" %03x.%d(%d)", bt, br, bn); } puts(""); }
    int best = -1, off = 0; for (int o = 10; o < 40; o++) { int ok = 0; for (int v = first; v < first + lines; v++) for (int x = 0; x < 256; x++) ok += raw[v][x + o] == pal[expect(v, x)]; if (ok > best) { best = ok; off = o; } }
    printf("pixel 0 at H=%d: %d of %d pixels right, %.0f s\n", off, best, lines * 256, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    static int so, sf; so = off; sf = first; int n = 0; for (int v = first; v < first + lines && n < 60; v++) for (int x = 0; x < 256 && n < 60; x++) if (raw[v][x + off] != pal[expect(v, x)]) { printf("V%d X%d got %04x want %04x (colour %d, got %d)\n", v, x, raw[v][x + off], pal[expect(v, x)], expect(v, x), int(std::find(pal, pal + 256, raw[v][x + off]) - pal)); n++; }
    bmp("build/frame_chip.bmp", 256, lines, [](int x, int y) { return raw[y + sf][x + so]; }); bmp("build/frame_want.bmp", 256, lines, [](int x, int y) { return int(pal[expect(y + sf, x)]); });
}
