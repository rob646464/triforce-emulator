// Zapper light-sensor model against a fake framebuffer.
#include <cstdio>
#include <vector>

#include "../src/fast/input.h"

using namespace fast;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static std::vector<uint16_t> box(uint16_t color) {
    std::vector<uint16_t> fb(256 * 240, 0x0F);           // black
    for (int y = 100; y < 130; y++)
        for (int x = 100; x < 140; x++) fb[y * 256 + x] = color;
    return fb;
}

// Number of scanlines after the beam passes the aim row during which light is seen.
static int litLines(const std::vector<uint16_t>& fb, int ax, int ay) {
    int n = 0;
    for (int s = ay; s < ay + 60; s++) {
        int line = s % 262;
        if (zapperSensesLight(fb.data(), line, 200, ax, ay)) n++;
    }
    return n;
}

int main() {
    auto white = box(0x30);
    // Beam above the target this frame: what is below the beam is the previous
    // frame's (same) picture, drawn ~250 lines ago -> dark.
    CHECK(!zapperSensesLight(white.data(), 90, 0, 115, 115));
    // Beam just past the aim point: light.
    CHECK(zapperSensesLight(white.data(), 118, 0, 115, 115));
    // Within the box but long after the beam left the target region: dark again.
    CHECK(!zapperSensesLight(white.data(), 170, 0, 115, 115));
    // Aimed at black: never light.
    CHECK(!zapperSensesLight(white.data(), 118, 0, 50, 50));
    for (int s = 0; s < 262; s++) CHECK(!zapperSensesLight(white.data(), s, 100, 50, 200));
    // Off screen.
    CHECK(!zapperSensesLight(white.data(), 118, 0, -1, 115));
    CHECK(!zapperSensesLight(white.data(), 118, 0, 115, 240));
    // Persistence follows the Zap Ruder figures: white ~26 lines, light gray ~24, dark gray ~19.
    // (Counted from the aim row; the box extends well below it so the last row is what counts.)
    auto wl = litLines(white, 120, 126);
    auto lg = litLines(box(0x10), 120, 126);
    auto dg = litLines(box(0x00), 120, 126);
    printf("lit lines: white %d, light gray %d, dark gray %d\n", wl, lg, dg);
    CHECK(wl >= 24 && wl <= 31);
    CHECK(lg >= 21 && lg <= 29 && lg < wl);
    CHECK(dg >= 15 && dg <= 24 && dg < lg);
    // Bottom-of-screen target is still seen at the top of the next frame
    // (beam wrapped; pixels below the beam belong to the previous frame).
    std::vector<uint16_t> fb(256 * 240, 0x0F);
    for (int y = 232; y < 240; y++) for (int x = 0; x < 256; x++) fb[y * 256 + x] = 0x30;
    CHECK(zapperSensesLight(fb.data(), 245, 0, 128, 236));
    CHECK(!zapperSensesLight(fb.data(), 30, 0, 128, 236));
    // A single bright pixel at the aim point is not enough to trip the sensor for long.
    std::vector<uint16_t> one(256 * 240, 0x0F);
    one[100 * 256 + 100] = 0x30;
    CHECK(!zapperSensesLight(one.data(), 110, 0, 100, 100));
    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("test_zapper: all passed\n");
    return 0;
}
