#include "../src/switch/snes_video_board.h"
using namespace sw;
static VideoBoard* B;
int main() {
    VideoBoard b; B = &b; b.write(0x00, 0x80);
    b.idle = 18;
    auto show = [](void*) { Chip& c = B->p1; auto r = [&](const char* p, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) { auto x = c.tryNode(p + std::to_string(i)); v |= (x != UINT32_MAX && c.isHigh(x)) << i; } return v; };
        auto h = [&](const char* n) { auto x = c.tryNode(n); return x == UINT32_MAX ? 9 : int(c.isHigh(x)); };
        printf("%llu x%d 5m%d d4%d pawr%d _/pawr%d m7a_w%d m7b_w%d pa%02x d%02x din%02x +din%02x +din#2 %02x m7b %04x multb %03x par %04x out %06x fbl%d\n", (unsigned long long)B->halves, h("xin"), h("/5min"), h("_+dclk4"), h("/pawr"), h("_/pawr"), h("_m7a_w"), h("_m7b_w"), r("pa", 8), r("d", 8), r("_din", 8), r("_+din", 8),
               (unsigned)[&] { uint32_t v = 0; for (int i = 0; i < 8; i++) { auto x = c.tryNode("_+din" + std::to_string(i) + "#2"); v |= (x != UINT32_MAX && c.isHigh(x)) << i; } return v; }(), r("_m7b", 16), r("_m7_mult_b", 11), r("_m7_param", 16), r("_mult_out", 24), h("_fblank")); };
    b.write(0x1b, 0x55); b.onHalf = show; b.idle = 3; b.write(0x1b, 0x23); b.write(0x1c, 0x41); b.clocks(12);
}
