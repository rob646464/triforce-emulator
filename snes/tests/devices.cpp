// devices <rom> <frames> <prefix> <dev1> <dev2> [frame:what:a:b ...]  what: m<port> move mouse by a,b per frame for 1 frame; c<port> mouse buttons a; g gun at a,b; t gun buttons a; p<n> pad n = a hex; s picture
#include "../src/core/snes.h"
#include <cstring>
using namespace snes;
static void bmp(const std::string& f, const std::vector<uint16_t>& p) { const int w = 512, h = 448, sz = w * h * 3; FILE* o = fopen(f.c_str(), "wb"); uint8_t hd[54] = {'B', 'M'}; auto p4 = [&](int a, int v) { memcpy(hd + a, &v, 4); }; p4(2, 54 + sz); p4(10, 54); p4(14, 40); p4(18, w); p4(22, -h); p4(26, 1 | 24 << 16); fwrite(hd, 1, 54, o); for (int i = 0; i < w * h; i++) { const int c = p[size_t(i)]; const uint8_t b[3] = {uint8_t((c >> 10 & 31) * 8), uint8_t((c >> 5 & 31) * 8), uint8_t((c & 31) * 8)}; fwrite(b, 1, 3, o); } fclose(o); }
int main(int ac, char** av) {
    auto s = std::make_unique<Snes>(); if (!s->load(av[1])) return 1; FILE* b = fopen("data/spc700.rom", "rb"); fread(s->apu.bootRom, 1, 64, b); fclose(b); s->power(); const int n = atoi(av[2]);
    s->plug(0, Snes::Dev(atoi(av[4]))); s->plug(1, Snes::Dev(atoi(av[5])));
    for (int i = 0; i < n; i++) {
        bool shot = false; for (int k = 6; k < ac; k++) { char w[8] = {}; int f = 0, a = 0, c = 0, l = 1; char as[16] = {}; if (sscanf(av[k], "%d+%d:%7[^:]:%15[^:]:%d", &f, &l, w, as, &c) < 3) { l = 1; sscanf(av[k], "%d:%7[^:]:%15[^:]:%d", &f, w, as, &c); } const bool on = i >= f && i < f + l; const int x = w[1] - '0'; a = atoi(as);
            if (w[0] == 'm' && on) { s->mouse[x].dx += a; s->mouse[x].dy += c; } else if (w[0] == 'c') { if (on) s->mouse[x].buttons = a; else if (i == f + l) s->mouse[x].buttons = 0; } else if (w[0] == 'g' && i == f) { s->gun[0].x = a; s->gun[0].y = c; } else if (w[0] == 't') { if (on) s->gun[0].buttons = a; else if (i == f + l) s->gun[0].buttons = 0; } else if (w[0] == 'p') { if (on) s->pad[x] = strtol(as, 0, 16); else if (i == f + l) s->pad[x] = 0; } else if (w[0] == 's' && on) shot = true; }
        s->runFrame(); if (shot) { char q[32]; sprintf(q, "_%05d.bmp", i); bmp(av[3] + std::string(q), s->ppu.frame); }
    }
    printf("%s pads seen %04x %04x %04x %04x\n", s->cart.title, s->joyWord(0), s->joyWord(1), s->joyWord(2), s->joyWord(3));
}
