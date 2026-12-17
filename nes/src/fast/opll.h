// Yamaha OPLL: YM2413 and the cut-down version inside the Konami VRC7 (six melodic channels).
// One call of sample() is one chip sample: 72 clocks of the 3.58 MHz oscillator, 49716 Hz.
// Envelope, tremolo and vibrato sequences follow the hardware measurements published by andete
// and Mitsutaka Okazaki; the VRC7 instruments are the dump made through the chip's debug mode.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace fast {

class Opll {
public:
    explicit Opll(bool vrc7) : vrc7_(vrc7) {
        const double pi = 3.14159265358979323846;
        for (int i = 0; i < 256; i++) {
            logsin_[i] = uint16_t(std::lround(-std::log2(std::sin((i + 0.5) * pi / 512)) * 256));
            exp_[i] = uint16_t(std::lround((std::exp2((255 - i) / 256.0) - 1) * 1024) + 1024);
        }
        pm_ = 0;
        reset();
    }
    // The VRC7's reset bit clears everything but the vibrato position.
    void reset() {
        std::memset(reg_, 0, sizeof reg_);
        for (auto& s : s_) s = Slot{};
        eg_ = 0; am_ = 0; amDown_ = false; noise_ = 1; 
        for (int c = 0; c < 9; c++) setup(c);
    }
    void write(uint8_t a, uint8_t v) {
        if (a >= 0x40) return;
        const int c = a & 15;
        if (a >= 0x10 && c > 8) return;
        if (vrc7_ && (a == 0x0E || (a >= 0x10 && c > 5))) return;
        reg_[a] = v;
        if (a < 8) { for (int i = 0; i < channels(); i++) setup(i); return; }
        if (a == 0x0E) { rhythm(); return; }
        if (a >= 0x10) {
            setup(c);
            if (a >> 4 == 2) key(c);
        }
    }
    // Sum of the channels; one melodic channel spans -256..255.
    int sample() {
        const uint8_t test = reg_[15];
        if (test & 2) { am_ = 0; amDown_ = false; pm_ = 0; }
        else {
            pm_ += (test & 8) ? 1024 : 1;
            if ((test & 8) || !(eg_ & 63)) {
                if (!amDown_) { if (++am_ == 105) amDown_ = true; } else if (--am_ == 0) amDown_ = false;
            }
        }
        eg_++;
        const int n = channels() * 2;
        for (int i = 0; i < n; i++) { phase(s_[i]); envelope(i); }
        const bool r = !vrc7_ && (reg_[14] & 0x20);
        int out = 0;
        for (int c = 0, m = r ? 6 : channels(); c < m; c++) out -= voice(c) >> 4;
        if (r) out += drumVoices();
        return out;
    }

private:
    enum State : uint8_t { Damp, Attack, Decay, Sustain, Release };
    struct Slot {
        uint32_t ph = 0; int out[2] = {}; int level = 127;
        State st = Release; bool on = false, car = false;
        uint8_t ar = 0, dr = 0, sl = 0, rr = 0, ml = 0, fb = 0, rks = 0;
        bool am = false, vib = false, eg = false, half = false, sus = false;
        uint16_t fnum = 0; uint8_t blk = 0; int tl = 0;
    };
    int channels() const { return vrc7_ ? 6 : 9; }

    const uint8_t* patch(int c) const {
        static const uint8_t v7[15][8] = {
            {0x03,0x21,0x05,0x06,0xE8,0x81,0x42,0x27}, {0x13,0x41,0x14,0x0D,0xD8,0xF6,0x23,0x12}, {0x11,0x11,0x08,0x08,0xFA,0xB2,0x20,0x12},
            {0x31,0x61,0x0C,0x07,0xA8,0x64,0x61,0x27}, {0x32,0x21,0x1E,0x06,0xE1,0x76,0x01,0x28}, {0x02,0x01,0x06,0x00,0xA3,0xE2,0xF4,0xF4},
            {0x21,0x61,0x1D,0x07,0x82,0x81,0x11,0x07}, {0x23,0x21,0x22,0x17,0xA2,0x72,0x01,0x17}, {0x35,0x11,0x25,0x00,0x40,0x73,0x72,0x01},
            {0xB5,0x01,0x0F,0x0F,0xA8,0xA5,0x51,0x02}, {0x17,0xC1,0x24,0x07,0xF8,0xF8,0x22,0x12}, {0x71,0x23,0x11,0x06,0x65,0x74,0x18,0x16},
            {0x01,0x02,0xD3,0x05,0xC9,0x95,0x03,0x02}, {0x61,0x63,0x0C,0x00,0x94,0xC0,0x33,0xF6}, {0x21,0x72,0x0D,0x00,0xC1,0xD5,0x56,0x06}};
        static const uint8_t ym[15][8] = {
            {0x71,0x61,0x1E,0x17,0xD0,0x78,0x00,0x17}, {0x13,0x41,0x1A,0x0D,0xD8,0xF7,0x23,0x13}, {0x13,0x01,0x99,0x00,0xF2,0xC4,0x21,0x23},
            {0x11,0x61,0x0E,0x07,0x8D,0x64,0x70,0x27}, {0x32,0x21,0x1E,0x06,0xE1,0x76,0x01,0x28}, {0x31,0x22,0x16,0x05,0xE0,0x71,0x00,0x18},
            {0x21,0x61,0x1D,0x07,0x82,0x81,0x11,0x07}, {0x33,0x21,0x2D,0x13,0xB0,0x70,0x00,0x07}, {0x61,0x61,0x1B,0x06,0x64,0x65,0x10,0x17},
            {0x41,0x61,0x0B,0x18,0x85,0xF0,0x81,0x07}, {0x33,0x01,0x83,0x11,0xEA,0xEF,0x10,0x04}, {0x17,0xC1,0x24,0x07,0xF8,0xF8,0x22,0x12},
            {0x61,0x50,0x0C,0x05,0xD2,0xF5,0x40,0x42}, {0x01,0x01,0x55,0x03,0xE9,0x90,0x03,0x02}, {0x41,0x41,0x89,0x03,0xF1,0xE4,0xC0,0x13}};
        static const uint8_t dr[3][8] = {
            {0x01,0x01,0x18,0x0F,0xDF,0xF8,0x6A,0x6D}, {0x01,0x01,0x00,0x00,0xC8,0xD8,0xA7,0x48}, {0x05,0x01,0x00,0x00,0xF8,0xAA,0x59,0x55}};
        if (!vrc7_ && (reg_[14] & 0x20) && c >= 6) return dr[c - 6];
        const int i = reg_[0x30 + c] >> 4;
        return !i ? reg_ : vrc7_ ? v7[i - 1] : ym[i - 1];
    }
    // Everything that follows from the registers of one channel.
    void setup(int c) {
        static const uint8_t ksl[16] = {0, 32, 40, 45, 48, 51, 53, 55, 56, 58, 59, 60, 61, 62, 63, 64};
        const uint8_t* p = patch(c);
        const bool drum = !vrc7_ && (reg_[14] & 0x20) && c >= 6;
        const uint16_t f = uint16_t(reg_[0x10 + c] | (reg_[0x20 + c] & 1) << 8);
        const uint8_t b = (reg_[0x20 + c] >> 1) & 7;
        for (int k = 0; k < 2; k++) {
            Slot& s = s_[c * 2 + k];
            s.fnum = f; s.blk = b; s.sus = reg_[0x20 + c] & 0x20;
            s.am = p[k] & 0x80; s.vib = p[k] & 0x40; s.eg = p[k] & 0x20; s.ml = p[k] & 15;
            s.rks = uint8_t((b << 1 | f >> 8) >> ((p[k] & 0x10) ? 0 : 2));
            s.ar = p[4 + k] >> 4; s.dr = p[4 + k] & 15; s.sl = p[6 + k] >> 4; s.rr = p[6 + k] & 15;
            s.half = p[3] & (k ? 0x10 : 0x08); s.fb = p[3] & 7;
            s.car = k || (drum && c >= 7);                       // hi-hat and tom are sounding modulators
            const int kl = p[2 + k] >> 6;
            int l = kl ? std::max(0, ksl[f >> 5] * 2 - 16 * (8 - b)) >> (3 - kl) : 0;
            l += k ? (reg_[0x30 + c] & 15) * 8 : s.car ? (reg_[0x30 + c] >> 4) * 8 : (p[2] & 63) * 2;
            s.tl = l;
        }
    }
    void press(int i, bool on) {
        Slot& s = s_[i];
        if (on == s.on) return;
        s.on = on;
        if (on) s.st = Damp; else if (s.car) s.st = Release;
    }
    void key(int c) {
        const bool k = reg_[0x20 + c] & 0x10;
        const uint8_t d = !vrc7_ && (reg_[14] & 0x20) && c >= 6 ? reg_[14] : 0;
        const int mod = c == 6 ? 0x10 : c == 7 ? 0x01 : 0x04, car = c == 6 ? 0x10 : c == 7 ? 0x08 : 0x02;
        press(c * 2, k || (d & mod)); press(c * 2 + 1, k || (d & car));
    }
    void rhythm() { for (int c = 6; c < 9; c++) { setup(c); key(c); } }

    void phase(Slot& s) {
        static const uint8_t mul[16] = {1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30};   // in halves
        static const int8_t pm[8][8] = {{0,0,0,0,0,0,0,0}, {0,0,1,0,0,0,-1,0}, {0,1,2,1,0,-1,-2,-1}, {0,1,3,1,0,-1,-3,-1},
                                        {0,2,4,2,0,-2,-4,-2}, {0,2,5,2,0,-2,-5,-2}, {0,3,6,3,0,-3,-6,-3}, {0,3,7,3,0,-3,-7,-3}};
        if (reg_[15] & 4) { s.ph = 0; return; }
        const int f = s.fnum * 2 + (s.vib ? pm[s.fnum >> 6][(pm_ >> 10) & 7] : 0);
        s.ph = (s.ph + (uint32_t(f * mul[s.ml]) << s.blk >> 2)) & 0x7FFFF;
    }
    int rate(const Slot& s) const {
        if (!s.car && !s.on) return 0;                            // a released modulator keeps its level
        switch (s.st) {
        case Damp: return 12;
        case Attack: return s.ar;
        case Decay: return s.dr;
        case Sustain: return s.eg ? 0 : s.rr;
        default: return s.sus ? 5 : s.eg ? s.rr : 7;
        }
    }
    void start(Slot& s) {
        s.ph = 0;
        if (std::min(15, s.ar + (s.rks >> 2)) == 15) { s.st = Decay; s.level = 0; } else s.st = Attack;
    }
    void envelope(int i) {
        static const uint8_t step[4][8] = {{0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1}};
        Slot& s = s_[i];
        const int r = rate(s), h = r ? std::min(15, r + (s.rks >> 2)) : 0, l = r ? s.rks & 3 : 0;
        const int sh = h > 0 && h < 13 ? 13 - h : 0; const uint32_t mask = (1u << sh) - 1;
        if (s.st == Attack) {
            if (s.level > 0 && h > 0 && !(eg_ & mask & ~3u)) {
                int k = 0;
                if (h == 15) k = 0;
                else if (h >= 12) k = 16 - h - step[l][(eg_ & 12) >> 1];
                else k = step[l][(eg_ >> sh) & 7] ? 4 : 0;
                if (k > 0) s.level = std::max(0, s.level - (s.level >> k) - 1);
            }
        } else if (h > 0 && !(eg_ & mask)) {
            int d;
            if (h == 15) d = 2;
            else if (h == 14) d = step[l][(eg_ & 12) >> 1] + 1;
            else if (h == 13) d = step[l][((eg_ & 12) >> 1) | (eg_ & 1)];
            else d = step[l][(eg_ >> sh) & 7];
            s.level = std::min(127, s.level + d);
        }
        if (s.st == Damp) {
            // A melodic pair restarts together when the carrier has died away.
            const bool pair = !(s_[i | 1].car && s_[i & ~1].car);
            if (s.level >= 123 && !(eg_ & mask)) {
                if (!pair) start(s);
                else if (i & 1) { start(s); if (s_[i - 1].on) start(s_[i - 1]); }
            }
        } else if (s.st == Attack) { if (s.level == 0) s.st = Decay; }
        else if (s.st == Decay) { if (s.level >> 3 == s.sl) s.st = Sustain; }
    }
    // 13-bit signed output of one operator for a 10-bit phase.
    int wave(const Slot& s, uint32_t ph) const {
        if (s.level > 123 && !(reg_[15] & 1)) return 0;
        if ((ph & 512) && s.half) return 0;
        const int att = std::min(127, ((reg_[15] & 1) ? 0 : s.level) + s.tl + (s.am ? am_ >> 3 : 0));
        const uint32_t v = logsin_[(ph & 256) ? ~ph & 255 : ph & 255] + uint32_t(att << 4);
        const int o = exp_[v & 255] >> (v >> 8);
        return ((ph & 512) ? ~o : o) * 2;
    }
    int modulator(int c) {
        Slot& m = s_[c * 2];
        const int fb = m.fb ? (m.out[0] + m.out[1]) >> (9 - m.fb) : 0;
        m.out[1] = m.out[0];
        return m.out[0] = wave(m, (m.ph >> 9) + uint32_t(fb));
    }
    int voice(int c) { const int m = modulator(c); Slot& k = s_[c * 2 + 1]; return wave(k, (k.ph >> 9) + uint32_t(m)); }
    int drumVoices() {
        const Slot &hh = s_[14], &sd = s_[15], &tm = s_[16], &cy = s_[17];
        const uint32_t h = hh.ph >> 9, c = cy.ph >> 9;
        const bool mix = ((h >> 2 ^ h >> 7) | (h >> 3 ^ c >> 5) | (c >> 3 ^ c >> 5)) & 1, n = noise_ & 1;
        if (noise_ & 1) noise_ ^= 0x800200;
        noise_ >>= 1;
        int o = voice(6);
        o += wave(hh, mix ? (n ? 0x2D0 : 0x234) : (n ? 0x034 : 0x0D0));
        o += wave(sd, (sd.ph >> 17 & 1) ? (n ? 0x300 : 0x200) : (n ? 0x000 : 0x100));
        o += wave(tm, tm.ph >> 9);
        o += wave(cy, mix ? 0x300 : 0x100);
        return o >> 3;                                            // drums are output in two time slots
    }

    bool vrc7_;
    uint8_t reg_[64] = {};
    Slot s_[18];
    uint32_t eg_ = 0, pm_ = 0, noise_ = 1;
    int am_ = 0; bool amDown_ = false;
    uint16_t logsin_[256], exp_[256];
};

} // namespace fast
