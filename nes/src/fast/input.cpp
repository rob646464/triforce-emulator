// Zapper light gun. Reference: nesdev wiki "Zapper".
#include "input.h"

#include <cmath>

#include "../common/palette.h"

namespace fast {

namespace {

constexpr int kDotsPerLine = 341;
constexpr int kFrameDots = 262 * kDotsPerLine;
constexpr double kTauLines = 8.24;          // fitted: 26 lines @ Y=255, 19 lines @ Y=109
constexpr double kTauDots = kTauLines * kDotsPerLine;
const double kThreshold = std::exp(-26.0 / kTauLines);

struct LumTable {
    float v[512];
    LumTable() {
        for (int i = 0; i < 512; i++) {
            uint32_t c = common::pixelToRgb(uint16_t(i));
            double r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
            v[i] = float((0.299 * r + 0.587 * g + 0.114 * b) / 255.0);
        }
    }
};
const LumTable& lum() { static LumTable t; return t; }

} // namespace

bool zapperSensesLight(const uint16_t* frame, int scanline, int dot, int x, int y) {
    if (!frame || x < 0 || x >= 256 || y < 0 || y >= 240) return false;
    const LumTable& L = lum();
    // Beam time within the frame: pre-render line 261 counts as the end of the frame.
    const int now = scanline * kDotsPerLine + dot;
    const int r = kZapperRadius;
    double v = 0;
    int n = 0;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy > r * r) continue;
            n++;
            int px = x + dx, py = y + dy;
            if (px < 0 || px >= 256 || py < 0 || py >= 240) continue;
            // The pixel at x is output on dot x + 1 of its scanline.
            int tp = py * kDotsPerLine + px + 1;
            int dt = now - tp;
            if (dt < 0) dt += kFrameDots;      // not drawn yet this frame: previous frame's pixel
            if (dt > 60 * kDotsPerLine) continue;
            float l = L.v[frame[py * 256 + px] & 0x1FF];
            if (l <= 0) continue;
            v += l * std::exp(-dt / kTauDots);
        }
    }
    return n && v / n >= kThreshold;
}

void Zapper::setTrigger(bool pulled) {
    if (trigger_ && !pulled) releasedAt_ = nes_.cpuCycles();
    if (pulled) everPulled_ = true;
    trigger_ = pulled;
}

bool Zapper::lightDetected() {
    if (!onScreen_) return false;
    return zapperSensesLight(nes_.frame(), nes_.ppuScanline(), nes_.ppuDot(), x_, y_);
}

uint8_t Zapper::read() {
    // D3: 0 = light detected. D4: 1 = trigger (half-)pulled; the switch's RC
    // network keeps it high for ~100 ms after release.
    bool trig = trigger_ || (releaseHold_ && everPulled_ && nes_.cpuCycles() - releasedAt_ < kZapperReleaseCycles);
    return uint8_t((lightDetected() ? 0 : 0x08) | (trig ? 0x10 : 0));
}

} // namespace fast
