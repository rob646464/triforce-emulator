// Render a NES frame through the RF / composite / RGB CRT pipelines to PNG.
//   crt_render <mode: rf|composite|rgb|raw> <out.png> [frame.fb] [--size WxH] [--frames N]
// Without a frame file a built-in test card is used. .fb = 256*240 little-endian uint16.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../common/palette.h"
#include "../common/png.h"
using common::writePng;
#include "../video/crt.h"
#include "../video/ntsc.h"

static void testCard(std::vector<uint16_t>& fb) {
    fb.assign(256 * 240, 0x0F);
    // 64 colours, 16 x 4 blocks of 16x24
    for (int y = 0; y < 96; y++) for (int x = 0; x < 256; x++) fb[(y + 8) * 256 + x] = uint16_t((y / 24) * 16 + x / 16);
    // emphasis strips: $2A green, $16 red, $30 white with each emphasis combination
    for (int e = 0; e < 8; e++) for (int y = 0; y < 10; y++) for (int x = 0; x < 256; x++) {
        uint16_t base = x < 85 ? 0x30 : x < 170 ? 0x16 : 0x2A;
        fb[(108 + e * 10 + y) * 256 + x] = uint16_t(base | (e << 6));
    }
    // fine detail: 1-px vertical stripes, 2-px stripes, checkerboard, diagonal
    for (int y = 190; y < 240; y++) for (int x = 0; x < 256; x++) {
        uint16_t c;
        if (x < 64) c = (x & 1) ? 0x30 : 0x0F;
        else if (x < 128) c = ((x >> 1) & 1) ? 0x30 : 0x0F;
        else if (x < 192) c = ((x + y) & 1) ? 0x30 : 0x0F;
        else c = (((x + y) >> 2) & 1) ? 0x27 : 0x11;
        fb[y * 256 + x] = c;
    }
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: crt_render <rf|composite|rgb|raw> <out.png> [frame.fb] [--size WxH] [--frames N]\n"); return 2; }
    std::string mode = argv[1], outPath = argv[2];
    int W = 1280, H = 960, frames = 3;
    std::vector<uint16_t> fb;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--size")) sscanf(argv[++i], "%dx%d", &W, &H);
        else if (!strcmp(argv[i], "--frames")) frames = atoi(argv[++i]);
        else {
            FILE* f = fopen(argv[i], "rb");
            if (!f) { fprintf(stderr, "cannot open %s\n", argv[i]); return 1; }
            fb.resize(256 * 240);
            fread(fb.data(), 2, fb.size(), f);
            fclose(f);
        }
    }
    if (fb.empty()) testCard(fb);
    std::vector<uint32_t> img(size_t(W) * H);
    if (mode == "raw") {
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) img[y * W + x] = common::pixelToRgb(fb[(y * 240 / H) * 256 + x * 256 / W]);
        return writePng(outPath, img.data(), W, H) ? 0 : 1;
    }
    video::NtscCodec codec;
    video::CrtDisplay crt;
    video::DecodedFrame dec;
    video::NtscSettings ns;
    video::CrtSettings cs = mode == "rf" ? video::presetRf() : mode == "rgb" ? video::presetRgb() : video::presetComposite();
    ns.rf = mode == "rf";
    std::vector<float> audio(800);
    for (size_t i = 0; i < audio.size(); i++) audio[i] = 0.5f * std::sin(float(i) * 0.15f);
    int phase = 0;
    for (int f = 0; f < frames; f++) {
        if (mode == "rgb") video::CrtDisplay::fromRgb(fb.data(), dec);
        else codec.process(fb.data(), phase, audio.data(), audio.size(), ns, dec);
        crt.render(dec, cs, img.data(), W, H);
        phase = (phase + ((f & 1) ? 8 : 4)) % 12;   // dot crawl advance (odd frames skip a dot)
    }
    return writePng(outPath, img.data(), W, H) ? 0 : 1;
}
