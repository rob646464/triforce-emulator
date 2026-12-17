#include "probe_ppu_common.h"
int main() {
    NetPpu p; if (!netReady(p)) return 1;
    p.write(3, 0x40); for (int i = 0; i < 8; i++) p.write(4, 0xA0 + i);
    p.write(3, 0x00); p.idle(); p.idle();
    printf("cells 40-47:"); for (int i = 0; i < 8; i++) printf(" %02X", p.oam(0x40 + i)); printf("\n");
    printf("via $2004:"); for (int i = 0; i < 8; i++) { p.write(3, 0x40 + i); printf(" %02X", p.read(4)); } printf("\n");
}
