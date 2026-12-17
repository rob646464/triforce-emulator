#include "../src/switch/snes_video_board.h"
using namespace sw;
int main() {
    VideoBoard b; b.write(0x00, 0x80);
    auto mul = [&](int a, int m) { b.write(0x1b, a & 255); b.write(0x1b, a >> 8 & 255); b.write(0x1c, m); int r = b.read(0x34); r |= b.read(0x35) << 8; r |= b.read(0x36) << 16; return r; };
    for (auto [a, m] : {std::pair{0, 0}, {1, 1}, {2, 1}, {0x100, 1}, {1, 2}, {0x1234, 1}, {3, 3}, {0x55, 1}, {0xaa, 1}, {0x5500, 1}, {1, 0x7f}, {0x1234, 0xfe}}) printf("%04x*%02x = %06x want %06x\n", a, m, mul(a, m), (int(int16_t(a)) * int8_t(m)) & 0xffffff);
}
