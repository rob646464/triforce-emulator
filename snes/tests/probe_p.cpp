#include "../src/switch/snes_video_board.h"
using namespace sw;
int main(int ac, char** av) {
    VideoBoard b; b.write(0x00, 0x80); b.write(0x1b, 0x04); b.write(0x1b, 0x00); b.write(0x1c, 0x01); b.clocks(12);
    for (int k = 0; k < 8; k++) { b.half(); for (int i = 1; i < ac; i++) { NodeId n = isdigit(av[i][0]) ? atoi(av[i]) : b.p1.node(av[i]); printf("%s=%d%s ", av[i], b.p1.isHigh(n), b.p1.drivenValue(n) < 0 ? "z" : b.p1.drivenValue(n) != b.p1.isHigh(n) ? "?" : ""); } puts(""); }
}
