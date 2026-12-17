// Controller-port devices for the fast core.
#pragma once
#include <cstdint>
#include "nes.h"

namespace fast {

// Standard controller: CD4021 shift register. Buttons bit0=A,1=B,2=Select,
// 3=Start,4=Up,5=Down,6=Left,7=Right (1 = pressed).
class StandardPad : public InputDevice {
public:
    void setButtons(uint8_t b) { buttons_ = b; if (strobe_) shift_ = b; }
    void setStrobe(bool high) override { strobe_ = high; if (high) shift_ = buttons_; }
    void clock() override { if (!strobe_) shift_ = uint8_t((shift_ >> 1) | 0x80); }
    uint8_t read() override { return strobe_ ? (buttons_ & 1) : (shift_ & 1); }
private:
    uint8_t buttons_ = 0, shift_ = 0;
    bool strobe_ = false;
};

// NES Zapper (light gun) on port 2: D3 = light sense (0 = light detected),
// D4 = trigger (1 = pulled). Aimed with the host mouse.
class Zapper : public InputDevice {
public:
    explicit Zapper(Nes& nes) : nes_(nes) {}
    void setAim(int x, int y, bool onScreen) { x_ = x; y_ = y; onScreen_ = onScreen; }
    void setTrigger(bool pulled);
    // Bandai Hyper Shot: the trigger reads 1 only while fully pulled (no
    // half-pull switch, so no ~100 ms hold after release).
    void setReleaseHold(bool on) { releaseHold_ = on; }
    void setStrobe(bool) override {}
    void clock() override {}
    uint8_t read() override;
private:
    bool lightDetected();
    Nes& nes_;
    int x_ = 0, y_ = 0;
    bool onScreen_ = false, trigger_ = false;
    uint64_t releasedAt_ = 0;     // CPU cycle of the last trigger release
    bool everPulled_ = false;
    bool releaseHold_ = true;
};

// Zapper photodiode model, exposed for tests. The sensor integrates the
// luminance of the pixels around (x, y) that the beam has drawn, each decaying
// exponentially after the beam passed it (tau ~ 8.2 scanlines, calibrated to
// the Zap Ruder measurements: white ~26 lines, light gray ~24, dark gray ~19).
// `frame` is the 256x240 PPU output (current frame up to the beam, previous
// frame after it); (scanline, dot) is the beam position. Returns true while
// the sensor output is active.
bool zapperSensesLight(const uint16_t* frame, int scanline, int dot, int x, int y);
constexpr int kZapperRadius = 3;               // pixels seen by the sensor
constexpr uint64_t kZapperReleaseCycles = 178977;   // ~100 ms trigger release (10 uF / 10 kOhm)

} // namespace fast
