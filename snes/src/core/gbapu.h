// Game Boy sound (DMG), stepped by clocks of 4.19 MHz.
#pragma once
#include <cstdint>
#include <cstring>
namespace snes {
struct GbApu {
    using u8 = uint8_t;
    struct Ch { bool en = false, dac = false, envOn = false; int len = 0, t = 0, pos = 0, vol = 0, env = 0; } c[4];
    u8 r[0x30] = {}, wave[16] = {}, wbuf = 0; bool on = false, swOn = false, swNeg = false; int seq = 0, lfsr = 0, swT = 0, swF = 0, wjust = 0;
    void power() { *this = GbApu{}; for (int i = 0; i < 16; i++) wave[i] = i & 1 ? 0xff : 0; }
    static int freq(const u8* q) { return q[3] | (q[4] & 7) << 8; }
    static int noiseP(u8 v) { const int d = v & 7; return (d ? d * 16 : 8) << (v >> 4); }
    void clock(int n) {
        for (int i = 0; i < 2; i++) { Ch& k = c[i]; if (!k.en) continue; k.t -= n; while (k.t <= 0) { k.t += (2048 - freq(r + i * 5)) * 4; k.pos = (k.pos + 1) & 7; } }
        if (wjust > 0) wjust -= n;
        if (Ch& k = c[2]; k.en) { k.t -= n; while (k.t <= 0) { wjust = 2 + k.t; k.t += (2048 - freq(r + 10)) * 2; k.pos = (k.pos + 1) & 31; wbuf = wave[k.pos >> 1]; } }
        if (Ch& k = c[3]; k.en) {
            k.t -= n;
            while (k.t <= 0) { k.t += noiseP(r[18]); if ((r[18] >> 4) < 14) { const int b = (lfsr ^ lfsr >> 1) & 1; lfsr = lfsr >> 1 | b << 14; if (r[18] & 8) lfsr = (lfsr & ~64) | b << 6; } }
        }
    }
    // -480..480 for each side
    void out(int& l, int& rr) const {
        static const u8 duty[4] = {0x01, 0x81, 0x87, 0x7e};
        l = rr = 0; if (!on) return;
        int v[4];
        for (int i = 0; i < 2; i++) v[i] = c[i].en && (duty[r[i * 5 + 1] >> 6] >> (7 - c[i].pos) & 1) ? c[i].vol : 0;
        const int s = r[12] >> 5 & 3, w = c[2].pos & 1 ? wbuf & 15 : wbuf >> 4;
        v[2] = c[2].en && s ? w >> (s - 1) : 0; v[3] = c[3].en && !(lfsr & 1) ? c[3].vol : 0;
        for (int i = 0; i < 4; i++) { if (!c[i].dac) continue; const int a = 15 - 2 * v[i]; if (r[21] >> (4 + i) & 1) l += a; if (r[21] >> i & 1) rr += a; }
        l *= (r[20] >> 4 & 7) + 1; rr *= (r[20] & 7) + 1;
    }
    int sweep() { const int d = swF >> (r[0] & 7), f = r[0] & 8 ? swF - d : swF + d; if (r[0] & 8) swNeg = true; if (f > 2047) c[0].en = false; return f; }
    void frame() {              // 512 Hz, from the divider
        if (!on) return;
        if (!(seq & 1)) for (int i = 0; i < 4; i++) if ((r[i * 5 + 4] & 0x40) && c[i].len && !--c[i].len) c[i].en = false;
        if ((seq == 2 || seq == 6) && --swT <= 0) {
            const int p = r[0] >> 4 & 7; swT = p ? p : 8;
            if (swOn && p) { const int f = sweep(); if (f < 2048 && (r[0] & 7)) { swF = f; r[3] = u8(f); r[4] = u8((r[4] & 0xf8) | f >> 8); sweep(); } }
        }
        if (seq == 7) for (int i : {0, 1, 3}) {
            Ch& k = c[i]; const u8 e = r[i * 5 + 2]; if (!(e & 7)) continue;
            if (--k.env <= 0) { k.env = e & 7; if (k.envOn) { const int v = k.vol + (e & 8 ? 1 : -1); if (v < 0 || v > 15) k.envOn = false; else k.vol = v; } }
        }
        seq = (seq + 1) & 7;
    }
    u8 read(int a) const {
        static const u8 m[0x17] = {0x80, 0x3f, 0, 0xff, 0xbf, 0xff, 0x3f, 0, 0xff, 0xbf, 0x7f, 0xff, 0x9f, 0xff, 0xbf, 0xff, 0xff, 0, 0, 0xbf, 0, 0, 0x70};
        if (a >= 0x20) return !c[2].en ? wave[a & 15] : wjust > 0 ? wave[c[2].pos >> 1] : 0xff;
        if (a > 0x16) return 0xff;
        if (a == 0x16) return u8(on << 7 | 0x70 | c[0].en | c[1].en << 1 | c[2].en << 2 | c[3].en << 3);
        return r[a] | m[a];
    }
    void write(int a, u8 v, bool divHigh) {
        if (a >= 0x20) { if (!c[2].en) wave[a & 15] = v; else if (wjust > 0) wave[c[2].pos >> 1] = v; return; }
        if (a > 0x16) return;
        if (a == 0x16) {
            const bool n = v & 0x80;
            if (on && !n) { for (auto& k : c) { const int l = k.len; k = Ch{}; k.len = l; } memset(r, 0, 0x16); swOn = false; }
            if (!on && n) { seq = divHigh ? 1 : 0; for (auto& k : c) k.pos = 0; wbuf = 0; }
            on = n; return;
        }
        const int i = a / 5, k = a % 5;
        if (!on) { if (a < 20 && k == 1) c[i].len = i == 2 ? 256 - v : 64 - (v & 63); return; }     // DMG: lengths stay writable
        const u8 old = r[a]; r[a] = v; if (a >= 20) return;
        Ch& q = c[i];
        if (k == 0) { if (i == 0 && swNeg && (old & 8) && !(v & 8)) q.en = false; if (i == 2) { q.dac = v & 0x80; if (!q.dac) q.en = false; } }
        else if (k == 1) q.len = i == 2 ? 256 - v : 64 - (v & 63);
        else if (k == 2 && i != 2) {
            q.dac = v & 0xf8;
            if (!q.dac) q.en = false;
            else if (q.en) { int n = q.vol; if (!(old & 7) && q.envOn) n++; else if (!(old & 8)) n += 2; if ((old ^ v) & 8) n = 16 - n; q.vol = n & 15; }
        } else if (k == 4) {
            const bool half = seq & 1;
            if (half && !(old & 0x40) && (v & 0x40) && q.len && !--q.len && !(v & 0x80)) q.en = false;
            if (v & 0x80) trigger(i, v, half);
        }
    }
    void trigger(int i, u8 v, bool half) {
        Ch& q = c[i];
        if (!q.len) { q.len = i == 2 ? 256 : 64; if ((v & 0x40) && half) q.len--; }
        if (i == 2) {
            if (q.en && q.t <= 2) { const int p = ((q.pos + 1) & 31) >> 1; if (p < 4) wave[0] = wave[p]; else { u8 w[4]; memcpy(w, wave + (p & ~3), 4); memcpy(wave, w, 4); } }
            q.t = (2048 - freq(r + 10)) * 2 + 6; q.pos = 0;
        } else {
            q.t = i == 3 ? noiseP(r[18]) : (q.t & 3) + (2048 - freq(r + i * 5)) * 4;
            const u8 e = r[i * 5 + 2]; q.vol = e >> 4; q.envOn = true; q.env = e & 7 ? e & 7 : 8; if (seq == 7) q.env++;
        }
        if (i == 3) lfsr = 0x7fff;
        q.en = q.dac;
        if (i == 0) { swF = freq(r); const int p = r[0] >> 4 & 7; swT = p ? p : 8; swOn = p || (r[0] & 7); swNeg = false; if (r[0] & 7) sweep(); }
    }
};
}
