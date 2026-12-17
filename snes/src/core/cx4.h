// Cx4 (Hitachi HG51B169): runs the program in the cartridge ROM. Its 1024-word constant ROM holds plain
// mathematical tables, computed here (all equal to the dump, tests/cx4rom.cpp). The rest is from knowledge of public documentation.
#pragma once
#include "chip.h"
#include <vector>
#include <cstring>
#include <cmath>
namespace snes {
struct Cx4 final : Chip {
    const std::vector<u8>& rom; u32 table[1024]; u8 ram[0xc00];
    explicit Cx4(const std::vector<u8>& r) : rom(r) {
        const double pi = 3.14159265358979323846; for (int i = 0; i < 256; i++) { table[i] = i ? 0x800000u / u32(i) : 0xffffff; table[256 + i] = u32(0x100000 * std::sqrt(double(i))); }
        for (int i = 0; i < 128; i++) { const double a = i / 128.0; auto cap = [](double v) { const double q = std::floor(v); return q > 0xffffff ? 0xffffffu : u32(q); }; table[512 + i] = cap(0x1000000 * std::sin(a * pi / 2)); table[640 + i] = cap(0x800000 / (pi / 2) * std::asin(a)); table[768 + i] = cap(0x10000 * std::tan(a * pi / 2) + 1e-6); table[896 + i] = cap(0x1000000 * std::cos(a * pi / 2)); }
    }
    u32 a, mul[2], mdr, romb, ramb, mar, dpr, g[16]; u16 pb, p; u8 pc; bool n, z, c, v; struct { u16 pb; u8 pc; } st[8]; u8 sp;
    u32 src, dst, base; u16 len, page; u8 pcReg, wait, irqOff, romEn, vecs[32], susp; int cur; u32 tag[2]; u16 prog[2][256]; bool halt, busOn, busRd; int busT; u32 busA = 0; int64_t clock;
    void power() override { a = mul[0] = mul[1] = mdr = romb = ramb = mar = dpr = 0; memset(g, 0, sizeof g); pb = p = 0; pc = 0; n = z = c = v = false; memset(st, 0, sizeof st); sp = 0; src = dst = base = 0; len = page = 0; pcReg = 0; wait = 0x33; irqOff = 0; romEn = 1; memset(vecs, 0, 32); susp = 0; cur = 0; tag[0] = tag[1] = ~0u; halt = true; busOn = busRd = false; busT = 0; clock = 0; memset(ram, 0, sizeof ram); irq = busy = remap = false; }
    bool owns(u32 ad) const override { return !(ad & 0x400000) && (ad & 0xe000) == 0x6000; }
    void state(State& s) override { Chip::base(s); s.tail(*this, table); }
    // --- console side
    u8 read(u32 ad, u8 m) override {
        const int k = ad & 0x1fff; if (k < 0xc00) return ram[k]; if (k < 0x1f40) return 0;
        switch (k) { case 0x1f40: return u8(src); case 0x1f41: return u8(src >> 8); case 0x1f42: return u8(src >> 16); case 0x1f43: return u8(len); case 0x1f44: return u8(len >> 8); case 0x1f45: return u8(dst); case 0x1f46: return u8(dst >> 8); case 0x1f47: return u8(dst >> 16); case 0x1f48: return u8(cur); case 0x1f49: return u8(base); case 0x1f4a: return u8(base >> 8); case 0x1f4b: return u8(base >> 16); case 0x1f4c: return 0; case 0x1f4d: return u8(page); case 0x1f4e: return u8(page >> 8); case 0x1f4f: return pcReg; case 0x1f50: return wait; case 0x1f51: return irqOff; case 0x1f52: return romEn; default: break; }
        if (k >= 0x1f53 && k < 0x1f60) return u8((!halt) << 6 | irq << 1 | (susp != 0)); if (k >= 0x1f60 && k < 0x1f80) return vecs[k & 31];
        const int q = (k & 0x3f); if (k >= 0x1f80 && q < 48) return u8(g[q / 3] >> (q % 3) * 8); return m;
    }
    void write(u32 ad, u8 d) override {
        const int k = ad & 0x1fff; if (k < 0xc00) { ram[k] = d; return; } if (k < 0x1f40) return; auto s24 = [&](u32& r, int s) { r = (r & ~(255u << s)) | u32(d) << s; };
        switch (k) { case 0x1f40: s24(src, 0); return; case 0x1f41: s24(src, 8); return; case 0x1f42: s24(src, 16); return; case 0x1f43: len = u16((len & 0xff00) | d); return; case 0x1f44: len = u16((len & 255) | d << 8); return; case 0x1f45: s24(dst, 0); return; case 0x1f46: s24(dst, 8); return; case 0x1f47: s24(dst, 16); for (u32 i = 0; i < len; i++) { const u8 b = bus(src + i); clock += 2 * (1 + (wait >> 4 & 7)); busWrite(dst + i, b); } return;
        case 0x1f48: cur = d & 1; if (halt) load(pb); return; case 0x1f49: s24(base, 0); return; case 0x1f4a: s24(base, 8); return; case 0x1f4b: s24(base, 16); tag[0] = tag[1] = ~0u; return; case 0x1f4d: page = u16((page & 0x7f00) | d); return; case 0x1f4e: page = u16((page & 255) | (d & 0x7f) << 8); return;
        case 0x1f4f: pcReg = d; if (halt) { halt = false; busy = true; pb = page; pc = d; } return; case 0x1f50: wait = d & 0x77; return; case 0x1f51: irqOff = d & 1; if (irqOff) irq = false; return; case 0x1f52: romEn = d & 1; return; case 0x1f53: halt = true; busy = false; return; default: break; }
        if (k >= 0x1f60 && k < 0x1f80) { vecs[k & 31] = d; return; } const int q = k & 0x3f; if (k >= 0x1f80 && q < 48) s24(g[q / 3], (q % 3) * 8);
    }
    u8 bus(u32 ad) const { ad &= 0xffffff; if (!(ad & 0x400000) && (ad & 0xe000) == 0x6000) { const int k = ad & 0x1fff; return k < 0xc00 ? ram[k] : 0; } if ((ad & 0x408000) == 0x8000 || (ad & 0xc00000) == 0xc00000) return rom[((ad & 0x3f0000) >> 1 | (ad & 0x7fff)) % rom.size()]; return 0; }
    void busWrite(u32 ad, u8 d) { if (!(ad & 0x400000) && (ad & 0xe000) == 0x6000 && (ad & 0x1fff) < 0xc00) ram[ad & 0x1fff] = d; }
    // --- processor, 20 MHz: 1 instruction per cycle, about 1.07 master clocks
    void runTo(int64_t t) override { const int64_t e = t * 20000 / 21477; if (halt) { clock = e; return; } while (clock < e && !halt) op(); if (halt) { busy = false; if (clock < e) clock = e; } }
    void load(u16 pg) { tag[cur] = base + pg; for (u32 i = 0; i < 256; i++) { const u32 q = base + u32(pg) * 512 + i * 2; prog[cur][i] = u16(bus(q) | bus(q + 1) << 8); } clock += 512 * (1 + (wait >> 4 & 7)) / 1; }
    u16 fetch() { if (tag[cur] != base + pb) { cur ^= 1; if (tag[cur] != base + pb) load(pb); } const u16 o = prog[cur][pc]; if (++pc == 0) pb = (pb + 1) & 0x7fff; return o; }
    void tick(int k) { clock += k; if (busOn) { busT -= k; if (busT <= 0) { busOn = false; if (busRd) mdr = bus(busA); else busWrite(busA, u8(mdr)); } } }
    u32 reg(int i) {
        switch (i) { case 1: return mul[0]; case 2: return mul[1]; case 3: return mdr; case 8: return romb; case 12: return ramb; case 0x13: return mar; case 0x1c: return dpr; case 0x20: return pc; case 0x28: return p; case 0x2e: busOn = busRd = true; busA = mar; busT = 1 + (wait >> 4 & 7); return 0; case 0x2f: busOn = busRd = true; busA = mar; busT = 1 + (wait & 7); return 0; default: break; }
        static constexpr u32 k[16] = {0, 0xffffff, 0xff00, 0xff0000, 0xffff, 0xffff00, 0x800000, 0x7fffff, 0x8000, 0x7fff, 0xff7fff, 0xffff7f, 0x10000, 0xfeffff, 0x100, 0xfeff}; if (i >= 0x50 && i < 0x60) return k[i & 15]; if (i >= 0x60) return g[i & 15]; return 0;
    }
    void setReg(int i, u32 d) { d &= 0xffffff; switch (i) { case 1: mul[0] = d; return; case 2: mul[1] = d; return; case 3: mdr = d; return; case 8: romb = d; return; case 12: ramb = d; return; case 0x13: mar = d; return; case 0x1c: dpr = d; return; case 0x20: pc = u8(d); return; case 0x28: p = d & 0x7fff; return; case 0x2e: busOn = true; busRd = false; busA = mar; busT = 1 + (wait >> 4 & 7); return; case 0x2f: busOn = true; busRd = false; busA = mar; busT = 1 + (wait & 7); return; default: if (i >= 0x60) g[i & 15] = d; } }
    static int32_t sx(u32 x) { return int32_t(x << 8) >> 8; } void nzf(u32 r) { n = r & 0x800000; z = !(r & 0xffffff); }
    u32 add(u32 x, u32 y) { const u32 r = x + y; c = r >> 24; v = ~(x ^ y) & (x ^ r) & 0x800000; nzf(r); return r & 0xffffff; }
    u32 sub(u32 x, u32 y) { const int32_t r = int32_t(x) - int32_t(y); c = r >= 0; v = (x ^ y) & (x ^ u32(r)) & 0x800000; nzf(u32(r)); return u32(r) & 0xffffff; }
    void jump(u16 o, bool t, bool call) { if (!t) return; if (call) { for (int i = 7; i; i--) st[i] = st[i - 1]; st[0].pb = pb; st[0].pc = pc; } if (o & 0x200) pb = p; pc = u8(o); tick(2); }
    void op() {
        const u16 o = fetch(); tick(1); const int i = o >> 10, s = o >> 8 & 3; static constexpr int sh[4] = {0, 1, 8, 16}; auto src2 = [&] { return o & 0x400 ? u32(o & 255) : reg(o & 127); }; const u32 as = (a << sh[s]) & 0xffffff;
        switch (i) {
        case 0x00: case 0x01: case 0x08: case 0x11: break; case 0x02: jump(o, true, false); break; case 0x03: jump(o, z, false); break; case 0x04: jump(o, c, false); break; case 0x05: jump(o, n, false); break; case 0x06: jump(o, v, false); break;
        case 0x07: if (busOn) tick(busT > 0 ? busT : 1); break;
        case 0x09: { const bool f = s == 0 ? v : s == 1 ? c : s == 2 ? z : n; if (f == bool(o & 1)) { if (++pc == 0) pb = (pb + 1) & 0x7fff; tick(1); } break; }
        case 0x0a: jump(o, true, true); break; case 0x0b: jump(o, z, true); break; case 0x0c: jump(o, c, true); break; case 0x0d: jump(o, n, true); break; case 0x0e: jump(o, v, true); break;
        case 0x0f: pb = st[0].pb; pc = st[0].pc; for (int q = 0; q < 7; q++) st[q] = st[q + 1]; st[7].pb = 0; st[7].pc = 0; tick(2); break;
        case 0x10: mar = (mar + 1) & 0xffffff; break; case 0x12: case 0x13: sub(src2(), as); break; case 0x14: case 0x15: sub(as, src2()); break;
        case 0x16: a = (s == 1 ? u32(int32_t(int8_t(a))) : s == 2 ? u32(int32_t(int16_t(a))) : a) & 0xffffff; nzf(a); break;
        case 0x18: case 0x19: { const u32 d = src2(); if (s == 0) a = d; else if (s == 1) mdr = d; else if (s == 2) mar = d; else p = d & 0x7fff; break; }
        case 0x1a: case 0x1b: { const u32 q = (o & 0x400 ? dpr + (o & 255) : a) & 0xfff; const u8 d = q < 0xc00 ? ram[q] : 0; if (s < 3) ramb = (ramb & ~(255u << s * 8)) | u32(d) << s * 8; break; }
        case 0x1c: romb = table[a & 1023]; break; case 0x1d: romb = table[o & 1023]; break;
        case 0x1f: if (s == 0) p = u16((p & 0x7f00) | (o & 255)); else if (s == 1) p = u16((p & 255) | (o & 0x7f) << 8); break;
        case 0x20: case 0x21: a = add(as, src2()); break; case 0x22: case 0x23: a = sub(src2(), as); break; case 0x24: case 0x25: a = sub(as, src2()); break;
        case 0x26: case 0x27: { const int64_t r = int64_t(sx(a)) * sx(src2()); mul[1] = u32(r) & 0xffffff; mul[0] = u32(r >> 24) & 0xffffff; break; }
        case 0x28: case 0x29: a = ~(as ^ src2()) & 0xffffff; nzf(a); break; case 0x2a: case 0x2b: a = as ^ src2(); nzf(a); break; case 0x2c: case 0x2d: a = as & src2(); nzf(a); break; case 0x2e: case 0x2f: a = as | src2(); nzf(a); break;
        case 0x30: case 0x31: { const u32 k = src2() & 31; a = a >> (k > 24 ? 0 : k); nzf(a); break; } case 0x32: case 0x33: { const u32 k = src2() & 31; a = u32(sx(a) >> (k > 24 ? 0 : k)) & 0xffffff; nzf(a); break; }
        case 0x34: case 0x35: { u32 k = src2() & 31; if (k > 24) k = 0; a = (a >> k | a << (24 - k)) & 0xffffff; nzf(a); break; } case 0x36: case 0x37: { const u32 k = src2() & 31; a = a << (k > 24 ? 0 : k) & 0xffffff; nzf(a); break; }
        case 0x38: if (s == 0) setReg(o & 127, a); else if (s == 1) setReg(o & 127, mdr); break;
        case 0x3a: case 0x3b: { const u32 q = (o & 0x400 ? dpr + (o & 255) : a) & 0xfff; if (q < 0xc00 && s < 3) ram[q] = u8(ramb >> s * 8); break; }
        case 0x3c: { const u32 t = a; a = g[o & 15]; g[o & 15] = t; break; } case 0x3d: a = mul[0] = mul[1] = 0; p = 0; ramb = dpr = 0; break;
        case 0x3f: halt = true; if (!irqOff) irq = true; break; default: break;
        }
    }
};
}
