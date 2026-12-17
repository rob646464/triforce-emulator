// From the console's 15-bit picture to what a television's guns receive.
// Composite: the encoder's colour carrier (6 samples per cycle at the 21.477 MHz master clock, a third of a cycle
// further each line) goes through the same wire as the brightness, so fine detail turns into colour and colour edges
// crawl. The encoder is modelled from public data on NTSC and the usual filters of a television, not from a netlist.
#pragma once
#include <cstdint>
#include <vector>

namespace video {

// Gamma-encoded R'G'B', 4 samples per dot, lines 0..239 of the picture plus borders.
struct DecodedFrame {
    static constexpr int kDots = 282;          // 15 left border + 256 + 11 right border
    static constexpr int kStride = kDots * 4;
    static constexpr int kLeftBorder = 15;
    std::vector<float> rgb;                    // 240 lines of three planes (R, G, B) of kStride samples
    float* plane(int line, int c) { return &rgb[(size_t(line) * 3 + size_t(c)) * kStride]; }
    const float* plane(int line, int c) const { return &rgb[(size_t(line) * 3 + size_t(c)) * kStride]; }
};

// frame: 512 x 480 of 15-bit colours, two rows per line. rows: lines of picture (224 or 239). field: row of each pair
// to show (the two differ only in interlaced pictures). Everything outside the picture is black.
void decodeRgb(const uint16_t* frame, int rows, int field, DecodedFrame& out);
// phase: master clock at the start of line 0, modulo 6. pal: colours are band-limited, but no pattern (PAL sets average it out).
void decodeComposite(const uint16_t* frame, int rows, int field, int phase, bool pal, DecodedFrame& out);

} // namespace video
