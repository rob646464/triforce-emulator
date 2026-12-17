// Super FX (GSU-1/GSU-2). Behaviour and timing from public documentation and knowledge of bsnes; there is no netlist.
#pragma once
#include "chip.h"
#include <vector>
#include <cstring>
namespace snes {
struct Gsu final : Chip {
    const std::vector<u8>& rom; std::vector<u8>& ram; u32 romMask, ramMask;
    Gsu(const std::vector<u8>& ro, std::vector<u8>& ra) : rom(ro), ram(ra) { u32 m = 1; while (m < ro.size()) m <<= 1; romMask = m - 1; ramMask = u32(ra.size()) - 1; }
    enum { Z = 2, CY = 4, S = 8, OV = 16, G = 32, R = 64, A1 = 0x100, A2 = 0x200, IL = 0x400, IH = 0x800, B = 0x1000, IRQ = 0x8000 };
    u16 r[16], sfr, cbr; u8 pbr, rombr, rambr, scbr, scmr, colr, por, bramr, cfgr, clsr, pipe, romdr, ramdr; u16 ramar, ramwa; int romcl, ramcl, sreg, dreg; bool r14m, r15m;
    u8 cache[512]; bool valid[32]; struct Pix { u16 off; u8 pend, d[8]; } px[2]; int64_t clock = 0, target = 0;

    void state(State& s) override { Chip::base(s); s.tail(*this, r); }
    void power() override { memset(r, 0, sizeof r); sfr = cbr = 0; pbr = rombr = rambr = scbr = scmr = colr = por = bramr = cfgr = clsr = 0; pipe = 1; romdr = ramdr = 0; ramar = ramwa = 0; romcl = ramcl = sreg = dreg = 0; r14m = r15m = false; memset(cache, 0, 512); memset(valid, 0, 32); memset(px, 0, sizeof px); px[0].off = px[1].off = 0xffff; clock = target = 0; irq = busy = remap = false; }
    bool owns(u32 a) const override { const u32 b = a >> 16 & 0x7f, k = a & 0xffff; return b < 0x40 ? (k >= 0x3000 && k < 0x3500) || k >= 0x6000 : b < 0x60 || (b >= 0x70 && b < 0x74); }

    // ---------------------------------------------------------------- console side
    bool romTaken() const { return (sfr & G) && (scmr & 16); }
    bool ramTaken() const { return (sfr & G) && (scmr & 8); }
    u32 romAt(u32 a) const { return ((a & 0x400000) ? a & 0x1fffff : (a & 0x3f0000) >> 1 | (a & 0x7fff)) & romMask; }
    u8 romByte(u32 o) const { return o < rom.size() ? rom[o] : rom[o % rom.size()]; }
    u8 read(u32 a, u8 mdr) override {
        const u32 b = a >> 16 & 0x7f, k = a & 0xffff;
        if (b >= 0x60 || (b < 0x40 && k >= 0x6000 && k < 0x8000)) return ramTaken() ? mdr : ram[(b >= 0x60 ? a & 0x1ffff : k & 0x1fff) & ramMask];
        if (b >= 0x40 || k >= 0x8000) { static constexpr u8 vec[16] = {0, 1, 0, 1, 4, 1, 0, 1, 0, 1, 8, 1, 0, 1, 12, 1}; return romTaken() ? vec[a & 15] : romByte(romAt(a)); }
        const int i = 0x3000 | (k & 0x3ff); if (i >= 0x3100 && i < 0x3300) return cache[(i - 0x3100 + cbr) & 511];
        if (i < 0x3020) return u8(r[i >> 1 & 15] >> (i & 1) * 8);
        switch (i) { case 0x3030: return u8(sfr); case 0x3031: { const u8 v = u8(sfr >> 8); sfr &= ~IRQ; irq = false; return v; } case 0x3034: return pbr; case 0x3036: return rombr; case 0x303b: return 4; case 0x303c: return rambr; case 0x303e: return u8(cbr); case 0x303f: return u8(cbr >> 8); default: return 0; }
    }
    void write(u32 a, u8 v) override {
        const u32 b = a >> 16 & 0x7f, k = a & 0xffff;
        if (b >= 0x60 || (b < 0x40 && k >= 0x6000 && k < 0x8000)) { ram[(b >= 0x60 ? a & 0x1ffff : k & 0x1fff) & ramMask] = v; return; } if (b >= 0x40 || k >= 0x8000) return;
        const int i = 0x3000 | (k & 0x3ff); if (i >= 0x3100 && i < 0x3300) { const int c = (i - 0x3100 + cbr) & 511; cache[c] = v; if ((c & 15) == 15) valid[c >> 4] = true; return; }
        if (i < 0x3020) { const int n = i >> 1 & 15; r[n] = i & 1 ? u16(v << 8 | (r[n] & 255)) : u16((r[n] & 0xff00) | v); if (n == 14) fetchRom(); if (i == 0x301f) { sfr |= G; state(); } return; }
        switch (i) { case 0x3030: { const bool g = sfr & G; sfr = u16((sfr & 0xff00) | v); if (g && !(sfr & G)) { cbr = 0; flush(); } state(); break; } case 0x3031: sfr = u16(v << 8 | (sfr & 255)); break; case 0x3033: bramr = v & 1; break; case 0x3034: pbr = v & 0x7f; flush(); break; case 0x3037: cfgr = v; break; case 0x3038: scbr = v; break; case 0x3039: clsr = v & 1; break; case 0x303a: scmr = v; state(); break; default: break; }
    }
    void state() { busy = sfr & G; remap = true; }
    void flush() { memset(valid, 0, sizeof valid); }

    // ---------------------------------------------------------------- time and memory
    void runTo(int64_t t) override { target = t; if (!(sfr & G)) { if (romcl) step(romcl); if (ramcl) step(ramcl); clock = t; return; } while (clock < target && (sfr & G)) op(); if (!(sfr & G)) { state(); if (clock < t) clock = t; } }
    int mem() const { return clsr ? 5 : 6; }
    void step(int n) {
        clock += n;
        if (romcl) { romcl -= n < romcl ? n : romcl; if (!romcl) { sfr &= ~R; romdr = rd(u32(rombr) << 16 | r[14]); } }
        if (ramcl) { ramcl -= n < ramcl ? n : ramcl; if (!ramcl) wr(0x700000 | u32(rambr) << 16 | ramwa, ramdr); }
    }
    u8 rd(u32 a) { a &= 0x7fffff; if (a < 0x600000) return romByte(romAt(a)); return a >= 0x700000 ? ram[a & 0x1ffff & ramMask] : 0; }
    void wr(u32 a, u8 v) { a &= 0x7fffff; if (a >= 0x700000) ram[a & 0x1ffff & ramMask] = v; }
    void syncRom() { if (romcl) step(romcl); } void syncRam() { if (ramcl) step(ramcl); }
    void fetchRom() { sfr |= R; romcl = mem(); }
    u8 getb() { syncRom(); return romdr; }
    u8 ldRam(u16 a) { syncRam(); step(clsr ? 3 : 4); return rd(0x700000 | u32(rambr) << 16 | a); }
    void stRam(u16 a, u8 v) { syncRam(); ramcl = mem(); ramwa = a; ramdr = v; }
    u8 fetch(u16 a) {
        const u16 o = u16(a - cbr);
        if (o < 512) { if (!valid[o >> 4]) { u32 d = o & 0xfff0, s = u32(pbr) << 16 | u16((cbr + d) & 0xfff0); for (int n = 0; n < 16; n++) { step(mem()); cache[d++] = rd(s++); } valid[o >> 4] = true; } else step(clsr ? 1 : 2); return cache[o]; }
        if (pbr < 0x60) syncRom(); else syncRam(); step(mem()); return rd(u32(pbr) << 16 | a);
    }
    u8 arg() { const u8 v = pipe; pipe = fetch(++r[15]); r15m = false; return v; }

    // ---------------------------------------------------------------- pixels
    int depth() const { return (scmr & 3) == 0 ? 2 : (scmr & 3) == 3 ? 8 : 4; }
    u32 cell(int x, int y) const { int c; switch (por & 16 ? 3 : (scmr >> 2 & 1) | (scmr >> 4 & 2)) { case 0: c = ((x & 0xf8) << 1) + ((y & 0xf8) >> 3); break; case 1: c = ((x & 0xf8) << 1) + ((x & 0xf8) >> 1) + ((y & 0xf8) >> 3); break; case 2: c = ((x & 0xf8) << 1) + (x & 0xf8) + ((y & 0xf8) >> 3); break; default: c = ((y & 0x80) << 2) + ((x & 0x80) << 1) + ((y & 0x78) << 1) + ((x & 0x78) >> 3); }
        return 0x700000 + u32(c) * u32(depth() << 3) + (u32(scbr) << 10) + u32(y & 7) * 2; }
    void flushPix(Pix& p) {
        if (!p.pend) return; const int bpp = depth(); const u32 a = cell(p.off << 3 & 255, p.off >> 5 & 255);
        for (int n = 0; n < bpp; n++) { const u32 q = a + u32((n >> 1) * 16 + (n & 1)); u8 d = 0; for (int x = 0; x < 8; x++) d |= u8((p.d[x] >> n & 1) << x); if (p.pend != 255) { step(mem()); d = u8((d & p.pend) | (rd(q) & ~p.pend)); } step(mem()); wr(q, d); } p.pend = 0;
    }
    void plot(int x, int y) {
        const bool m8 = (scmr & 3) == 3; if (!(por & 1)) { if (!((m8 && !(por & 8)) ? colr : colr & 15)) return; }
        u8 c = colr; if ((por & 2) && !m8) { if ((x ^ y) & 1) c >>= 4; c &= 15; } const u16 o = u16((y << 5) + (x >> 3));
        if (o != px[0].off) { flushPix(px[1]); px[1] = px[0]; px[0].pend = 0; px[0].off = o; } const int b = (x & 7) ^ 7; px[0].d[b] = c; px[0].pend |= u8(1 << b);
        if (px[0].pend == 255) { flushPix(px[1]); px[1] = px[0]; px[0].pend = 0; }
    }
    u8 rpix(int x, int y) { flushPix(px[1]); flushPix(px[0]); const int bpp = depth(), b = (x & 7) ^ 7; const u32 a = cell(x, y); u8 d = 0; for (int n = 0; n < bpp; n++) { step(mem()); d |= u8((rd(a + u32((n >> 1) * 16 + (n & 1))) >> b & 1) << n); } return d; }
    u8 color(u8 s) const { if (por & 4) return u8((colr & 0xf0) | s >> 4); if (por & 8) return u8((colr & 0xf0) | (s & 15)); return s; }

    // ---------------------------------------------------------------- instructions
    void set(int n, int v) { r[n] = u16(v); if (n == 15) r15m = true; else if (n == 14) r14m = true; }
    void dr(int v) { set(dreg, v); }
    void zs(int v) { sfr = u16((sfr & ~(Z | S)) | (u16(v) ? 0 : Z) | (v & 0x8000 ? S : 0)); }
    void end() { sfr &= ~(B | A1 | A2); sreg = dreg = 0; }
    void flag(int f, bool v) { sfr = u16(v ? sfr | f : sfr & ~f); }
    void branch(bool t) { const int d = int8_t(arg()); if (t) set(15, r[15] + d); }
    void op() {
        const u8 o = pipe; pipe = fetch(r[15]); r15m = false; const int n = o & 15; const u16 s = r[sreg]; const bool a1 = sfr & A1, a2 = sfr & A2;
        switch (o >> 4) {
        case 0: switch (n) {
            case 0: if (!(cfgr & 0x80)) { sfr |= IRQ; irq = true; } sfr &= ~G; pipe = 1; end(); break;
            case 1: end(); break;
            case 2: if (cbr != (r[15] & 0xfff0)) { cbr = r[15] & 0xfff0; flush(); } end(); break;
            case 3: flag(CY, s & 1); dr(s >> 1); zs(s >> 1); end(); break;
            case 4: { const bool c = s & 0x8000; const int v = s << 1 | !!(sfr & CY); dr(v); zs(v); flag(CY, c); end(); break; }
            default: { const bool sv = !!(sfr & S) != !!(sfr & OV); bool t = true; switch (n) { case 5: break; case 6: t = !sv; break; case 7: t = sv; break; case 8: t = !(sfr & Z); break; case 9: t = sfr & Z; break; case 10: t = !(sfr & S); break; case 11: t = sfr & S; break; case 12: t = !(sfr & CY); break; case 13: t = sfr & CY; break; case 14: t = !(sfr & OV); break; case 15: t = sfr & OV; break; } branch(t); }
            } break;
        case 1: if (sfr & B) { set(n, s); end(); } else dreg = n; break;
        case 2: sreg = dreg = n; sfr |= B; break;
        case 3: if (n < 12) { ramar = r[n]; stRam(ramar, u8(s)); if (!a1) stRam(ramar ^ 1, u8(s >> 8)); end(); }
            else if (n == 12) { r[12]--; zs(r[12]); if (!(sfr & Z)) set(15, r[13]); end(); } else { sfr &= ~B; sfr |= n == 13 ? A1 : n == 14 ? A2 : A1 | A2; } break;
        case 4: if (n < 12) { ramar = r[n]; int v = ldRam(ramar); if (!a1) v |= ldRam(ramar ^ 1) << 8; dr(v); end(); }
            else if (n == 12) { if (!a1) { plot(u8(r[1]), u8(r[2])); r[1]++; } else { const int v = rpix(u8(r[1]), u8(r[2])); dr(v); zs(v); } end(); }
            else if (n == 13) { const int v = s >> 8 | s << 8; dr(v); zs(v); end(); }
            else if (n == 14) { if (!a1) colr = color(u8(s)); else por = u8(s & 31); end(); }
            else { dr(~s); zs(~s); end(); } break;
        case 5: { const int q = a2 ? n : r[n], v = s + q + (a1 ? !!(sfr & CY) : 0); flag(OV, ~(s ^ q) & (q ^ v) & 0x8000); flag(CY, v >= 0x10000); zs(v); dr(v); end(); break; }
        case 6: { const int q = a2 && !a1 ? n : r[n], v = s - q - (!a2 && a1 ? !(sfr & CY) : 0); flag(OV, (s ^ q) & (s ^ v) & 0x8000); flag(CY, v >= 0); zs(v); if (!(a1 && a2)) dr(v); end(); break; }
        case 7: if (!n) { const int v = (r[7] & 0xff00) | r[8] >> 8; dr(v); flag(OV, v & 0xc0c0); flag(S, v & 0x8080); flag(CY, v & 0xe0e0); flag(Z, v & 0xf0f0); } else { const int q = a2 ? n : r[n], v = s & (a1 ? ~q : q); dr(v); zs(v); } end(); break;
        case 8: { const int q = a2 ? n : r[n], v = a1 ? u8(s) * u8(q) : int8_t(s) * int8_t(q); dr(v); zs(v); end(); if (!(cfgr & 0x20)) step(clsr ? 1 : 2); break; }
        case 9: if (!n) { stRam(ramar, u8(s)); stRam(ramar ^ 1, u8(s >> 8)); end(); } else if (n < 5) { r[11] = u16(r[15] + n); end(); } else if (n == 5) { const int v = int8_t(s); dr(v); zs(v); end(); }
            else if (n == 6) { const int v = a1 ? (int16_t(s) >> 1) + ((s + 1) >> 16) : int16_t(s) >> 1; flag(CY, s & 1); dr(v); zs(v); end(); }
            else if (n == 7) { const int c = s & 1, v = !!(sfr & CY) << 15 | s >> 1; flag(CY, c); dr(v); zs(v); end(); }
            else if (n < 14) { if (!a1) set(15, r[n]); else { pbr = r[n] & 0x7f; set(15, s); cbr = r[15] & 0xfff0; flush(); } end(); }
            else if (n == 14) { const int v = s & 255; dr(v); sfr = u16((sfr & ~(Z | S)) | (v ? 0 : Z) | (v & 0x80 ? S : 0)); end(); }
            else { const u32 v = u32(int16_t(s) * int16_t(r[6])); if (a1) r[4] = u16(v); dr(int(v >> 16)); zs(int(v >> 16)); flag(CY, v & 0x8000); end(); step((cfgr & 0x20 ? 3 : 7) * (clsr ? 1 : 2)); } break;
        case 10: if (a1) { ramar = u16(arg() << 1); int v = ldRam(ramar); v |= ldRam(ramar ^ 1) << 8; set(n, v); } else if (a2) { ramar = u16(arg() << 1); stRam(ramar, u8(r[n])); stRam(ramar ^ 1, u8(r[n] >> 8)); } else set(n, int8_t(arg())); end(); break;
        case 11: if (sfr & B) { const int v = r[n]; dr(v); flag(OV, v & 0x80); zs(v); end(); } else sreg = n; break;
        case 12: if (!n) { const int v = s >> 8; dr(v); sfr = u16((sfr & ~(Z | S)) | (v ? 0 : Z) | (v & 0x80 ? S : 0)); } else { const int q = a2 ? n : r[n], v = a1 ? s ^ q : s | q; dr(v); zs(v); } end(); break;
        case 13: if (n < 15) { set(n, r[n] + 1); zs(r[n]); end(); } else { if (!a2) colr = color(getb()); else if (!a1) { syncRam(); rambr = s & 1; } else { syncRom(); rombr = s & 0x7f; } end(); } break;
        case 14: if (n < 15) { set(n, r[n] - 1); zs(r[n]); end(); } else { const int g = getb(); dr(!a1 && !a2 ? g : a1 && !a2 ? g << 8 | (s & 255) : a2 && !a1 ? (s & 0xff00) | g : int8_t(g)); end(); } break;
        case 15: if (a1) { u16 a = arg(); a |= u16(arg() << 8); ramar = a; int v = ldRam(a); v |= ldRam(a ^ 1) << 8; set(n, v); } else if (a2) { u16 a = arg(); a |= u16(arg() << 8); ramar = a; stRam(a, u8(r[n])); stRam(a ^ 1, u8(r[n] >> 8)); } else { int v = arg(); v |= arg() << 8; set(n, v); } end(); break;
        }
        if (r14m) { r14m = false; fetchRom(); } if (r15m) r15m = false; else r[15]++;
    }
};
}
