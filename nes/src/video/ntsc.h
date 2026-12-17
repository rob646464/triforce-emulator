// NTSC signal path for the NES: encodes PPU output into the RP2C02's actual
// composite waveform (square-wave chroma, 12 phases per subcarrier cycle,
// 8 samples per dot, full 341-dot lines with sync and colorburst) and decodes
// it the way a 1980s consumer TV does (analog IIR filters, burst-locked
// demodulation, ACC). The RF variant adds the modulator/channel defects.
#pragma once
#include <cstdint>
#include <random>
#include <vector>

namespace video {

struct NtscSettings {
    bool rf = false;
    // TV controls (1.0 = factory default)
    float brightness = 0.0f;   // offset in IRE/100
    float contrast = 1.0f;
    float color = 1.0f;        // saturation
    float tint = 0.0f;         // degrees
    float sharpness = 0.25f;   // luma peaking
    bool combFilter = false;   // 1H comb instead of notch (late-80s sets)
    // RF channel
    float rfNoise = 0.030f;    // snow (V rms)
    float rfGhost = 0.035f;    // multipath echo amplitude
    float rfBuzz = 0.016f;     // 4.5 MHz audio intercarrier leakage
    float rfHum = 0.012f;      // 60 Hz hum bar depth
};

// Decoded output: gamma-encoded R'G'B' (as the CRT guns receive them),
// `kSamplesPerDot` / 2 samples per dot, lines 0..239 of the picture plus borders.
struct DecodedFrame {
    static constexpr int kDots = 282;          // 15 left border + 256 + 11 right border
    static constexpr int kStride = kDots * 4;  // 4 samples per dot
    static constexpr int kLeftBorder = 15;
    std::vector<float> rgb;                    // 240 lines of three planes (R, G, B) of kStride samples
    float* plane(int line, int c) { return &rgb[(size_t(line) * 3 + size_t(c)) * kStride]; }
    const float* plane(int line, int c) const { return &rgb[(size_t(line) * 3 + size_t(c)) * kStride]; }
};

class NtscCodec {
public:
    NtscCodec();
    // fb: 256x240 of color6 | emphasis<<6. phase0: subcarrier phase (0..11)
    // of the first sample of line 0's picture. audio: the frame's audio, used
    // for RF intercarrier buzz (may be null).
    void process(const uint16_t* fb, int phase0, const float* audio, size_t audioN,
                 const NtscSettings& s, DecodedFrame& out);
    // Ideal (artifact-free, full-bandwidth) decode of one PPU colour, R'G'B'.
    static void idealColor(uint16_t pixel, float rgb[3]);

    static constexpr int kSamplesPerDot = 8;
    static constexpr int kLineSamples = 341 * kSamplesPerDot; // 2728
private:
    void encodeLine(const uint16_t* row, int line, int phase0, float* sig);
    std::vector<float> sig_;     // 241 lines of raw composite
    uint32_t frameNo_ = 0;
    float humPhase_ = 0;
    double burstI_ = 0, burstQ_ = 0; bool burstInit_ = false;
};

} // namespace video
