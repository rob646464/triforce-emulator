// 2C02 palette (64 colors) to RGB, with emphasis handling.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace common {

// Color values from Visual2C02's palette table (2C02G).
inline const uint32_t kPalette[64] = {
    0x6D6D6D,0x002492,0x0000DB,0x6D49DB,0x92006D,0xB6006D,0xB62400,0x924900,0x6D4900,0x244900,0x006D24,0x009200,0x004949,0x000000,0x000000,0x000000,
    0xB6B6B6,0x006DDB,0x0049FF,0x9200FF,0xB600FF,0xFF0092,0xFF0000,0xDB6D00,0x926D00,0x249200,0x009200,0x00B66D,0x009292,0x242424,0x000000,0x000000,
    0xFFFFFF,0x6DB6FF,0x9292FF,0xDB6DFF,0xFF00FF,0xFF6DFF,0xFF9200,0xFFB600,0xDBDB00,0x6DDB00,0x00FF00,0x49FFDB,0x00FFFF,0x494949,0x000000,0x000000,
    0xFFFFFF,0xB6DBFF,0xDBB6FF,0xFFB6FF,0xFF92FF,0xFFB6B6,0xFFDB92,0xFFFF49,0xFFFF6D,0xB6FF49,0x92FF6D,0x49FFDB,0x92DBFF,0x929292,0x000000,0x000000};

inline uint32_t pixelToRgb(uint16_t px) {
    uint32_t c = kPalette[px & 0x3F];
    unsigned emph = (px >> 6) & 7;
    if (!emph || (px & 0x0E) == 0x0E) return c;
    int r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
    // Emphasis attenuates the non-emphasized channels (~0.75).
    if (emph & 1) { g = g * 3 / 4; b = b * 3 / 4; }
    if (emph & 2) { r = r * 3 / 4; b = b * 3 / 4; }
    if (emph & 4) { r = r * 3 / 4; g = g * 3 / 4; }
    return uint32_t(r << 16 | g << 8 | b);
}

inline bool writePpm(const std::string& path, const uint16_t* fb) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    fprintf(f, "P6\n256 240\n255\n");
    for (int i = 0; i < 256 * 240; i++) {
        uint32_t c = pixelToRgb(fb[i]);
        uint8_t rgb[3] = {uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return true;
}

} // namespace common
