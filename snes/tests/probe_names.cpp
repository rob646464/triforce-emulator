#include "../src/switch/snes_video_board.h"
int main(){ static sw::VideoBoard b; for (sw::Chip* c : {&b.p1,&b.p2}) for (auto& n : c->names()) printf("%d %s\n", c==&b.p1?1:2, n.first.c_str()); }
