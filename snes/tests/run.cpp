// run <rom> <frames> <out prefix> [frame:pads(hex)[:hold] ...]   writes the last picture (and one every -e N), sound as .wav
#include "../src/core/snes.h"
#include <chrono>
#include <cstring>
#include <memory>
using namespace snes;
static void bmp(const std::string& f, const std::vector<uint16_t>& p) {
    const int w = 512, h = 480, sz = w * h * 3; FILE* o = fopen(f.c_str(), "wb"); uint8_t hd[54] = {'B', 'M'}; auto p4 = [&](int a, int v) { memcpy(hd + a, &v, 4); }; p4(2, 54 + sz); p4(10, 54); p4(14, 40); p4(18, w); p4(22, -h); p4(26, 1 | 24 << 16); fwrite(hd, 1, 54, o); std::vector<uint8_t> b; b.resize(size_t(sz));
    for (int i = 0; i < w * h; i++) { const int c = p[size_t(i)]; b[size_t(i * 3)] = uint8_t((c >> 10 & 31) * 255 / 31); b[size_t(i * 3 + 1)] = uint8_t((c >> 5 & 31) * 255 / 31); b[size_t(i * 3 + 2)] = uint8_t((c & 31) * 255 / 31); } fwrite(b.data(), 1, b.size(), o); fclose(o); }
int main(int ac, char** av) {
    if (ac < 4) { puts("run rom frames out [-e N] [-r N power cycle] [-s N: save and load a state every N frames] [-b N reset button] [-g game in the slot] [frame:pads:hold ...]"); return 1; } auto s = std::make_unique<Snes>(); std::string slot; for (int i = 4; i + 1 < ac; i++) if (!strcmp(av[i], "-g")) slot = av[i + 1]; if (!s->load(av[1], slot)) { puts("cannot load"); return 1; }
    FILE* b = fopen("data/spc700.rom", "rb"); if (!b || fread(s->apu.bootRom, 1, 64, b) != 64) { puts("data/spc700.rom missing"); return 1; } fclose(b); uint8_t boot[64]; memcpy(boot, s->apu.bootRom, 64); int stateEvery = 0;
    s->power(); const int n = atoi(av[2]); const std::string out = av[3]; int every = 0, reboot = -1, button = -1; struct K { int f, p, h; }; std::vector<K> ks;
    for (int i = 4; i < ac; i++) if (!strcmp(av[i], "-e")) every = atoi(av[++i]); else if (!strcmp(av[i], "-s")) stateEvery = atoi(av[++i]); else if (!strcmp(av[i], "-r")) reboot = atoi(av[++i]); else if (!strcmp(av[i], "-b")) button = atoi(av[++i]); else if (!strcmp(av[i], "-g")) i++; else if (!strcmp(av[i], "-m")) s->cart.ram.assign(s->cart.ram.size(), 0);  else { K k{0, 0, 4}; sscanf(av[i], "%d:%x:%d", &k.f, &k.p, &k.h); ks.push_back(k); }
    auto t = std::chrono::steady_clock::now();
    for (int i = 0; i < n; i++) { if (reboot > 0 && (i == reboot || i == 2 * reboot)) s->power(); if (i == button) s->reset(); s->pad[0] = 0; for (auto& k : ks) if (i >= k.f && i < k.f + k.h) s->pad[0] |= uint16_t(k.p); s->runFrame(); if (stateEvery && i % stateEvery == stateEvery - 1) { auto q = s->saveState(); const auto au = s->apu.audio; if (i % (2 * stateEvery) < stateEvery) { s = std::make_unique<Snes>(); s->load(av[1], slot); memcpy(s->apu.bootRom, boot, 64); s->power(); } else for (int k = 0; k < 7; k++) s->step(); if (!s->loadState(q)) { puts("state refused"); return 1; } s->apu.audio = au; } if (every && i % every == every - 1) bmp(out + "_" + std::to_string(i + 1) + ".bmp", s->ppu.frame); }
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); bmp(out + ".bmp", s->ppu.frame); int64_t e = 0; for (int16_t v : s->apu.audio) e += std::abs(v);
    uint32_t hs = 2166136261u; for (uint16_t v : s->ppu.frame) hs = (hs ^ v) * 16777619u;
    uint32_t ha = 2166136261u; for (int16_t v : s->apu.audio) ha = (ha ^ uint16_t(v)) * 16777619u; printf("sound hash %08x ", ha);
    printf("%-21s map%d chip%02x ram%zuK %s | %d frames %.0f fps | pc %02x%04x %s bright %02x mode %d spc %04x sound %.0f hash %08x\n", s->cart.title, s->cart.map, s->cart.chip, s->cart.ram.size() >> 10, s->pal ? "PAL" : "NTSC", n, n / sec, s->cpu.pb, s->cpu.pc, s->cpu.stopped ? "STOPPED" : "", s->ppu.r[0], s->ppu.r[5] & 7, s->apu.cpu.pc, s->apu.audio.empty() ? 0 : double(e) / double(s->apu.audio.size()), hs);
    FILE* w = fopen((out + ".wav").c_str(), "wb"); const uint32_t bytes = uint32_t(s->apu.audio.size() * 2), rate = 32040; uint32_t h[11] = {0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16, 2u << 16 | 1, rate, rate * 4, 16u << 16 | 4, 0x61746164, bytes}; fwrite(h, 1, 44, w); fwrite(s->apu.audio.data(), 1, bytes, w); fclose(w);
}
