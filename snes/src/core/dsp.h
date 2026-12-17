// DSP-1 and DSP-2 by function: these chips' programs are not available here, so the published
// reverse-engineered algorithms are used (DSP-1: Overload, The Dumper, Neviksti, Andreas Naive).
// Results follow the real program's integer steps; reply times are not modelled (always ready).
#pragma once
#include "chip.h"
#include <cstring>
#include <cmath>
namespace snes {
struct DspBase : Chip {
    bool hi, big; DspBase(bool h, bool b) : hi(h), big(b) {}
    bool owns(u32 a) const override { const u32 b = a >> 16 & 0x7f, k = a & 0xffff; return hi ? b < 0x20 && k >= 0x6000 && k < 0x8000 : big ? b >= 0x60 && b < 0x70 && k < 0x8000 : b >= 0x20 && b < 0x40 && k >= 0x8000; }
    void state(State& s) override { Chip::base(s); s.raw(in, sizeof in); s.raw(out, sizeof out); s.raw(&need, sizeof need); s.raw(&got, sizeof got); s.raw(&have, sizeof have); s.raw(&taken, sizeof taken); s.raw(&cmd, 1); s.raw(&idle, 1); more(s); } virtual void more(State&) {}
    bool status(u32 a) const { return hi ? a & 0x1000 : a & 0x4000; }
    u8 in[512], out[2048]; int need, got, have, taken; u8 cmd; bool idle;
    void power() override { need = got = have = taken = 0; cmd = 0; idle = true; memset(in, 0, sizeof in); memset(out, 0, sizeof out); boot(); } virtual void boot() {} virtual u8 get() = 0; virtual void put(u8) = 0;
    u8 read(u32 a, u8) override { return status(a) ? 0x80 : get(); } void write(u32 a, u8 v) override { if (!status(a)) put(v); }
};
struct Dsp1 final : DspBase {
    using i16 = int16_t; using i32 = int32_t; i16 rec[129], root[66], sinT[256], mulT[256]; using DspBase::DspBase;
    i16 cx, cy, cz, gx, gy, gz, cLes, eLes, gLes, sAas, cAas, sAzs, cAzs, SAz, CAz, vC, vE, s1C, s1E, s2C, s2E, vOff, nx, ny, nz, M[3][3][3];
    void more(State& s) override { s.tail(*this, cx); }
    void boot() override {
        const double pi = 3.14159265358979323846; for (int i = 0; i < 129; i++) rec[i] = i16(i ? std::floor(4194304.0 / (128 + i) + 0.5) : 32767); for (int i = 0; i < 66; i++) { const double q = std::sqrt(i / 64.0) * 32768; root[i] = i16(q > 32767 ? 32767 : q); }
        for (int i = 0; i < 256; i++) { const double q = std::sin(i * pi / 128) * 32768; sinT[i] = i16(q > 32767 ? 32767 : q); mulT[i] = i16(i * pi); } cx = cy = cz = gx = gy = gz = cLes = eLes = gLes = sAas = cAas = sAzs = cAzs = SAz = CAz = vC = vE = s1C = s1E = s2C = s2E = vOff = nx = ny = nz = 0; memset(M, 0, sizeof M);
    }
    i16 sn(i16 a) const { if (a < 0) return a == -32768 ? i16(0) : i16(-sn(i16(-a))); const i32 s = sinT[a >> 8] + (mulT[a & 255] * sinT[(0x40 + (a >> 8)) & 255] >> 15); return i16(s > 32767 ? 32767 : s); }
    i16 cs(i16 a) const { if (a < 0) { if (a == -32768) return -32768; a = i16(-a); } const i32 s = sinT[(0x40 + (a >> 8)) & 255] - (mulT[a & 255] * sinT[a >> 8] >> 15); return i16(s < -32768 ? -32767 : s); }
    void inv(i16 C, i16 E, i16& iC, i16& iE) const {
        if (!C) { iC = 0x7fff; iE = 0x2f; return; } int sg = 1; if (C < 0) { if (C < -32767) C = -32767; C = i16(-C); sg = -1; } while (C < 0x4000) { C = i16(C << 1); E--; }
        if (C == 0x4000) { if (sg == 1) iC = 0x7fff; else { iC = -0x4000; E--; } } else { i16 i = rec[(C - 0x4000) >> 7]; i = i16((i + (-i * (C * i >> 15) >> 15)) << 1); i = i16((i + (-i * (C * i >> 15) >> 15)) << 1); iC = i16(i * sg); } iE = i16(1 - E);
    }
    static void norm(i16 m, i16& C, i16& E) { int i = 0x4000, e = 0; if (m < 0) while ((m & i) && i) i >>= 1, e++; else while (!(m & i) && i) i >>= 1, e++; C = e > 0 ? i16(e < 16 ? m << e : 0) : m; E = i16(E - e); }
    static void normD(i32 P, i16& C, i16& E) {
        const i16 n = P & 0x7fff, m = i16(P >> 15); int i = 0x4000, e = 0; if (m < 0) while ((m & i) && i) i >>= 1, e++; else while (!(m & i) && i) i >>= 1, e++;
        if (e > 0) { C = i16(m << e); if (e < 15) C = i16(C + (n * (1 << e) >> 15)); else { i = 0x4000; if (m < 0) while ((n & i) && i) i >>= 1, e++; else while (!(n & i) && i) i >>= 1, e++; if (e > 15) C = i16(n << (e - 15)); else C = i16(C + n); } } else C = m; E = i16(e);
    }
    static i16 trunc(i16 C, i16 E) { if (E > 0) return C > 0 ? 32767 : C < 0 ? -32767 : 0; return E < 0 ? i16(E > -16 ? C >> -E : (C < 0 ? -1 : 0)) : C; }
    static i16 m15(int a, int b) { return i16(a * b >> 15); }
    i16 I(int k) const { return i16(in[k * 2] | in[k * 2 + 1] << 8); } void O(int k, int v) { out[k * 2] = u8(v); out[k * 2 + 1] = u8(v >> 8); have = k * 2 + 2; }
    void parameter() {
        const i16 fx = I(0), fy = I(1), fz = I(2), lfe = I(3), les = I(4), aas = I(5); i16 azs = I(6), A = azs, C, E, cs1, aux;
        static constexpr i16 mx[16] = {0x38b4, 0x38b7, 0x38ba, 0x38be, 0x38c0, 0x38c4, 0x38c7, 0x38ca, 0x38ce, 0x38d0, 0x38d4, 0x38d7, 0x38da, 0x38dd, 0x38e0, 0x38e4};
        sAas = sn(aas); cAas = cs(aas); sAzs = sn(azs); cAzs = cs(azs); nx = m15(sAzs, -sAas); ny = m15(sAzs, cAas); nz = m15(cAzs, 0x7fff);
        cx = i16(fx + m15(lfe, nx)); cy = i16(fy + m15(lfe, ny)); cz = i16(fz + m15(lfe, nz)); gx = i16(cx - m15(les, nx)); gy = i16(cy - m15(les, ny)); gz = i16(cz - m15(les, nz)); eLes = 0; norm(les, cLes, eLes); gLes = les;
        E = 0; norm(cz, C, E); vC = C; vE = E; i16 top = mx[-E & 15]; if (A < 0) { top = i16(-top); if (A < top + 1) A = i16(top + 1); } else if (A > top) A = top;
        SAz = sn(A); CAz = cs(A); inv(CAz, 0, s1C, s1E); norm(m15(C, s1C), C, E); E = i16(E + s1E); C = m15(trunc(C, E), SAz); cx = i16(cx + m15(C, sAas)); cy = i16(cy - m15(C, cAas)); int vof = 0;
        if (azs != A || azs == top) { if (azs == -32768) azs = -32767; C = i16(azs - top); if (C >= 0) C--; aux = i16(~(C << 2)); C = m15(aux, 0x14ac); C = i16(m15(C, aux) + 0x6488); vof -= m15(m15(C, aux), les); C = m15(aux, aux); aux = i16(m15(C, 0x0208) + i16(0xd886)); CAz = i16(CAz + m15(m15(C, aux), CAz)); }
        vOff = m15(les, CAz); inv(SAz, 0, cs1, E); norm(vOff, C, E); norm(m15(C, cs1), C, E); if (C == -32768) { C >>= 1; E++; } const i16 vva = trunc(i16(-C), E); inv(CAz, 0, s2C, s2E); O(0, vof); O(1, vva); O(2, cx); O(3, cy);
    }
    void raster() { i16 C, E, C1, E1; const i16 vs = I(0); inv(i16(m15(vs, SAz) + vOff), 7, C, E); E = i16(E + vE); C1 = m15(C, vC); E1 = i16(E + s2E); norm(C1, C, E); C = trunc(C, E); O(0, m15(C, cAas)); const i16 cn = m15(C, sAas); norm(m15(C1, s2C), C, E1); C = trunc(C, E1); O(1, m15(C, -sAas)); O(2, cn); O(3, m15(C, cAas)); const int n = vs + 1; in[0] = u8(n); in[1] = u8(n >> 8); }
    void project() {
        i16 px, py, pz, E, E2, E3, E4, E6 = 0, E7 = 0, c10, c4, c6, c19, c25; normD(I(0) - gx, px, E4); normD(I(1) - gy, py, E); normD(I(2) - gz, pz, E3); px >>= 1; E4--; py >>= 1; E--; pz >>= 1; E3--; i16 r = E < E3 ? E : E3; if (E4 < r) r = E4;
        auto sr = [](i16 v, int e) { return i16(e ? (e < 16 ? v >> e : (v < 0 ? -1 : 0)) : v * 0x7fff >> 15); }; px = sr(px, E4 - r); py = sr(py, E - r); pz = sr(pz, E3 - r); const i16 c12 = i16(-m15(px, nx) - m15(py, ny) - m15(pz, nz));
        i32 q = c12; r = i16(16 - r); if (r >= 0) q = r < 31 ? i32(u32(q) << r) : 0; else q >>= -r; if (q == -1) q = 0; q >>= 1; normD(u16(gLes) + q, c10, E2); E2 = i16(15 - E2); inv(c10, 0, c4, E4); const i16 c2 = m15(c4, cLes);
        norm(m15(i16(m15(px, m15(cAas, 0x7fff)) + m15(py, m15(sAas, 0x7fff))), c2), c19, E7); O(0, trunc(c19, i16(eLes - E2 + r + E7)));
        norm(m15(i16(m15(px, m15(cAzs, -sAas)) + m15(py, m15(cAzs, cAas)) + m15(pz, m15(-sAzs, 0x7fff))), c2), c25, E6); O(1, trunc(c25, i16(eLes - E2 + r + E6))); norm(c2, c6, E4); O(2, trunc(c6, i16(E4 + eLes - E2 - 7)));
    }
    void target() { i16 C, E, C1, E1, H = I(0), V = I(1); inv(i16(m15(V, SAz) + vOff), 8, C, E); E = i16(E + vE); C1 = m15(C, vC); E1 = i16(E + s1E); H = i16(H << 8); norm(C1, C, E); C = m15(trunc(C, E), H); int X = cx + m15(C, cAas), Y = cy - m15(C, sAas); V = i16(V << 8); norm(m15(C1, s1C), C, E1); C = m15(trunc(C, E1), V); X += m15(C, -sAas); Y += m15(C, cAas); O(0, X); O(1, Y); }
    void attitude(i16 (*m)[3]) {
        const i16 S = i16(I(0) >> 1), sz = sn(I(1)), cz_ = cs(I(1)), sy = sn(I(2)), cy_ = cs(I(2)), sx = sn(I(3)), cx_ = cs(I(3)), Sc = m15(S, cz_), Ss = m15(S, sz);
        m[0][0] = m15(Sc, cy_); m[0][1] = i16(-m15(Ss, cy_)); m[0][2] = m15(S, sy); m[1][0] = i16(m15(Ss, cx_) + m15(m15(Sc, sx), sy)); m[1][1] = i16(m15(Sc, cx_) - m15(m15(Ss, sx), sy)); m[1][2] = i16(-m15(m15(S, sx), cy_)); m[2][0] = i16(m15(Ss, sx) - m15(m15(Sc, cx_), sy)); m[2][1] = i16(m15(Sc, sx) + m15(m15(Ss, cx_), sy)); m[2][2] = m15(m15(S, cx_), cy_);
    }
    void run() {
        have = taken = 0; const int lo = cmd & 15, h = cmd >> 4; auto sq = [&](int k) { return i32(I(k)) * I(k); };
        switch (cmd) {
        case 0x00: O(0, m15(I(0), I(1))); return; case 0x20: O(0, m15(I(0), I(1)) + 1); return; case 0x10: case 0x30: { i16 C, E; inv(I(0), I(1), C, E); O(0, C); O(1, E); return; }
        case 0x04: case 0x24: O(0, m15(sn(I(0)), I(1))); O(1, m15(cs(I(0)), I(1))); return; case 0x08: { const u32 q = u32(sq(0) + sq(1) + sq(2)) << 1; O(0, int(q)); O(1, int(q >> 16)); return; }
        case 0x18: O(0, (sq(0) + sq(1) + sq(2) - sq(3)) >> 15); return; case 0x38: O(0, ((sq(0) + sq(1) + sq(2) - sq(3)) >> 15) + 1); return;
        case 0x28: { const i32 q = sq(0) + sq(1) + sq(2); if (!q) { O(0, 0); return; } i16 C, E; normD(q, C, E); if (E & 1) C = m15(C, 0x4000); const int k = C * 64 >> 15; O(0, (((root[k + 1] - root[k]) * (C & 0x1ff) >> 9) + root[k]) >> (E >> 1)); return; }
        case 0x0c: case 0x2c: { const i16 s = sn(I(0)), c = cs(I(0)); O(0, m15(I(2), s) + m15(I(1), c)); O(1, m15(I(2), c) - m15(I(1), s)); return; }
        case 0x1c: case 0x3c: { i16 x = I(3), y = I(4), z = I(5), s = sn(I(0)), c = cs(I(0)), t = i16(m15(y, s) + m15(x, c)); y = i16(m15(y, c) - m15(x, s)); x = t; s = sn(I(1)); c = cs(I(1)); t = i16(m15(x, s) + m15(z, c)); x = i16(m15(x, c) - m15(z, s)); z = t; s = sn(I(2)); c = cs(I(2)); t = i16(m15(z, s) + m15(y, c)); z = i16(m15(z, c) - m15(y, s)); O(0, x); O(1, t); O(2, z); return; }
        case 0x02: case 0x12: case 0x22: case 0x32: parameter(); return; case 0x0a: case 0x1a: case 0x2a: case 0x3a: raster(); return; case 0x06: case 0x16: case 0x26: case 0x36: project(); return; case 0x0e: case 0x1e: case 0x2e: case 0x3e: target(); return;
        case 0x14: case 0x34: { const i16 zr = I(0), xr = I(1), yr = I(2), U = I(3), F = I(4), L = I(5); i16 C, E, sc, se, cs2; inv(cs(xr), 0, sc, se); normD(U * cs(yr) - F * sn(yr), C, E); E = i16(se - E); norm(m15(C, sc), C, E); O(0, zr + trunc(C, E)); O(1, xr + m15(U, sn(yr)) + m15(F, cs(yr))); normD(U * cs(yr) + F * sn(yr), C, E); E = i16(se - E); norm(sn(xr), cs2, E); const i16 tn = m15(sc, cs2); norm(i16(-m15(C, tn)), C, E); O(2, yr + trunc(C, E) + L); return; }
        case 0x0f: case 0x07: O(0, 0); return; case 0x2f: case 0x27: O(0, 0x100); return; case 0x1f: case 0x17: case 0x37: case 0x3f: memset(out, 0, sizeof out); have = 2048; return; default: break; }
        const int k = h == 3 ? 0 : h; if (lo == 1 || lo == 5) { attitude(M[k]); return; } const auto& m = M[k];
        if (lo == 13 || lo == 9) for (int i = 0; i < 3; i++) O(i, m15(I(0), m[i][0]) + m15(I(1), m[i][1]) + m15(I(2), m[i][2])); else if (lo == 3) for (int i = 0; i < 3; i++) O(i, m15(I(0), m[0][i]) + m15(I(1), m[1][i]) + m15(I(2), m[2][i])); else if (lo == 11) O(0, (I(0) * m[0][0] + I(1) * m[0][1] + I(2) * m[0][2]) >> 15);
    }
    static int words(u8 c) { static constexpr u8 t[16] = {2, 4, 7, 3, 2, 4, 3, 1, 3, 3, 1, 3, 3, 3, 2, 1}; const int lo = c & 15, h = c >> 4; if (lo == 4 && (h & 1)) return 6; if (lo == 8 && (h & 1)) return 4; if (lo == 12 && (h & 1)) return 6; return t[lo]; }
    void put(u8 v) override {
        if ((cmd & 0xcf) == 0x0a && have > taken && idle) { if (++taken == have) have = taken = 0; return; }   // writing skips the rest of a raster reply and ends the series
        if (idle) { have = taken = 0; if (v & 0xc0) { cmd = v; return; } cmd = v; need = words(v) * 2; got = 0; idle = false; return; } in[got++] = v; if (got == need) { idle = true; run(); }
    }
    u8 get() override { if (taken >= have) return 0x80; const u8 v = out[taken++]; if (taken == have) { if ((cmd & 0xcf) == 0x0a) raster(), taken = 0; else have = taken = 0; } return v; }
};
struct Dsp2 final : DspBase {
    using DspBase::DspBase; u8 clear = 0; bool sized = false;
    void put(u8 v) override {
        if (idle) { cmd = v; got = 0; have = taken = 0; sized = false; idle = false; need = v == 1 ? 32 : v == 3 || v == 5 || v == 6 ? 1 : v == 9 ? 4 : v == 13 ? 2 : 0; if (!need) idle = true; return; }
        in[got++] = v; if (got < need) return; if (!sized && (cmd == 5 || cmd == 6 || cmd == 13)) { sized = true; need = cmd == 5 ? 1 + 2 * in[0] : cmd == 6 ? 1 + in[0] : 2 + ((in[0] + 1) >> 1); if (got < need) return; } idle = true; run();
    }
    void run() {
        have = taken = 0; switch (cmd) {
        case 1: for (int y = 0; y < 8; y++) { const u8* c = in + y * 4; for (int b = 0; b < 4; b++) { int o = 0; for (int i = 0; i < 4; i++) o |= (c[i] >> (4 + b) & 1) << (7 - 2 * i) | (c[i] >> b & 1) << (6 - 2 * i); out[y * 2 + (b & 1) + (b >> 1) * 16] = u8(o); } } have = 32; break;
        case 3: clear = in[0] & 15; break; case 5: { const int n = in[0]; for (int i = 0; i < n; i++) { const u8 p = in[1 + i], q = in[1 + n + i]; out[i] = u8((q >> 4 == clear ? p & 0xf0 : q & 0xf0) | ((q & 15) == clear ? p & 15 : q & 15)); } have = n; break; }
        case 6: { const int n = in[0]; for (int i = 0; i < n; i++) out[n - 1 - i] = u8(in[1 + i] << 4 | in[1 + i] >> 4); have = n; break; } case 9: { const u32 q = u32(in[0] | in[1] << 8) * u32(in[2] | in[3] << 8); for (int i = 0; i < 4; i++) out[i] = u8(q >> i * 8); have = 4; break; }
        case 13: { const int a = in[0], b = in[1]; const u32 st = a <= b ? 0x10000u : (u32(a) << 17) / u32(b * 2 + 1); u32 x = 0; auto px = [&] { const u32 j = x >> 16; x += st; return j & 1 ? in[2 + (j >> 1)] & 15 : in[2 + (j >> 1)] >> 4; }; for (int i = 0; i < b; i++) { const int l = px(); out[i] = u8(l << 4 | px()); } have = b; break; } default: break; }
    }
    u8 get() override { return taken < have ? out[taken++] : 0xff; }
};
}
