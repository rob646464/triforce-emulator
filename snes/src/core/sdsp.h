// Sony S-DSP. step() does the work of one of the 32 slots of a sample, in the order the chip
// spreads it: each voice reads its registers and memory at its own moment, so a program that
// changes them mid-sample gets what the chip would give. One slot = one SPC700 cycle.
// The slot layout is the publicly documented one (blargg's S-DSP measurements).
#pragma once
#include <cstdint>
#include <cmath>
#include <cstring>
#include <initializer_list>

namespace snes {
struct Sdsp {
    using u8 = uint8_t; using u16 = uint16_t; using i16 = int16_t;
    enum { MVOLL = 0x0c, EFB = 0x0d, MVOLR = 0x1c, EVOLL = 0x2c, PMON = 0x2d, EVOLR = 0x3c, NON = 0x3d, KON = 0x4c, EON = 0x4d, KOFF = 0x5c, DIR = 0x5d, FLG = 0x6c, ESA = 0x6d, ENDX = 0x7c, EDL = 0x7d, FIR = 0x0f };
    u8* ram; u8 r[128] = {}; int outL = 0, outR = 0; int slot = 0;
    explicit Sdsp(u8* m) : ram(m) { init(); reset(); }
    void reset() { r[FLG] = 0xe0; noise = 0x4000; hpos = 0; everyOther = 1; echoOff = 0; slot = 0; counter = 0; }
    template <class S> void state(S& q) { q.tail(*this, r); }
    u8 read(u8 a) const { return r[a & 127]; }
    void write(u8 a, u8 v) {   // a < 128
        r[a] = v;
        if ((a & 15) == 8) envxBuf = v; else if ((a & 15) == 9) outxBuf = v;
        else if (a == KON) newKon = v; else if (a == ENDX) { endxBuf = 0; r[ENDX] = 0; }
    }
    // true when the sample of this round has just been put out
    bool step() {
#define V(n, x) v##n(voice[(x) & 7]);
        bool out = false; const int s = slot; slot = (slot + 1) & 31;
        switch (s) {
        case 0: V(5, 0) V(2, 1) break;
        case 1: V(6, 0) V(3, 1) break;
        case 22: V(3a, 0) V(9, 6) V(6, 7) echo22(); break;
        case 23: V(7, 7) echo23(); break;
        case 24: V(8, 7) echo24(); break;
        case 25: V(3b, 0) V(9, 7) echo25(); break;
        case 26: echo26(); break;
        case 27: tPmon = r[PMON] & 0xfe; echo27(); out = true; break;
        case 28: tNon = r[NON]; tEon = r[EON]; tDir = r[DIR]; tEchoEn = r[FLG]; break;
        case 29: everyOther ^= 1; if (everyOther) newKon &= u8(~kon); echo29(); break;
        case 30: misc30(); V(3c, 0) echoWrite(1); break;
        case 31: V(4, 0) V(1, 2) break;
        case 2: V(7, 0) V(4, 1) V(1, 3) break;  case 3: V(8, 0) V(5, 1) V(2, 2) break;  case 4: V(9, 0) V(6, 1) V(3, 2) break;
        case 5: V(7, 1) V(4, 2) V(1, 4) break;  case 6: V(8, 1) V(5, 2) V(2, 3) break;  case 7: V(9, 1) V(6, 2) V(3, 3) break;
        case 8: V(7, 2) V(4, 3) V(1, 5) break;  case 9: V(8, 2) V(5, 3) V(2, 4) break;  case 10: V(9, 2) V(6, 3) V(3, 4) break;
        case 11: V(7, 3) V(4, 4) V(1, 6) break; case 12: V(8, 3) V(5, 4) V(2, 5) break; case 13: V(9, 3) V(6, 4) V(3, 5) break;
        case 14: V(7, 4) V(4, 5) V(1, 7) break; case 15: V(8, 4) V(5, 5) V(2, 6) break; case 16: V(9, 4) V(6, 5) V(3, 6) break;
        case 17: V(1, 0) V(7, 5) V(4, 6) break; case 18: V(8, 5) V(5, 6) V(2, 7) break; case 19: V(9, 5) V(6, 6) V(3, 7) break;
        case 20: V(1, 1) V(7, 6) V(4, 7) break; case 21: V(8, 6) V(5, 7) V(2, 0) break;
        }
#undef V
        return out;
    }
    static i16* gauss() { static i16 g[512]; return g; }

private:
    enum Mode : u8 { Release, Attack, Decay, Sustain };
    struct Voice { int buf[24] = {}; int bufPos = 0, interp = 0, brrAddr = 0, brrOff = 1, konDelay = 0, env = 0, hidden = 0; Mode mode = Release; u8 envxOut = 0; int n = 0; } voice[8];
    int noise, everyOther, counter, echoOff, echoLen = 0, hpos; int hist[16][2] = {};
    u8 kon = 0, newKon = 0, endxBuf = 0, envxBuf = 0, outxBuf = 0, tPmon = 0, tNon = 0, tEon = 0, tDir = 0, tKoff = 0, tEsa = 0, tEchoEn = 0, tSrcn = 0, tAdsr0 = 0, tHead = 0, tBrr = 0, tLoop = 0;
    int tDirAddr = 0, tPitch = 0, tOut = 0, tNext = 0, tEchoPtr = 0, mainOut[2] = {}, echoOut[2] = {}, echoIn[2] = {};

    void init() {
        for (int i = 0; i < 8; i++) voice[i].n = i;
        static bool done = false; if (done) return; done = true;
        // the chip's 512-entry interpolation table, from the formula that reproduces it
        double t[512];
        for (int n = 0; n < 512; n++) {
            const double pi = 3.14159265358979323846, k = 0.5 + n, s = std::sin(pi * k * 1.280 / 1024), a = (std::cos(pi * k * 2.0 / 1023) - 1) * 0.50, b = (std::cos(pi * k * 4.0 / 1023) - 1) * 0.08;
            t[511 - n] = s * (a + b + 1) / k;
        }
        for (int p = 0; p < 128; p++) {
            const double sc = 2048 / (t[p] + t[p + 256] + t[511 - p] + t[255 - p]);
            for (int i : {p, p + 256, 511 - p, 255 - p}) gauss()[i] = i16(t[i] * sc + 0.5);
        }
    }
    static int c16(int v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }
    int le16(int a) const { return ram[a & 0xffff] | ram[(a + 1) & 0xffff] << 8; }
    u8& reg(const Voice& v, int a) { return r[v.n << 4 | a]; }

    // --- envelope clock ---
    bool tick(int rate) const {
        static const int per[32] = {0, 2048, 1536, 1280, 1024, 768, 640, 512, 384, 320, 256, 192, 160, 128, 96, 80, 64, 48, 40, 32, 24, 20, 16, 12, 10, 8, 6, 5, 4, 3, 2, 1};
        static const int off[3] = {536, 0, 1040};
        if (!rate) return false; if (rate == 31) return true;
        return (counter + (rate == 30 ? 0 : off[rate % 3])) % per[rate] == 0;
    }
    void envelope(Voice& v) {
        int e = v.env;
        if (v.mode == Release) { e -= 8; v.env = e < 0 ? 0 : e; return; }
        int rate, data = reg(v, 6);
        if (tAdsr0 & 0x80) {
            if (v.mode >= Decay) { e--; e -= e >> 8; rate = data & 31; if (v.mode == Decay) rate = (tAdsr0 >> 3 & 14) + 16; }
            else { rate = (tAdsr0 & 15) * 2 + 1; e += rate < 31 ? 0x20 : 0x400; }
        } else {
            data = reg(v, 7); const int m = data >> 5;
            if (m < 4) { e = data * 16; rate = 31; }
            else { rate = data & 31; if (m == 4) e -= 0x20; else if (m == 5) { e--; e -= e >> 8; } else e += m == 7 && unsigned(v.hidden) >= 0x600 ? 8 : 0x20; }
        }
        if (v.mode == Decay && (e >> 8) == (data >> 5)) v.mode = Sustain;
        v.hidden = e;
        if (unsigned(e) > 0x7ff) { e = e < 0 ? 0 : 0x7ff; if (v.mode == Attack) v.mode = Decay; }
        if (tick(rate)) v.env = e;
    }
    void decode(Voice& v) {
        int n = tBrr << 8 | ram[(v.brrAddr + v.brrOff + 1) & 0xffff]; const int shift = tHead >> 4, filter = tHead & 12;
        int* p = v.buf + v.bufPos; v.bufPos = v.bufPos == 8 ? 0 : v.bufPos + 4;
        for (int i = 0; i < 4; i++, p++, n <<= 4) {
            int s = i16(n) >> 12; s = shift < 13 ? (s * (1 << shift)) >> 1 : s < 0 ? -2048 : 0;
            const int p1 = p[11], p2 = p[10] >> 1;
            if (filter == 4) { s += p1 >> 1; s += -p1 >> 5; }
            else if (filter >= 8) { s += p1; s -= p2; if (filter == 8) { s += p2 >> 4; s += (p1 * -3) >> 6; } else { s += (p1 * -13) >> 7; s += (p2 * 3) >> 4; } }
            p[0] = p[12] = i16(c16(s) * 2);
        }
    }
    int interpolate(const Voice& v) const {
        const int o = v.interp >> 4 & 255; const i16 *f = gauss() + 255 - o, *b = gauss() + o; const int* in = v.buf + (v.interp >> 12) + v.bufPos;
        int s = (f[0] * in[0]) >> 11; s += (f[256] * in[1]) >> 11; s += (b[256] * in[2]) >> 11; s = i16(s); s += (b[0] * in[3]) >> 11; return c16(s) & ~1;
    }

    // --- the steps of a voice ---
    void v1(Voice& v) { tDirAddr = tDir * 256 + tSrcn * 4; tSrcn = reg(v, 4); }
    void v2(Voice& v) { tNext = le16(tDirAddr + (v.konDelay ? 0 : 2)); tAdsr0 = reg(v, 5); tPitch = reg(v, 2); }
    void v3a(Voice& v) { tPitch += (reg(v, 3) & 0x3f) << 8; }
    void v3b(Voice& v) { tBrr = ram[(v.brrAddr + v.brrOff) & 0xffff]; tHead = ram[v.brrAddr]; }
    void v3c(Voice& v) {
        const int bit = 1 << v.n;
        if (tPmon & bit) tPitch += ((tOut >> 5) * tPitch) >> 10;
        if (v.konDelay) {
            if (v.konDelay == 5) { v.brrAddr = tNext; v.brrOff = 1; v.bufPos = 0; tHead = 0; }
            v.env = v.hidden = 0; v.interp = --v.konDelay & 3 ? 0x4000 : 0; tPitch = 0;
        }
        int o = interpolate(v); if (tNon & bit) o = i16(noise * 2);
        tOut = (o * v.env) >> 11 & ~1; v.envxOut = u8(v.env >> 4);
        if ((r[FLG] & 0x80) || (tHead & 3) == 1) { v.mode = Release; v.env = 0; }
        if (everyOther) { if (tKoff & bit) v.mode = Release; if (kon & bit) { v.konDelay = 5; v.mode = Attack; } }
        if (!v.konDelay) envelope(v);
    }
    void v3(Voice& v) { v3a(v); v3b(v); v3c(v); }
    void mix(Voice& v, int c) { const int a = (tOut * int8_t(reg(v, c))) >> 7; mainOut[c] = c16(mainOut[c] + a); if (tEon >> v.n & 1) echoOut[c] = c16(echoOut[c] + a); }
    void v4(Voice& v) {
        tLoop = 0;
        if (v.interp >= 0x4000) {
            decode(v);
            if ((v.brrOff += 2) >= 9) { v.brrAddr = (v.brrAddr + 9) & 0xffff; if (tHead & 1) { v.brrAddr = tNext; tLoop = u8(1 << v.n); } v.brrOff = 1; }
        }
        v.interp = (v.interp & 0x3fff) + tPitch; if (v.interp > 0x7fff) v.interp = 0x7fff;
        mix(v, 0);
    }
    void v5(Voice& v) { mix(v, 1); endxBuf = r[ENDX] | tLoop; if (v.konDelay == 5) endxBuf &= u8(~(1 << v.n)); }
    void v6(Voice&) { outxBuf = u8(tOut >> 8); }
    void v7(Voice& v) { r[ENDX] = endxBuf; envxBuf = v.envxOut; }
    void v8(Voice& v) { reg(v, 9) = outxBuf; }
    void v9(Voice& v) { reg(v, 8) = envxBuf; }

    // --- echo ---
    int fir(int i, int c) const { return (hist[(hpos + i + 1) & 7][c] * int8_t(r[FIR + i * 16])) >> 6; }
    void echoRead(int c) { hist[hpos][c] = i16(le16(tEchoPtr + c * 2)) >> 1; }
    int echoMix(int c) const { return c16(i16((mainOut[c] * int8_t(r[c ? MVOLR : MVOLL])) >> 7) + i16((echoIn[c] * int8_t(r[c ? EVOLR : EVOLL])) >> 7)); }
    void echoWrite(int c) { if (!(tEchoEn & 0x20)) { ram[(tEchoPtr + c * 2) & 0xffff] = u8(echoOut[c]); ram[(tEchoPtr + c * 2 + 1) & 0xffff] = u8(echoOut[c] >> 8); } echoOut[c] = 0; tEchoEn = c ? tEchoEn : r[FLG]; }
    void echo22() { hpos = (hpos + 1) & 7; tEchoPtr = (tEsa * 256 + echoOff) & 0xffff; echoRead(0); for (int c = 0; c < 2; c++) echoIn[c] = fir(0, c); }
    void echo23() { for (int c = 0; c < 2; c++) echoIn[c] += fir(1, c) + fir(2, c); echoRead(1); }
    void echo24() { for (int c = 0; c < 2; c++) echoIn[c] += fir(3, c) + fir(4, c) + fir(5, c); }
    void echo25() { for (int c = 0; c < 2; c++) echoIn[c] = c16(i16(echoIn[c] + fir(6, c)) + i16(fir(7, c))) & ~1; }
    void echo26() { const int l = echoMix(0); for (int c = 0; c < 2; c++) echoOut[c] = c16(echoOut[c] + i16((echoIn[c] * int8_t(r[EFB])) >> 7)) & ~1; mainOut[0] = l; }
    void echo27() { outL = mainOut[0]; outR = echoMix(1); mainOut[0] = mainOut[1] = 0; if (r[FLG] & 0x40) outL = outR = 0; }
    void echo29() { tEsa = r[ESA]; if (!echoOff) echoLen = (r[EDL] & 15) * 0x800; echoOff += 4; if (echoOff >= echoLen) echoOff = 0; echoWrite(0); }
    void misc30() {
        if (everyOther) { kon = newKon; tKoff = r[KOFF]; }
        if (--counter < 0) counter = 0x7800 - 1;
        if (tick(r[FLG] & 31)) { const int f = noise << 13 ^ noise << 14; noise = (f & 0x4000) ^ (noise >> 1); }
    }
};

}
