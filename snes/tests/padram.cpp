// padram <rom> <dev1> <dev2>: holds a different pattern on every pad and looks for each one in the game's RAM
#include "../src/core/snes.h"
#include <memory>
using namespace snes;
int main(int, char** av) {
    auto s = std::make_unique<Snes>(); if (!s->load(av[1])) return 1; FILE* b = fopen("data/spc700.rom", "rb"); fread(s->apu.bootRom, 1, 64, b); fclose(b); s->power(); s->plug(0, Snes::Dev(atoi(av[2]))); s->plug(1, Snes::Dev(atoi(av[3])));
    static const uint16_t pat[5] = {0x2a50, 0x0590, 0x0a60, 0x25a0, 0x06d0}; for (int i = 0; i < 420; i++) s->runFrame(); for (int i = 0; i < 5; i++) s->pad[i] = pat[i]; int best[5] = {};
    for (int i = 0; i < 20; i++) { s->runFrame(); for (int k = 0; k < 5; k++) { int c = 0; for (size_t a = 0; a + 1 < s->wram.size(); a++) { const int w = s->wram[a] | s->wram[a + 1] << 8; c += (w & 0xfff0) == pat[k]; } if (c > best[k]) best[k] = c; } }
    printf("auto %04x %04x %04x %04x  found in RAM:", s->joyWord(0), s->joyWord(1), s->joyWord(2), s->joyWord(3)); for (int k = 0; k < 5; k++) printf(" pad%d x%d", k, best[k]); puts("");
}
