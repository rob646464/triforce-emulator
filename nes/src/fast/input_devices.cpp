// NES / Famicom input peripherals. Protocols follow the nesdev wiki pages
// "Input devices" and the device pages linked from it; comments cite the
// behaviours that matter for timing.
#include "input_devices.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fast {

namespace {

constexpr double kCpuHz = 1789772.727;     // NTSC CPU clock

// ----------------------------------------------------------------- serial base
// Strobe-latched shift registers on one or two data lines of one port. While
// OUT0 is high the report is reloaded continuously (reads return bit 0); each
// /OE rising edge with OUT0 low shifts it, shifting in `fill`.
class SerialDev : public Peripheral {
public:
    SerialDev(int port, int lineA, int lineB = -1) : port_(port), lineA_(lineA), lineB_(lineB) {}
    void out(uint8_t o) override {
        bool s = o & 1;
        if (s || strobe_) load();
        if (strobe_ && !s) latched();
        strobe_ = s;
        outBits_ = o;
    }
    void clock(int p) override {
        if (p != port_ || strobe_) return;
        a_ = (a_ >> 1) | (fill_ ? 1ull << 63 : 0);
        b_ = (b_ >> 1) | (fill_ ? 1ull << 63 : 0);
    }
    uint8_t read(int p) override {
        if (p != port_) return 0;
        if (strobe_) load();
        uint8_t v = uint8_t((a_ & 1) << lineA_);
        if (lineB_ >= 0) v |= uint8_t((b_ & 1) << lineB_);
        return v;
    }
    void host(const HostInput& h) override { update(h); if (strobe_) load(); }

protected:
    // Bit i of a/b = value of read i after the strobe.
    virtual void report(uint64_t& a, uint64_t& b) = 0;
    virtual void update(const HostInput& h) = 0;
    virtual void latched() {}
    void load() { uint64_t a = 0, b = 0; report(a, b); a_ = a; b_ = b; }
    int port_, lineA_, lineB_;
    bool strobe_ = false, fill_ = true;
    uint8_t outBits_ = 0;
    uint64_t a_ = ~0ull, b_ = ~0ull;
};

// Standard controller (CD4021): 8 buttons then 1s (official pads).
class PadDev : public SerialDev {
public:
    PadDev(int port, int line, int pad, uint8_t mask = 0xFF) : SerialDev(port, line), pad_(pad), mask_(mask) {}
protected:
    void report(uint64_t& a, uint64_t&) override { a = ~0xFFull | btn_; }
    void update(const HostInput& h) override { btn_ = h.pad[size_t(pad_)] & mask_; }
    int pad_;
    uint8_t mask_, btn_ = 0;
};

// Four Score (D0; $4016 signature bit 19, $4017 bit 18) and Hori 4 Players
// Adapter in 4-player mode (D1; $4016 bit 18, $4017 bit 19): reads 0-7 pad
// 1/2, 8-15 pad 3/4, 16-23 signature, then 1s. One device per port.
class MultitapDev : public SerialDev {
public:
    MultitapDev(int port, int line, int sigBit) : SerialDev(port, line), sig_(sigBit) {}
protected:
    void report(uint64_t& a, uint64_t&) override {
        a = uint64_t(p1_) | uint64_t(p2_) << 8 | 1ull << sig_ | ~0xFFFFFFull;
    }
    void update(const HostInput& h) override { p1_ = h.pad[size_t(port_)]; p2_ = h.pad[size_t(port_) + 2]; }
    int sig_;
    uint8_t p1_ = 0, p2_ = 0;
};

// NES Power Pad: D3 = sensors 2,1,5,9,6,10,11,7; D4 = 4,3,12,8 then 1s
// (1 = pressed). Host grid bit r*4+c is the sensor at row r, column c as the
// player sees the mat; side A is side B mirrored left-right.
uint16_t gridKeys(const HostInput& h) {
    uint16_t g = 0;
    for (int i = 0; i < 12; i++) if (h.btn[size_t(HostBtn::PowerPad1) + size_t(i)]) g |= uint16_t(1 << i);
    return g;
}
// Sensor number (1-12) -> pressed.
bool sensorDown(uint16_t grid, bool sideA, int n) {
    int r = (n - 1) / 4, c = (n - 1) % 4;
    if (sideA) c = 3 - c;
    return grid >> (r * 4 + c) & 1;
}

class PowerPadDev : public SerialDev {
public:
    PowerPadDev(int port, bool sideA) : SerialDev(port, 3, 4), sideA_(sideA) {}
protected:
    void report(uint64_t& a, uint64_t& b) override {
        static const int d3[8] = {2, 1, 5, 9, 6, 10, 11, 7}, d4[4] = {4, 3, 12, 8};
        a = ~0xFFull; b = ~0xFull;
        for (int i = 0; i < 8; i++) if (sensorDown(grid_, sideA_, d3[i])) a |= 1ull << i;
        for (int i = 0; i < 4; i++) if (sensorDown(grid_, sideA_, d4[i])) b |= 1ull << i;
    }
    void update(const HostInput& h) override { grid_ = gridKeys(h); }
    bool sideA_;
    uint16_t grid_ = 0;
};

// Family Trainer mat: OUT2/OUT1/OUT0 = 1 ignores the top/middle/bottom row;
// $4017 D4..D1 = columns 1..4 (sensors 1,5,9 / 2,6,10 / ...), 0 = pressed.
class FamilyTrainerDev : public Peripheral {
public:
    explicit FamilyTrainerDev(bool sideA) : sideA_(sideA) {}
    void out(uint8_t o) override { ignore_ = o & 7; }
    uint8_t read(int p) override {
        if (p != 1) return 0;
        uint8_t v = 0x1E;
        for (int r = 0; r < 3; r++) {
            if (ignore_ >> (2 - r) & 1) continue;
            for (int c = 0; c < 4; c++)
                if (sensorDown(grid_, sideA_, r * 4 + c + 1)) v &= uint8_t(~(0x10 >> c));
        }
        return v;
    }
    void host(const HostInput& h) override { grid_ = gridKeys(h); }
private:
    bool sideA_;
    uint8_t ignore_ = 0;
    uint16_t grid_ = 0;
};

// Light guns: NES Zapper on a port, Famicom light gun ($4017 D3/D4) and the
// Bandai Hyper Shot (trigger reads 1 only while fully pulled).
class ZapperDev : public Peripheral {
public:
    ZapperDev(Nes& nes, int port, bool bandai) : port_(port), z_(nes) { z_.setReleaseHold(!bandai); }
    uint8_t read(int p) override { return p == port_ ? z_.read() : 0; }
    void host(const HostInput& h) override {
        z_.setAim(h.mouseX, h.mouseY, h.mouseOn);
        z_.setTrigger(h.mouseL || h.b(HostBtn::ZapperTrigger));
    }
    Zapper& zapper() { return z_; }
private:
    int port_;
    Zapper z_;
};

// Arkanoid "Vaus" controller. A rising edge on OUT0 starts a conversion that
// lasts longer the further right the knob is turned (up to ~7 ms); it cannot
// complete while OUT0 is high. When it completes the 8-bit result is loaded
// into the shift register; until then reads return the previous result
// (games read right after the strobe that starts the next conversion). Data
// is MSB first and inverted on the wire.
class ArkanoidDev : public Peripheral {
public:
    enum Kind { Nes1, Fc, Fc2 };
    ArkanoidDev(Nes& nes, Kind k, int port) : nes_(nes), kind_(k), port_(port) {}
    void out(uint8_t o) override {
        bool s = o & 1;
        poll();                         // completions up to now (OUT0 still at its old level)
        if (s && !out0_)
            for (auto& u : u_) if (!u.converting) { u.converting = true; u.done = nes_.cpuCycles() + convCycles(u.value); }
        out0_ = s;
        poll();
    }
    void clock(int p) override {
        if (p != dataPort()) return;
        poll();
        for (auto& u : u_) u.shift = uint16_t(u.shift << 1);
    }
    uint8_t read(int p) override {
        poll();
        auto bit = [](const Unit& u) { return uint8_t((~u.shift >> 7) & 1); };
        switch (kind_) {
        case Nes1:
            return p == port_ ? uint8_t((u_[0].fire ? 0x08 : 0) | bit(u_[0]) << 4) : 0;
        case Fc:
        case Fc2:
            if (p == 0) return u_[0].fire ? 0x02 : 0;
            if (kind_ == Fc) return uint8_t(bit(u_[0]) << 1);
            return uint8_t(bit(u_[0]) << 1 | (u_[1].fire ? 0x08 : 0) | bit(u_[1]) << 4);
        }
        return 0;
    }
    void host(const HostInput& h) override {
        // Knob 1: mouse X over the picture (0x54 at the left edge, 0xF4 at the right).
        // Left/Right buttons turn it 4 steps per frame.
        if (h.mouseOn && (h.mouseDx || h.mouseX != lastMouseX_ || !lastMouseOn_))
            u_[0].value = uint8_t(0x54 + std::clamp(h.mouseX, 0, 255) * 0xA0 / 255);
        lastMouseX_ = h.mouseX; lastMouseOn_ = h.mouseOn;
        auto turn = [](Unit& u, bool l, bool r) {
            u.value = uint8_t(std::clamp(u.value + (r ? 4 : 0) - (l ? 4 : 0), 0x54, 0xF4));
        };
        turn(u_[0], h.b(HostBtn::ArkanoidLeft), h.b(HostBtn::ArkanoidRight));
        u_[0].fire = h.mouseL || h.b(HostBtn::ArkanoidFire);
        // Knob 2 (Arkanoid II).
        turn(u_[1], h.b(HostBtn::Arkanoid2Left), h.b(HostBtn::Arkanoid2Right));
        u_[1].fire = h.b(HostBtn::Arkanoid2Fire);
    }
private:
    struct Unit { uint8_t value = 0xA4; bool fire = false, converting = false; uint64_t done = 0; uint16_t shift = 0; };
    static uint64_t convCycles(uint8_t v) { return 1000 + uint64_t(v) * 44; }   // 0xF4 -> ~6.6 ms
    int dataPort() const { return kind_ == Nes1 ? port_ : 1; }
    void poll() {
        uint64_t now = nes_.cpuCycles();
        for (auto& u : u_)
            if (u.converting && now >= u.done && !out0_) { u.converting = false; u.shift = u.value; }
    }
    Nes& nes_;
    Kind kind_;
    int port_;
    bool out0_ = false;
    int lastMouseX_ = -1;
    bool lastMouseOn_ = false;
    Unit u_[2];
};

// Hori Track: $4016 D1: embedded pad (8 bits), then Y and X as inverted
// signed nibbles MSB first, then the status byte (speed/rotation switches,
// ID), then 0s.
class HoriTrackDev : public SerialDev {
public:
    HoriTrackDev() : SerialDev(0, 1) { fill_ = false; }
protected:
    void report(uint64_t& a, uint64_t&) override {
        int dx = std::clamp(dx_, -8, 7), dy = std::clamp(dy_, -8, 7);
        uint8_t nib = uint8_t(((~dy & 0xF) << 4) | (~dx & 0xF));     // MSB first
        uint64_t v = btn_;
        for (int i = 0; i < 8; i++) if (nib >> (7 - i) & 1) v |= 1ull << (8 + i);
        v |= uint64_t(0x09) << 16;
        a = v;
    }
    void latched() override { dx_ = dy_ = 0; }
    void update(const HostInput& h) override {
        btn_ = h.pad[0];
        dx_ = std::clamp(dx_ + h.mouseDx, -64, 64);
        dy_ = std::clamp(dy_ + h.mouseDy, -64, 64);
    }
    uint8_t btn_ = 0;
    int dx_ = 0, dy_ = 0;
};

// Coconuts Japan pachinko controller: $4016 D1: pad (8 bits), 1, the 7-bit
// dial inverted MSB first, then 1s. The dial (0-$63 used by games) follows
// the mouse X while the left button is held and springs back otherwise.
class PachinkoDev : public SerialDev {
public:
    PachinkoDev() : SerialDev(0, 1) {}
protected:
    void report(uint64_t& a, uint64_t&) override {
        uint64_t v = uint64_t(btn_) | 1ull << 8 | ~0xFFFFull;
        for (int i = 0; i < 7; i++) if (!(dial_ >> (6 - i) & 1)) v |= 1ull << (9 + i);
        a = v;
    }
    void update(const HostInput& h) override {
        btn_ = h.pad[0];
        int target = h.mouseL && h.mouseOn ? std::clamp(h.mouseX, 0, 255) * 0x63 / 255 : 0;
        if (h.b(HostBtn::PachinkoFull)) target = 0x63;
        dial_ = uint8_t(target);
    }
    uint8_t btn_ = 0, dial_ = 0;
};

// Jissen Mahjong controller: OUT1 + 2*OUT2 selects a row, latched by the
// strobe; 8 bits on $4017 D1, 1 = held, then 1s. Row 0 (none selected) is
// the OR of rows 1 and 2 (no diodes).
class MahjongDev : public SerialDev {
public:
    MahjongDev() : SerialDev(1, 1) {}
protected:
    void report(uint64_t& a, uint64_t&) override {
        // Tile letters (0 = none): row 1 = -, -, N..I; row 2 = H..A.
        static const char row1[8] = {0, 0, 'N', 'M', 'L', 'K', 'J', 'I'};
        static const char row2[8] = {'H', 'G', 'F', 'E', 'D', 'C', 'B', 'A'};
        auto tile = [&](char c) { return c && h_.b(HostBtn(int(HostBtn::MahjongA) + (c - 'A'))); };
        int row = (outBits_ >> 1) & 3;
        uint64_t v = ~0xFFull;
        for (int i = 0; i < 8; i++) {
            bool on = false;
            if (row == 1 || row == 0) on |= tile(row1[i]);
            if (row == 2 || row == 0) on |= tile(row2[i]);
            if (row == 3) {
                // empty, Ron, Riichi, Chii, Pon, Kan, Start, Select
                static const HostBtn k3[8] = {HostBtn::Count, HostBtn::MahjongRon, HostBtn::MahjongRiichi,
                                              HostBtn::MahjongChii, HostBtn::MahjongPon, HostBtn::MahjongKan,
                                              HostBtn::MahjongStart, HostBtn::MahjongSelect};
                on = k3[i] != HostBtn::Count && h_.b(k3[i]);
            }
            if (on) v |= 1ull << i;
        }
        a = v;
    }
    void update(const HostInput& h) override { h_ = h; }
    HostInput h_;
};

// Top Rider bike: $4017 D3 = turbo,0,0,0,fast,slow,start,select; D4 = 1,
// tilt right, tilt left, steer right, steer left, brake, gear (1 = high),
// wheelie; then 0s.
class TopRiderDev : public SerialDev {
public:
    TopRiderDev() : SerialDev(1, 3, 4) { fill_ = false; }
protected:
    void report(uint64_t& a, uint64_t& b) override {
        auto k = [&](HostBtn x) { return uint64_t(h_.b(x)); };
        // One throttle position at a time: turbo, then fast, then slow.
        uint64_t turbo = k(HostBtn::RiderTurbo), fast = !turbo && k(HostBtn::RiderFast),
                 slow = !turbo && !fast && k(HostBtn::RiderSlow);
        a = turbo | fast << 4 | slow << 5 | k(HostBtn::RiderStart) << 6 | k(HostBtn::RiderSelect) << 7;
        b = 1 | k(HostBtn::RiderTiltRight) << 1 | k(HostBtn::RiderTiltLeft) << 2 | k(HostBtn::RiderSteerRight) << 3 |
            k(HostBtn::RiderSteerLeft) << 4 | k(HostBtn::RiderBrake) << 5 | uint64_t(gearHigh_) << 6 |
            k(HostBtn::RiderWheelie) << 7;
    }
    void update(const HostInput& h) override {
        bool g = h.b(HostBtn::RiderGear);
        if (g && !gearKey_) gearHigh_ = !gearHigh_;
        gearKey_ = g;
        h_ = h;
    }
    HostInput h_;
    bool gearHigh_ = false, gearKey_ = false;
};

// Party Tap: strobe-latched; reads 1 and 2 return buttons 1-3 / 4-6 on
// $4017 D2-D4 (1 = pressed), later reads the detection value $14.
class PartyTapDev : public Peripheral {
public:
    void out(uint8_t o) override { strobe_ = o & 1; if (strobe_) n_ = 0; }
    void clock(int p) override { if (p == 1 && !strobe_ && n_ < 2) n_++; }
    uint8_t read(int p) override {
        if (p != 1) return 0;
        if (n_ >= 2) return 0x14;
        return uint8_t(((btn_ >> (3 * n_)) & 7) << 2);
    }
    void host(const HostInput& h) override {
        btn_ = 0;
        for (int i = 0; i < 6; i++) if (h.btn[size_t(HostBtn::PartyTap1) + size_t(i)]) btn_ |= uint8_t(1 << i);
    }
private:
    bool strobe_ = false;
    int n_ = 0;
    uint8_t btn_ = 0;
};

// Konami Hyper Shot: OUT1 = 0 enables player 1, OUT2 = 0 player 2; $4017
// D1 = P1 run, D2 = P1 jump, D3 = P2 run, D4 = P2 jump (1 = pressed).
class KonamiHyperShotDev : public Peripheral {
public:
    void out(uint8_t o) override { o_ = o; }
    uint8_t read(int p) override {
        if (p != 1) return 0;
        uint8_t v = 0;
        if (!(o_ & 2)) v |= uint8_t((pad_[0] & 1 ? 0x02 : 0) | (pad_[0] & 2 ? 0x04 : 0));
        if (!(o_ & 4)) v |= uint8_t((pad_[1] & 1 ? 0x08 : 0) | (pad_[1] & 2 ? 0x10 : 0));
        return v;
    }
    void host(const HostInput& h) override { pad_[0] = h.pad[0]; pad_[1] = h.pad[1]; }
private:
    uint8_t o_ = 0, pad_[2] = {};
};

// Exciting Boxing punching bag: OUT1 selects the sensor group; $4017 D1-D4,
// 0 = hit. Group 0: left hook, move right, move left, right hook; group 1:
// left jab, body, right jab, straight.
class BoxingDev : public Peripheral {
public:
    void out(uint8_t o) override { sel_ = (o >> 1) & 1; }
    uint8_t read(int p) override {
        if (p != 1) return 0;
        size_t first = size_t(sel_ ? HostBtn::BoxLeftJab : HostBtn::BoxLeftHook);
        uint8_t v = 0;
        for (size_t i = 0; i < 4; i++) if (!h_.btn[first + i]) v |= uint8_t(2 << i);
        return v;
    }
    void host(const HostInput& h) override { h_ = h; }
private:
    uint8_t sel_ = 0;
    HostInput h_;
};

// Oeka Kids tablet. OUT0 = S (0 latch, 1 read mode), OUT1 = A (advance on a
// 0->1 edge while S = 1). $4017 D3 = inverted report bit while S = 1 (0 when
// S = 0). $4017 D2 is the MCU's handshake: it reads 1 only while S = 1 and
// A = 0, and follows changes of S/A ~120 CPU cycles late. (The games wait
// for D2 = 0 after S = 0 and after A = 1, and for D2 = 1 after A = 0, with a
// 256-poll timeout; the wiki's wording of this bit is inverted.) Report (18
// bits, MSB first): X (0-239), Y (0-255), touch, click.
class OekaKidsDev : public Peripheral {
public:
    explicit OekaKidsDev(Nes& nes) : nes_(nes) {}
    void out(uint8_t o) override {
        bool s = o & 1, a = (o >> 1) & 1;
        if (!s) latch();
        else if (a && !a_) buf_ <<= 1;
        bool target = s && !a;
        if (target != ackTarget_) { ackPrev_ = ackLevel(); ackTarget_ = target; ackAt_ = nes_.cpuCycles() + kAck; }
        s_ = s; a_ = a;
    }
    uint8_t read(int p) override {
        if (p != 1) return 0;
        uint8_t v = ackLevel() ? 0x04 : 0;
        if (s_ && !(buf_ & 0x40000)) v |= 0x08;
        return v;
    }
    void host(const HostInput& h) override { h_ = h; if (!s_) latch(); }
private:
    void latch() {
        int x = std::clamp((h_.mouseX + 8) * 240 / 256, 0, 239);
        int y = std::clamp((h_.mouseY - 14) * 256 / 240, 0, 255);
        bool touch = h_.mouseOn && h_.mouseL;
        bool click = h_.mouseR || h_.b(HostBtn::OekaClick);
        buf_ = uint32_t(x) << 10 | uint32_t(y) << 2 | (touch ? 2u : 0u) | (click ? 1u : 0u);
    }
    bool ackLevel() const { return nes_.cpuCycles() >= ackAt_ ? ackTarget_ : ackPrev_; }
    static constexpr uint64_t kAck = 120;
    Nes& nes_;
    HostInput h_;
    bool s_ = false, a_ = false, ackTarget_ = false, ackPrev_ = false;
    uint64_t ackAt_ = 0;
    uint32_t buf_ = 0;
};

// Keyboard matrix scanned through OUT0-2: OUT0 = 1 resets to row 0,
// OUT1 selects the column (a 1->0 edge advances the row), OUT2 enables the
// matrix. $4017 D1-D4: 0 = pressed.
//   Family BASIC (HVC-007): 9 rows + a keyless 10th row, then wraps; reads 0
//   while disabled.
//   Subor: 13 rows; rows advance only while enabled; reads $1E while disabled.
class KeyboardDev : public Peripheral {
public:
    enum Kind { Family, Subor };
    explicit KeyboardDev(Kind k) : kind_(k) {}
    void out(uint8_t o) override {
        int col = (o >> 1) & 1;
        bool en = o & 4;
        if (kind_ == Family) {
            if (!col && col_) row_ = (row_ + 1) % 10;
            if (o & 1) row_ = 0;
        } else {
            if (o & 1) { row_ = 0; col = 0; }
            else if (en && !col && col_) row_ = (row_ + 1) % 13;
        }
        col_ = col; en_ = en;
    }
    uint8_t read(int p) override {
        if (p != 1) return 0;
        if (!en_) return kind_ == Family ? 0 : 0x1E;
        return uint8_t(~(keys(row_, col_) << 1) & 0x1E);
    }
    void host(const HostInput& h) override { h_ = h; }
private:
    // Bit i of the result = D(i+1); 1 = pressed.
    uint8_t keys(int row, int col) const;
    Kind kind_;
    int row_ = 0, col_ = 0;
    bool en_ = false;
    HostInput h_;
};

// Family BASIC keyboard: per row, column 0 then column 1, keys for D1..D4.
// Each entry lists up to two PC keys (virtual-key codes).
struct KeyDef { uint8_t vk1, vk2; };
constexpr KeyDef kFamilyKeys[9][2][4] = {
    {{{vk::F8}, {vk::Return}, {vk::Oem4}, {vk::Oem6}},                       // F8 RETURN [ ]
     {{vk::Capital, vk::RMenu}, {vk::RShift}, {vk::Oem5}, {vk::Pause, vk::F9}}},  // KANA RSHIFT YEN STOP
    {{{vk::F7}, {vk::Oem3}, {vk::Oem7}, {vk::Oem1}},                        // F7 @ : ;
     {{vk::End, vk::Oem102}, {vk::Oem2}, {vk::OemMinus}, {vk::OemPlus}}},    // _ / - ^
    {{{vk::F6}, {'O'}, {'L'}, {'K'}}, {{vk::OemPeriod}, {vk::OemComma}, {'P'}, {'0'}}},
    {{{vk::F5}, {'I'}, {'U'}, {'J'}}, {{'M'}, {'N'}, {'9'}, {'8'}}},
    {{{vk::F4}, {'Y'}, {'G'}, {'H'}}, {{'B'}, {'V'}, {'7'}, {'6'}}},
    {{{vk::F3}, {'T'}, {'R'}, {'D'}}, {{'F'}, {'C'}, {'5'}, {'4'}}},
    {{{vk::F2}, {'W'}, {'S'}, {'A'}}, {{'X'}, {'Z'}, {'E'}, {'3'}}},
    {{{vk::F1}, {vk::Escape}, {'Q'}, {vk::LControl}},                        // F1 ESC Q CTR
     {{vk::LShift}, {vk::LMenu, vk::Tab}, {'1'}, {'2'}}},                    // LSHIFT GRPH 1 2
    {{{vk::Home}, {vk::Up}, {vk::Right}, {vk::Left}},                       // CLR-HOME UP RIGHT LEFT
     {{vk::Down}, {vk::Space}, {vk::Delete, vk::Back}, {vk::Insert}}},       // DOWN SPACE DEL INS
};

// Subor keyboard matrix (13 rows x 2 columns x 4 bits, D1 first).
constexpr uint8_t N_ = 0;   // no key
constexpr uint8_t kSuborKeys[13][8] = {
    {'4', 'G', 'F', 'C', vk::F2, 'E', '5', 'V'},
    {'2', 'D', 'S', vk::End, vk::F1, 'W', '3', 'X'},
    {vk::Insert, vk::Back, vk::Next, vk::Right, vk::F8, vk::Prior, vk::Delete, vk::Home},
    {'9', 'I', 'L', vk::OemComma, vk::F5, 'O', '0', vk::OemPeriod},
    {vk::Oem6, vk::Return, vk::Up, vk::Left, vk::F7, vk::Oem4, vk::Oem5, vk::Down},
    {'Q', vk::Capital, 'Z', vk::Tab, vk::Escape, 'A', '1', vk::Control},
    {'7', 'Y', 'K', 'M', vk::F4, 'U', '8', 'J'},
    {vk::OemMinus, vk::Oem1, vk::Oem7, vk::Oem2, vk::F6, 'P', vk::OemPlus, vk::Shift},
    {'T', 'H', 'N', vk::Space, vk::F3, 'R', '6', 'B'},
    {vk::Numpad0 + 6, N_, vk::Numpad0 + 4, vk::Numpad0 + 8, N_, N_, N_, N_},
    {vk::Menu, vk::Numpad0 + 4, vk::Numpad0 + 7, vk::F11, vk::F12, vk::Numpad0 + 1, vk::Numpad0 + 2, vk::Numpad0 + 8},
    {vk::Subtract, vk::Add, vk::Multiply, vk::Numpad0 + 9, vk::F10, vk::Numpad0 + 5, vk::Divide, vk::NumLock},
    {vk::Oem3, vk::Numpad0 + 6, vk::Pause, vk::Space, vk::F9, vk::Numpad0 + 3, vk::Decimal, vk::Numpad0},
};

uint8_t KeyboardDev::keys(int row, int col) const {
    uint8_t r = 0;
    if (kind_ == Family) {
        if (row >= 9) return 0;
        for (int i = 0; i < 4; i++) {
            const KeyDef& k = kFamilyKeys[row][col][i];
            if ((k.vk1 && h_.key(k.vk1)) || (k.vk2 && h_.key(k.vk2))) r |= uint8_t(1 << i);
        }
        // Either physical Shift counts as LSHIFT unless RSHIFT is held alone.
        if (row == 7 && col == 1 && h_.key(vk::Shift) && !h_.key(vk::RShift)) r |= 1;
        return r;
    }
    for (int i = 0; i < 4; i++) {
        uint8_t k = kSuborKeys[row][col * 4 + i];
        if (k && h_.key(k)) r |= uint8_t(1 << i);
    }
    if (row == 9 && col == 1) r |= 1;    // "extended keyboard" flag
    return r;
}

// Famicom controller 2 microphone: $4016 D2, an immediate 1-bit level. A
// voice is noisy, so while active it reads 1 with short dips (games look for
// level changes as well as levels).
class MicDev : public Peripheral {
public:
    explicit MicDev(Nes& nes) : nes_(nes) {}
    uint8_t read(int p) override {
        if (p != 0 || !on_) return 0;
        return (nes_.cpuCycles() / 1500) % 7 == 0 ? 0 : 0x04;
    }
    void host(const HostInput& h) override { on_ = h.mic; }
private:
    Nes& nes_;
    bool on_ = false;
};

} // namespace

// ================================================================ DataRecorder
double DataRecorder::positionSeconds() const {
    if (state_ == State::Stopped) return 0;
    return double(nes_.cpuCycles() - start_) / kCpuHz;
}

void DataRecorder::play() { stop(); state_ = State::Playing; start_ = nes_.cpuCycles(); }
void DataRecorder::record() { stop(); tape_.clear(); state_ = State::Recording; start_ = nes_.cpuCycles(); }
void DataRecorder::stop() { if (state_ == State::Recording) catchUp(); state_ = State::Stopped; }

void DataRecorder::catchUp() {
    size_t want = size_t(double(nes_.cpuCycles() - start_) * kRate / kCpuHz);
    if (want > size_t(kRate) * 3600) return;      // 1 hour cap
    tape_.resize(std::max(tape_.size(), want), uint8_t(out_ & 1));
}

void DataRecorder::out(uint8_t o) {
    if (state_ == State::Recording) catchUp();
    out_ = o;
}

uint8_t DataRecorder::read(int port) {
    if (port != 0 || state_ != State::Playing || !(out_ & 4)) return 0;
    size_t i = size_t(double(nes_.cpuCycles() - start_) * kRate / kCpuHz);
    if (i >= tape_.size()) return 0;
    return uint8_t(tape_[i] << 1);
}

static uint32_t rd32(const uint8_t* p) { return uint32_t(p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24); }
static uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

bool DataRecorder::loadWav(const std::vector<uint8_t>& f, std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    if (f.size() < 44 || memcmp(f.data(), "RIFF", 4) || memcmp(f.data() + 8, "WAVE", 4)) return fail("not a WAV file");
    int fmt = 0, ch = 0, bits = 0;
    uint32_t rate = 0;
    const uint8_t* data = nullptr;
    size_t dataLen = 0;
    for (size_t p = 12; p + 8 <= f.size();) {
        uint32_t len = rd32(&f[p + 4]);
        const uint8_t* body = &f[p + 8];
        size_t avail = std::min<size_t>(len, f.size() - p - 8);
        if (!memcmp(&f[p], "fmt ", 4) && avail >= 16) {
            fmt = rd16(body); ch = rd16(body + 2); rate = rd32(body + 4); bits = rd16(body + 14);
        } else if (!memcmp(&f[p], "data", 4)) { data = body; dataLen = avail; }
        p += 8 + len + (len & 1);
    }
    if (fmt != 1 || ch < 1 || (bits != 8 && bits != 16) || !rate || !data) return fail("unsupported WAV (need PCM 8/16-bit)");
    size_t frame = size_t(ch) * size_t(bits / 8);
    size_t n = dataLen / frame;
    std::vector<int> s(n);
    double mean = 0;
    for (size_t i = 0; i < n; i++) {
        const uint8_t* q = data + i * frame;
        s[i] = bits == 8 ? (int(q[0]) - 128) * 256 : int(int16_t(rd16(q)));
        mean += s[i];
    }
    if (n) mean /= double(n);
    size_t out = size_t(double(n) * kRate / rate);
    tape_.assign(out, 0);
    for (size_t i = 0; i < out; i++) {
        size_t j = std::min(n - 1, size_t(double(i) * rate / kRate));
        tape_[i] = s[j] > mean ? 1 : 0;
    }
    state_ = State::Stopped;
    return true;
}

std::vector<uint8_t> DataRecorder::saveWav() const {
    std::vector<uint8_t> w(44 + tape_.size());
    auto put32 = [&](size_t o, uint32_t v) { for (int i = 0; i < 4; i++) w[o + size_t(i)] = uint8_t(v >> (8 * i)); };
    auto put16 = [&](size_t o, uint16_t v) { w[o] = uint8_t(v); w[o + 1] = uint8_t(v >> 8); };
    memcpy(&w[0], "RIFF", 4); put32(4, uint32_t(36 + tape_.size()));
    memcpy(&w[8], "WAVEfmt ", 8); put32(16, 16); put16(20, 1); put16(22, 1);
    put32(24, kRate); put32(28, kRate); put16(32, 1); put16(34, 8);
    memcpy(&w[36], "data", 4); put32(40, uint32_t(tape_.size()));
    for (size_t i = 0; i < tape_.size(); i++) w[44 + i] = tape_[i] ? 0xC0 : 0x40;
    return w;
}

// ================================================================ TurboFile
void TurboFile::out(uint8_t o) {
    uint32_t base = uint32_t(bank_) * kBank;
    if (!(o & 2)) pos_ = 0;                                  // /reset
    if (!(o & 4) && (last_ & 4)) {                           // clock falling edge
        uint8_t& b = data_[base + pos_ / 8];
        uint8_t m = uint8_t(1 << (pos_ % 8));
        uint8_t nb = uint8_t((b & ~m) | ((o & 1) ? m : 0));
        if (nb != b) { b = nb; dirty_ = true; }
        pos_ = (pos_ + 1) % (kBank * 8);
    }
    last_ = o;
}

uint8_t TurboFile::read(int port) {
    if (port != 1) return 0;
    uint32_t base = uint32_t(bank_) * kBank;
    return uint8_t(((data_[base + pos_ / 8] >> (pos_ % 8)) & 1) << 2);
}

// ================================================================ BattleBox
// Data is stored as the game sends/receives it (the inversions on the W and
// R lines cancel; an erased cell reads 0).
void BattleBox::out(uint8_t o) {
    if ((o & 1) && !(last_ & 1)) {          // clock rising edge: shift in W
        in_ = uint16_t((in_ & ~(1u << bitPos_)) | (uint32_t(w_) << bitPos_));
        if (++bitPos_ > 15) {
            int base = chip_ ? 0x80 : 0;
            if (isWrite_) {
                int a = base | addr_;
                data_[size_t(a) * 2] = uint8_t(in_); data_[size_t(a) * 2 + 1] = uint8_t(in_ >> 8);
                isWrite_ = false; dirty_ = true;
            } else {
                isRead_ = false;
                uint8_t a = in_ & 0x7F;
                uint8_t cmd = uint8_t(((in_ >> 8) & 0x7F) ^ 0x7F);
                switch (cmd) {
                case 0x01: addr_ = a; isRead_ = true; break;                         // read
                case 0x06: if (writeEnabled_) { addr_ = a; isWrite_ = true; } break; // program
                case 0x0C: if (writeEnabled_) { std::fill(data_.begin(), data_.end(), 0); dirty_ = true; } break;
                case 0x09: writeEnabled_ = true; break;
                case 0x0B: writeEnabled_ = false; break;
                default: break;
                }
            }
            bitPos_ = 0;
        }
    }
    last_ = o;
}

uint8_t BattleBox::read(int port) {
    if (port != 1) return 0;
    if (last_ & 1) { chip_ ^= 1; in_ = 0; bitPos_ = 0; }
    w_ ^= 1;
    uint8_t r = 0;
    if (isRead_) r = uint8_t(((word((chip_ ? 0x80 : 0) | addr_) >> bitPos_) & 1) << 3);
    return uint8_t(r | w_ << 4);
}

// ================================================================ BarcodeBattler
bool BarcodeBattler::scan(const std::string& digits) {
    std::string d;
    for (char c : digits) if (c >= '0' && c <= '9') d += c;
    if (d.empty() || d.size() > 13) return false;
    size_t want = d.size() <= 8 ? 8 : 13;
    d.insert(0, want - d.size(), '0');
    std::string msg = d + "EPOCH\r\n";
    msg.insert(0, 20 - msg.size(), ' ');
    bits_.clear();
    for (char c : msg) {
        bits_.push_back(1);                                   // start bit
        for (int j = 0; j < 8; j++) bits_.push_back(uint8_t(~(uint8_t(c) >> j) & 1));
        bits_.push_back(0);                                   // stop bit
    }
    start_ = nes_.cpuCycles();
    return true;
}

uint8_t BarcodeBattler::read(int port) {
    if (port != 1 || bits_.empty()) return 0;
    size_t i = size_t(double(nes_.cpuCycles() - start_) * 1200.0 / kCpuHz);
    return i < bits_.size() ? uint8_t(bits_[i] << 2) : 0;
}

// ================================================================ the bus
namespace {
class PortMux : public InputDevice {
public:
    PortMux(InputBus& bus, int port) : bus_(bus), port_(port) {}
    void setStrobe(bool) override {}
    void setOut(uint8_t o) override { if (port_ == 0) bus_.out(o); }
    void clock() override { bus_.clock(port_); }
    uint8_t read() override { return bus_.read(port_); }
private:
    InputBus& bus_;
    int port_;
};

class ProxyDev : public Peripheral {     // non-owning wrapper for persistent devices
public:
    explicit ProxyDev(Peripheral& p) : p_(p) {}
    void out(uint8_t o) override { p_.out(o); }
    void clock(int port) override { p_.clock(port); }
    uint8_t read(int port) override { return p_.read(port); }
    void host(const HostInput& h) override { p_.host(h); }
private:
    Peripheral& p_;
};
} // namespace

InputBus::InputBus(Nes& nes)
    : nes_(nes), tape_(std::make_unique<DataRecorder>(nes)), turbo_(std::make_unique<TurboFile>()),
      battle_(std::make_unique<BattleBox>()) {}

InputBus::~InputBus() {
    // Detach the port devices that point back at this bus.
    if (nes_.input(0) && dynamic_cast<PortMux*>(nes_.input(0))) nes_.setInput(0, nullptr);
    if (nes_.input(1) && dynamic_cast<PortMux*>(nes_.input(1))) nes_.setInput(1, nullptr);
}

Zapper* InputBus::zapper(int i) { return i < int(zappers_.size()) ? zappers_[size_t(i)] : nullptr; }

void InputBus::configure(const InputConfig& c) {
    cfg_ = c;
    devs_.clear();
    zappers_.clear();
    barcode_.reset();
    auto add = [&](Peripheral* p) { devs_.emplace_back(p); };
    auto addZapper = [&](int port, bool bandai) {
        auto* z = new ZapperDev(nes_, port, bandai);
        zappers_.push_back(&z->zapper());
        add(z);
    };

    const ExpDev e = c.exp;
    const bool fourScore = e == ExpDev::FourScore;
    for (int p = 0; p < 2 && !fourScore; p++) {
        switch (c.port[p]) {
        case PortDev::None: break;
        case PortDev::Pad:
            if (e == ExpDev::Hori4P) break;      // the adapter's pads are players 1-4
            // Famicom controller 2 has no Select/Start.
            add(new PadDev(p, 0, p, c.famicom && p == 1 ? 0xF3 : 0xFF));
            break;
        case PortDev::Zapper: addZapper(p, false); break;
        case PortDev::PowerPadA: add(new PowerPadDev(p, true)); break;
        case PortDev::PowerPadB: add(new PowerPadDev(p, false)); break;
        case PortDev::ArkanoidNes: add(new ArkanoidDev(nes_, ArkanoidDev::Nes1, p)); break;
        case PortDev::Count: break;
        }
    }
    if (c.famicom) add(new MicDev(nes_));
    switch (e) {
    case ExpDev::None: case ExpDev::Count: break;
    case ExpDev::FourScore: add(new MultitapDev(0, 0, 19)); add(new MultitapDev(1, 0, 18)); break;
    case ExpDev::Hori4P: add(new MultitapDev(0, 1, 18)); add(new MultitapDev(1, 1, 19)); break;
    case ExpDev::FamicomPads: add(new PadDev(0, 1, 2)); add(new PadDev(1, 1, 3)); break;
    case ExpDev::FamilyKeyboard: add(new KeyboardDev(KeyboardDev::Family)); break;
    case ExpDev::SuborKeyboard: add(new KeyboardDev(KeyboardDev::Subor)); break;
    case ExpDev::FamilyTrainerA: add(new FamilyTrainerDev(true)); break;
    case ExpDev::FamilyTrainerB: add(new FamilyTrainerDev(false)); break;
    case ExpDev::ArkanoidFc: add(new ArkanoidDev(nes_, ArkanoidDev::Fc, 1)); break;
    case ExpDev::ArkanoidFc2: add(new ArkanoidDev(nes_, ArkanoidDev::Fc2, 1)); break;
    case ExpDev::OekaKids: add(new OekaKidsDev(nes_)); break;
    case ExpDev::FamicomZapper: addZapper(1, false); break;
    case ExpDev::BandaiHyperShot:
        addZapper(1, true);
        add(new PadDev(0, 1, 0, 0xFE));          // embedded pad on $4016 D1 (A never reads pressed)
        break;
    case ExpDev::KonamiHyperShot: add(new KonamiHyperShotDev()); break;
    case ExpDev::ExcitingBoxing: add(new BoxingDev()); break;
    case ExpDev::TopRider: add(new TopRiderDev()); break;
    case ExpDev::Pachinko: add(new PachinkoDev()); break;
    case ExpDev::Mahjong: add(new MahjongDev()); break;
    case ExpDev::PartyTap: add(new PartyTapDev()); break;
    case ExpDev::HoriTrack: add(new HoriTrackDev()); break;
    case ExpDev::TurboFile: add(new ProxyDev(*turbo_)); break;
    case ExpDev::BattleBox: add(new ProxyDev(*battle_)); break;
    case ExpDev::BarcodeBattler: barcode_ = std::make_unique<BarcodeBattler>(nes_); add(new ProxyDev(*barcode_)); break;
    }
    if (c.dataRecorder) add(new ProxyDev(*tape_));
    else tape_->stop();

    for (auto& d : devs_) { d->host(host_); d->out(out_); }
    nes_.setInput(0, std::make_unique<PortMux>(*this, 0));
    nes_.setInput(1, std::make_unique<PortMux>(*this, 1));
}

void InputBus::setHost(const HostInput& h) {
    host_ = h;
    for (auto& d : devs_) d->host(h);
    host_.mouseDx = host_.mouseDy = 0;
    if (tape_->state() == DataRecorder::State::Recording) tape_->out(out_);   // keeps the tape growing
}

void InputBus::out(uint8_t o) { out_ = o; for (auto& d : devs_) d->out(o); }
void InputBus::clock(int port) { for (auto& d : devs_) d->clock(port); }
uint8_t InputBus::read(int port) {
    uint8_t v = 0;
    for (auto& d : devs_) v |= d->read(port);
    return uint8_t(v & 0x1F);
}

// ================================================================ names / defaults
namespace {
struct PortInfo { const char* id; const char* name; };
const PortInfo kPortInfo[] = {
    {"none", "Nothing"}, {"pad", "Standard controller"}, {"zapper", "Zapper (mouse)"},
    {"powerpad-a", "Power Pad side A"}, {"powerpad-b", "Power Pad side B"},
    {"arkanoid", "Arkanoid Vaus controller (NES)"},
};
const PortInfo kExpInfo[] = {
    {"none", "Nothing"},
    {"fourscore", "Four Score (4 controllers, NES)"},
    {"fc-pads", "Controllers 3/4 (Famicom expansion)"},
    {"hori4p", "Hori 4 Players Adapter (4-player mode)"},
    {"fb-keyboard", "Family BASIC keyboard (HVC-007)"},
    {"subor-keyboard", "Subor keyboard"},
    {"ftrainer-a", "Family Trainer mat side A"},
    {"ftrainer-b", "Family Trainer mat side B"},
    {"arkanoid-fc", "Arkanoid Vaus controller (Famicom)"},
    {"arkanoid-fc2", "Two Arkanoid Vaus controllers (Arkanoid II)"},
    {"oekakids", "Oeka Kids tablet"},
    {"fc-zapper", "Famicom light gun"},
    {"bandai-hypershot", "Bandai Hyper Shot"},
    {"konami-hypershot", "Konami Hyper Shot"},
    {"boxing", "Exciting Boxing punching bag"},
    {"toprider", "Top Rider bike"},
    {"pachinko", "Pachinko controller"},
    {"mahjong", "Jissen Mahjong controller"},
    {"partytap", "Party Tap"},
    {"horitrack", "Hori Track"},
    {"turbofile", "ASCII Turbo File"},
    {"battlebox", "IGS Battle Box"},
    {"barcode", "Barcode Battler II"},
};
static_assert(sizeof kPortInfo / sizeof kPortInfo[0] == size_t(PortDev::Count));
static_assert(sizeof kExpInfo / sizeof kExpInfo[0] == size_t(ExpDev::Count));
} // namespace

const char* portDevName(PortDev d) { return d < PortDev::Count ? kPortInfo[size_t(d)].name : "?"; }
const char* expDevName(ExpDev d) { return d < ExpDev::Count ? kExpInfo[size_t(d)].name : "?"; }
const char* portDevId(PortDev d) { return d < PortDev::Count ? kPortInfo[size_t(d)].id : "?"; }
const char* expDevId(ExpDev d) { return d < ExpDev::Count ? kExpInfo[size_t(d)].id : "?"; }
bool parsePortDev(const std::string& id, PortDev& out) {
    for (size_t i = 0; i < size_t(PortDev::Count); i++) if (id == kPortInfo[i].id) { out = PortDev(i); return true; }
    return false;
}
bool parseExpDev(const std::string& id, ExpDev& out) {
    for (size_t i = 0; i < size_t(ExpDev::Count); i++) if (id == kExpInfo[i].id) { out = ExpDev(i); return true; }
    return false;
}

InputConfig inputForNes2Device(int dev, bool famicom, bool* known) {
    InputConfig c;
    c.famicom = famicom;
    bool k = true;
    auto exp = [&](ExpDev e) { c.exp = e; };
    switch (dev) {
    case 0x00: case 0x01: case 0x04: case 0x05: break;     // unspecified, standard, Vs. System
    case 0x02: exp(ExpDev::FourScore); break;
    case 0x03: exp(ExpDev::FamicomPads); break;
    case 0x06: exp(ExpDev::FourScore); break;               // Four Score + Hori (8 players): 4 supported
    case 0x07: case 0x08: c.port[1] = PortDev::Zapper; break;
    case 0x09: c.port[0] = c.port[1] = PortDev::Zapper; break;
    case 0x0A: exp(ExpDev::BandaiHyperShot); break;
    case 0x0B: c.port[1] = PortDev::PowerPadA; break;
    case 0x0C: c.port[1] = PortDev::PowerPadB; break;
    case 0x0D: exp(ExpDev::FamilyTrainerA); break;
    case 0x0E: exp(ExpDev::FamilyTrainerB); break;
    case 0x0F: c.port[1] = PortDev::ArkanoidNes; break;
    case 0x10: exp(ExpDev::ArkanoidFc); break;
    case 0x11: exp(ExpDev::ArkanoidFc2); c.dataRecorder = true; break;
    case 0x12: exp(ExpDev::KonamiHyperShot); break;
    case 0x13: exp(ExpDev::Pachinko); break;
    case 0x14: exp(ExpDev::ExcitingBoxing); break;
    case 0x15: exp(ExpDev::Mahjong); break;
    case 0x16: exp(ExpDev::PartyTap); break;
    case 0x17: exp(ExpDev::OekaKids); break;
    case 0x18: exp(ExpDev::BarcodeBattler); break;
    case 0x1A: exp(ExpDev::FamilyTrainerA); break;          // Pokkun Moguraa mat (side A layout)
    case 0x1B: exp(ExpDev::TopRider); break;
    case 0x1C: case 0x1D: case 0x1F: case 0x2A: case 0x2B: case 0x2E: case 0x31: break;   // plain pads
    case 0x20: c.dataRecorder = true; break;
    case 0x21: exp(ExpDev::TurboFile); break;
    case 0x22: exp(ExpDev::BattleBox); break;
    case 0x23: exp(ExpDev::FamilyKeyboard); c.dataRecorder = true; break;
    case 0x26: case 0x27: case 0x28: case 0x36: case 0x40: case 0x44: case 0x46: case 0x4D: case 0x4F:
        exp(ExpDev::SuborKeyboard); break;                 // the mice of the combos are not emulated
    case 0x49: c.port[0] = PortDev::Zapper; break;
    case 0x4A: c.port[1] = PortDev::ArkanoidNes; break;
    case 0x50: exp(ExpDev::HoriTrack); break;
    default: k = false; break;                               // unsupported: standard pads
    }
    if (known) *known = k;
    return c;
}

namespace {
struct TitleRule { const char* match; int nes2Dev; };
// Fallback for images without a NES 2.0 device byte (iNES 1.0, FDS disks):
// substring of the No-Intro name -> NES 2.0 device number.
const TitleRule kTitles[] = {
    {"Family BASIC", 0x23}, {"Playbox BASIC", 0x23},
    {"Oeka Kids", 0x17},
    {"Arkanoid II", 0x11}, {"Arkanoid (USA", 0x0F}, {"Arkanoid (Japan", 0x10}, {"Taito Chase H.Q.", 0x10},
    {"Duck Hunt", 0x08}, {"Hogan's Alley", 0x08}, {"Wild Gunman", 0x08}, {"Gumshoe", 0x08},
    {"Shooting Range", 0x08}, {"Barker Bill", 0x08}, {"Freedom Force", 0x08}, {"Mechanized Attack", 0x08},
    {"Operation Wolf", 0x08}, {"To the Earth", 0x08}, {"Laser Invasion", 0x08}, {"Gotcha!", 0x08},
    {"Bayou Billy", 0x08}, {"Space Shadow", 0x0A},
    {"Hyper Olympic", 0x12}, {"Hyper Sports (Japan", 0x12},
    {"Athletic World", 0x0B}, {"Stadium Events", 0x0B}, {"Dance Aerobics", 0x0C}, {"Short Order", 0x0C},
    {"Street Cop", 0x0C}, {"Super Team Games", 0x0C}, {"World Class Track Meet", 0x0C},
    {"Family Trainer 1 ", 0x0D}, {"Family Trainer 4 ", 0x0D}, {"Family Trainer 10", 0x0D}, {"Family Trainer", 0x0E},
    {"Pokkun Moguraa", 0x1A}, {"Top Rider", 0x1B}, {"Exciting Boxing", 0x14},
    {"Jissen Mahjong", 0x15}, {"Pachinko Daisakusen", 0x13}, {"Pachio-kun 4", 0x13}, {"Pachio-kun 5", 0x13},
    {"Casino Derby", 0x16}, {"Gimmi a Break", 0x16}, {"Project Q", 0x16}, {"Gorilla Man", 0x16},
    {"Barcode World", 0x18},
    {"Go! Go! Bowling", 0x50}, {"Putt Putt Golf", 0x50},
    {"Excitebike", 0x20}, {"Wrecking Crew", 0x20}, {"Mach Rider", 0x20},
};
} // namespace

InputConfig defaultInputFor(const uint8_t header[16], bool nes20, const std::string& fileName, bool famicom,
                            std::string* how) {
    if (nes20 && header) {
        int dev = header[15] & 0x3F;
        bool known = false;
        InputConfig c = inputForNes2Device(dev, famicom, &known);
        if (dev > 1) {
            if (how) {
                char b[64];
                snprintf(b, sizeof b, "NES 2.0 device $%02X%s", dev, known ? "" : " (not emulated)");
                *how = b;
            }
            return c;
        }
    }
    for (const auto& t : kTitles)
        if (fileName.find(t.match) != std::string::npos) {
            if (how) *how = std::string("title list: ") + t.match;
            return inputForNes2Device(t.nes2Dev, famicom);
        }
    if (how) *how = "standard controllers";
    InputConfig c;
    c.famicom = famicom;
    return c;
}

void applyClassicLayout(HostInput& h) {
    auto k = [&](int vk) { return h.key(vk); };
    auto set = [&](HostBtn b, bool v) { if (v) h.set(b); };
    static const uint8_t grid[12] = {'U', 'I', 'O', 'P', 'J', 'K', 'L', vk::Oem1,
                                     'M', vk::OemComma, vk::OemPeriod, vk::Oem2};
    for (int i = 0; i < 12; i++) set(HostBtn(int(HostBtn::PowerPad1) + i), k(grid[i]));
    uint8_t p = h.pad[0], q = h.pad[1];
    set(HostBtn::ArkanoidFire, p & 0x01);
    set(HostBtn::Arkanoid2Fire, q & 0x01);
    set(HostBtn::Arkanoid2Left, q & 0x40);
    set(HostBtn::Arkanoid2Right, q & 0x80);
    static const uint8_t box[8] = {'Q', 'D', 'A', 'T', 'W', 'S', 'R', 'E'};
    for (int i = 0; i < 8; i++) set(HostBtn(int(HostBtn::BoxLeftHook) + i), k(box[i]));
    for (int i = 0; i < 6; i++) set(HostBtn(int(HostBtn::PartyTap1) + i), k('1' + i));
    for (int i = 0; i < 14; i++) set(HostBtn(int(HostBtn::MahjongA) + i), k('A' + i));
    set(HostBtn::MahjongRon, k('Q')); set(HostBtn::MahjongRiichi, k('W')); set(HostBtn::MahjongChii, k('R'));
    set(HostBtn::MahjongPon, k('T')); set(HostBtn::MahjongKan, k('Y'));
    set(HostBtn::MahjongStart, p & 0x08); set(HostBtn::MahjongSelect, p & 0x04);
    set(HostBtn::RiderTurbo, p & 0x10); set(HostBtn::RiderFast, p & 0x01); set(HostBtn::RiderSlow, k('S'));
    set(HostBtn::RiderBrake, p & 0x02); set(HostBtn::RiderWheelie, p & 0x20);
    set(HostBtn::RiderSteerLeft, p & 0x40); set(HostBtn::RiderSteerRight, p & 0x80);
    set(HostBtn::RiderTiltLeft, k('Q')); set(HostBtn::RiderTiltRight, k('E')); set(HostBtn::RiderGear, k('G'));
    set(HostBtn::RiderStart, p & 0x08); set(HostBtn::RiderSelect, p & 0x04);
    set(HostBtn::PachinkoFull, k(vk::Prior));
    set(HostBtn::OekaClick, k(vk::Space));
    if (k('V')) h.mic = true;
}

const char* inputHelpText() {
    return
        "Default layout. Every button below can be changed, for the keyboard and for game\n"
        "controllers, in Input > Configure controls.\n\n"
        "Controller 1: arrows, X = A, Z = B, Right Shift = Select, Enter = Start (or game pad 1).\n"
        "Controller 2: numpad 8/4/2/6, numpad 0 = A, numpad . = B, numpad / = Select, numpad * = Start\n"
        "  (or game pad 2). Controllers 3/4: game pads 3/4.\n"
        "Famicom microphone (controller 2): V.\n"
        "Zapper / light guns: aim with the mouse, left button = trigger.\n"
        "Arkanoid: mouse X = knob, left button (or A) = fire. Second knob: pad 2 Left/Right, A.\n"
        "Hori Track: click the picture to capture the mouse, F12 (or losing focus) releases.\n"
        "Oeka Kids: mouse = pen, left button = touch, right button or Space = click.\n"
        "Power Pad / Family Trainer (as you see the mat):  U I O P / J K L ; / M , . /\n"
        "Exciting Boxing: Q left hook, W left jab, E straight, R right jab, T right hook, S body,\n"
        "  A / D move left / right.\n"
        "Konami Hyper Shot: pad 1 A = run, B = jump; pad 2 for player 2.\n"
        "Party Tap: 1-6.  Jissen Mahjong: A-N tiles, Q Ron, W Riichi, R Chii, T Pon, Y Kan, Start/Select.\n"
        "Pachinko: hold the left mouse button, mouse X = dial strength (Page Up = full).\n"
        "Top Rider: Left/Right steer, A fast, Up turbo, S slow, B brake, Down wheelie, Q/E tilt,\n"
        "  G shift gear, Start/Select.\n"
        "Bandai Hyper Shot: mouse; controller 1 buttons are the gun's buttons.\n"
        "\n"
        "Family BASIC / Subor keyboard: F11 toggles keyboard mode (on by default when the keyboard\n"
        "is plugged in). In keyboard mode the PC keyboard is the Famicom keyboard and controller 1\n"
        "comes from game pad 1 only. Layout: letters, digits, - ; , . / [ ] as printed;\n"
        "' = :   ` = @   = = ^   \\ = YEN   End = _   Enter = RETURN   Backspace/Delete = DEL\n"
        "Insert = INS   Home = CLR HOME   Esc = ESC   Left Ctrl = CTR   Left Alt / Tab = GRPH\n"
        "Caps Lock / Right Alt = KANA   Pause / F9 = STOP   F1-F8 = F1-F8.\n";
}

} // namespace fast
