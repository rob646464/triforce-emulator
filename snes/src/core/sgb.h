// Super Game Boy cartridge: the ICD2 chip between the console and a Game Boy. Behaviour from public documentation
// and knowledge of bsnes. Super Game Boy: Game Boy clock = console clock / 5 (or 4, 7, 9); Super Game Boy 2: the same
// from its own 20.97 MHz crystal.
#pragma once
#include "chip.h"
#include "gb.h"
#include <cstring>
#include <vector>
namespace snes {
struct Sgb final : Chip {
    GameBoy<Sgb> gb{*this}; const bool two, pal;
    Sgb(bool second, bool p) : two(second), pal(p) {}
    u8 r6003, pad[4], mlt, out[4][512], wbank, rbank, pkt[64][16], cur[16], shown[16], shiftB, joyId; int raddr, hc, vc, nPkt, bitN, byteN, div; bool joyLock, pulse, strobe, full, last14, last15; int64_t clock;
    void battery(std::vector<Span>& v) override { auto& c = gb.cart; if (!c.battery) return; if (!c.ram.empty()) v.push_back({c.ram.data(), c.ram.size()}); if (c.timer) v.push_back({c.rtc, sizeof c.rtc}); }
    void passTime(int64_t s) override { gb.cart.rtcT -= s * 4194304; gb.cart.tickRtc(gb.t); }
    void state(State& s) override { Chip::base(s); gb.state(s); s.tail(*this, r6003, audio); }
    void power() override {
        r6003 = 0; memset(pad, 0xff, sizeof pad); mlt = 0; memset(out, 0, sizeof out); wbank = rbank = 0; raddr = 0; memset(shown, 0, sizeof shown); div = 5; clock = 0; resetGb(); irq = busy = remap = false;
        audio.clear(); acc[0] = acc[1] = 0; accN = 0; sPos = 0; hp[0] = hp[1] = 0;
    }
    void resetGb() { hc = vc = nPkt = bitN = byteN = 0; shiftB = joyId = 0; joyLock = strobe = full = false; pulse = true; last14 = last15 = false; gb.power(); }
    bool owns(u32 a) const override { const u32 k = a & 0xffff; return !(a & 0x400000) && k >= 0x6000 && k < 0x8000; }
    u8 read(u32 a, u8 m) override {
        const int k = a & 0xffff; if (k >= 0x6800 && k < 0x7000) return m;
        if (k < 0x6800) switch (k & 15) { case 0: return u8((vc & 0xf8) | wbank); case 2: if (!nPkt) return 0; memcpy(shown, pkt[0], 16); nPkt--; memmove(pkt[0], pkt[1], size_t(nPkt) * 16); return 1; case 15: return 0x21; default: return m; }
        if (k < 0x7800) return shown[k & 15];
        if (!(k & 15)) { const u8 v = out[rbank][raddr]; raddr = (raddr + 1) & 511; return v; } return m;
    }
    void write(u32 a, u8 v) override {
        const int k = a & 0xffff; if (k >= 0x6800) return;
        switch (k & 15) { case 1: rbank = v & 3; raddr = 0; break; case 3: { static const int d[4] = {4, 5, 7, 9}; if (!(r6003 & 0x80) && (v & 0x80)) resetGb(); div = d[v & 3]; mlt = v >> 4 & 3; r6003 = v; break; } case 4: case 5: case 6: case 7: pad[k & 3] = v; break; default: break; }
    }
    int64_t hz() const { return two ? 20971520 : pal ? 21281370 : 21477273; }
    void runTo(int64_t t) override {        // clock counts the input clock before the divider
        const int64_t e = two ? int64_t((__int128)t * 20971520 / (pal ? 21281370 : 21477273)) : t;
        if (!(r6003 & 0x80)) { if (e > clock) { sPos += (e - clock) * kOut; while (sPos >= hz()) { sPos -= hz(); put(); } clock = e; } return; }
        while (clock < e) { const int64_t b = gb.t; gb.step(); clock += (gb.t - b) * div; }
    }
    // --- screen pins
    void pixel(int c) { if (hc < 160) { u8* p = &out[wbank][(vc & 7) * 2 + (hc >> 3) * 16]; p[0] = u8(p[0] << 1 | (c & 1)); p[1] = u8(p[1] << 1 | c >> 1); } hc++; }
    void hreset() { hc = 0; vc++; if (!(vc & 7)) wbank = (wbank + 1) & 3; }
    void vreset() { hc = vc = 0; }
    // --- joypad pins: button states one way, command packets the other
    u8 joy() const { const bool p14 = gb.p1 >> 4 & 1, p15 = gb.p1 >> 5 & 1; if (p14 && p15) return u8(15 - joyId); u8 r = 15; if (!p14) r &= pad[joyId]; if (!p15) r &= pad[joyId] >> 4; return r; }
    void pins(bool p14, bool p15) {
        if (p15 && !joyLock) { joyLock = true; joyId = u8((joyId + 1) & mlt); } if (!p15) joyLock = false;   // next pad when P15 rises
        const bool same = p14 == last14 && p15 == last15; last14 = p14; last15 = p15;
        if (!p14 && !p15) { pulse = full = false; byteN = bitN = 0; strobe = true; return; }
        if (pulse) return; if (p14 && p15) { strobe = false; return; }
        if (strobe) { if (!same) { full = false; pulse = true; bitN = byteN = 0; } return; }     // no pause between two bits: not a packet
        strobe = true; const bool b = !p15;
        if (full) { if (!b) { if (nPkt < 64) memcpy(pkt[nPkt++], cur, 16); full = false; pulse = true; } return; }
        shiftB = u8(b << 7 | shiftB >> 1); if (++bitN < 8) return; bitN = 0; cur[byteN] = shiftB; if (++byteN == 16) full = true;
    }
    // --- sound: averaged to the console's 32 kHz samples, after the Game Boy's coupling capacitors
    static constexpr int kOut = 32040; std::vector<float> audio; double acc[2]; int accN; int64_t sPos; float hp[2];
    void sound() { int l, r; gb.apu.out(l, r); acc[0] += l; acc[1] += r; accN++; sPos += int64_t(4) * div * kOut; if (sPos >= hz()) { sPos -= hz(); put(); } }
    void put() { for (int i = 0; i < 2; i++) { const float x = accN ? float(acc[i] / accN) : 0, y = x - hp[i]; hp[i] = x - y * 0.9946f; audio.push_back(y); acc[i] = 0; } accN = 0; }
};
}
