// Video filter regression and speed check.
//   video_check dump <dir>            render reference images (raw BGRX) for every filter/size
//   video_check compare <dirA> <dirB> largest and mean channel difference per image
//   video_check bench [WxH] [frames]  wall time and CPU time per frame for each filter
#define NOMINMAX
#include <windows.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../video/crt.h"
#include "../video/ntsc.h"

static void makeFrame(int n, std::vector<uint16_t>& fb) {
    fb.resize(256 * 240);
    uint32_t r = 12345;
    for (int y = 0; y < 240; y++) for (int x = 0; x < 256; x++) {
        int X = x + n * 3; uint16_t c;
        if (y < 64) c = uint16_t(((y / 16) * 16 + ((X / 16) & 15)));
        else if (y < 112) c = uint16_t((X % 85 < 40 ? 0x30 : 0x16) | (((y - 64) / 6) << 6));
        else if (y < 160) c = ((X >> (y / 16 & 1)) & 1) ? 0x30 : 0x0F;
        else if (y < 200) c = (((X + y) >> 2) & 1) ? 0x27 : 0x11;
        else { r ^= r << 13; r ^= r >> 17; r ^= r << 5; c = uint16_t(r & 0x1FF); }
        fb[size_t(y) * 256 + x] = c;
    }
}
struct Pipe {
    video::NtscCodec codec; video::CrtDisplay crt; video::DecodedFrame dec; std::vector<float> audio = std::vector<float>(800);
    int phase = 0, f = 0;
    void frame(int mode, bool comb, const uint16_t* fb, uint32_t* out, int w, int h) {
        for (size_t i = 0; i < audio.size(); i++) audio[i] = 0.5f * std::sin(float(i + size_t(f) * 800) * 0.15f);
        video::NtscSettings ns; ns.rf = mode == 2; ns.combFilter = comb;
        if (mode == 0) video::CrtDisplay::fromRgb(fb, dec); else codec.process(fb, phase, audio.data(), audio.size(), ns, dec);
        crt.render(dec, mode == 0 ? video::presetRgb() : mode == 1 ? video::presetComposite() : video::presetRf(), out, w, h);
        phase = (phase + ((f & 1) ? 8 : 4)) % 12; f++;
    }
};
static const char* kMode[3] = {"rgb", "composite", "rf"};
static const int kSizes[][2] = {{320, 240}, {768, 720}, {960, 720}, {1280, 960}, {1920, 1080}, {701, 533}, {2560, 1440}};
static double cpuMs() { FILETIME a, b, k, u; GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u); auto t = [](FILETIME f) { return double(uint64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 1e4; }; return t(k) + t(u); }

int main(int argc, char** argv) {
    std::string cmd = argc > 1 ? argv[1] : "bench"; std::vector<uint16_t> fb;
    if (cmd == "bench") {
        int w = 1280, h = 960, n = 120; if (argc > 2) sscanf(argv[2], "%dx%d", &w, &h); if (argc > 3) n = atoi(argv[3]);
        std::vector<uint32_t> img(size_t(w) * h); makeFrame(0, fb);
        for (int m = 0; m < 3; m++) {
            Pipe p; for (int i = 0; i < 5; i++) p.frame(m, false, fb.data(), img.data(), w, h);
            double c0 = cpuMs(); auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < n; i++) p.frame(m, false, fb.data(), img.data(), w, h);
            double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            printf("%dx%d %-9s wall %6.2f ms  cpu %6.2f ms per frame\n", w, h, kMode[m], ms / n, (cpuMs() - c0) / n);
        }
        return 0;
    }
    for (auto& s : kSizes) for (int m = 0; m < 4; m++) {
        int w = s[0], h = s[1]; size_t n = size_t(w) * h; char name[200];
        snprintf(name, sizeof name, "/%s%s_%dx%d.raw", kMode[m % 3 + (m == 3)], m == 3 ? "_comb" : "", w, h);
        std::vector<uint32_t> a(n), b(n);
        if (cmd == "dump") {
            Pipe p; for (int i = 0; i < 4; i++) { makeFrame(i, fb); p.frame(m == 3 ? 1 : m, m == 3, fb.data(), a.data(), w, h); }
            FILE* f = fopen((std::string(argv[2]) + name).c_str(), "wb"); fwrite(a.data(), 4, n, f); fclose(f);
        } else {
            auto rd = [&](const char* d, std::vector<uint32_t>& v) { FILE* f = fopen((std::string(d) + name).c_str(), "rb"); if (!f) return false; size_t k = fread(v.data(), 4, n, f); fclose(f); return k == n; };
            if (!rd(argv[2], a) || !rd(argv[3], b)) { printf("missing %s\n", name); continue; }
            int mx = 0; size_t over = 0, any = 0; double sum = 0, sgn = 0;
            for (size_t i = 0; i < n; i++) for (int c = 0; c < 24; c += 8) { int d = int(a[i] >> c & 255) - int(b[i] >> c & 255); sgn += d; d = abs(d); mx = std::max(mx, d); any += d != 0; over += d > 1; sum += d; }
            printf("%-28s max %3d  differing %.4f%%  >1: %.4f%%  mean |d| %.5f  mean d %.5f\n", name + 1, mx, 100.0 * any / (n * 3), 100.0 * over / (n * 3), sum / (n * 3), sgn / (n * 3));
        }
    }
    return 0;
}
