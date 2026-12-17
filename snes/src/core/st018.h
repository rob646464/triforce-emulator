// ST018: an ARM6 (ARMv3, 32-bit mode) with 128 KB program, 32 KB data and 16 KB RAM, running the dumped program.
// Memory map and port behaviour from knowledge of bsnes; cycle counts from ARM's ARM6 data sheet.
#pragma once
#include "chip.h"
#include <cstring>
#include <utility>
#include <vector>
namespace snes {
struct St018 final : Chip {
    using s32 = int32_t; std::vector<u8> rom; u8 ram[0x4000]; const int pal;
    St018(const std::vector<u8>& fw, bool p) : rom(fw), pal(p) { rom.resize(0x28000); memset(ram, 0, sizeof ram); }
    static bool fits(const std::vector<u8>& fw) { return fw.size() == 0x28000; }
    static constexpr int kHz = 21440000;
    u32 r[16], bank[6][7], spsr[6]; bool n, z, c, v, idis, fdis; u8 mode; int64_t clock, readyAt; bool toCpu, toArm, sig, held, refill; u8 dCpu, dArm;
    void state(State& s) override { Chip::base(s); s.raw(ram, sizeof ram); s.tail(*this, r); }
    // --- console side: 00-3F,80-BF:3800-38FF
    bool owns(u32 a) const override { return !(a & 0x400000) && (a & 0xff00) == 0x3800; }
    u8 read(u32 a, u8 m) override { switch (a & 6) { case 0: if (toCpu) toCpu = false; return dCpu; case 2: sig = false; return m; case 4: return status(); default: return m; } }
    void write(u32 a, u8 d) override { switch (a & 6) { case 2: toArm = true; dArm = d; return; case 4: d &= 1; if (held && !d) start(); held = d; return; default: return; } }
    u8 status() const { return u8((clock >= readyAt) << 7 | toArm << 3 | sig << 2 | toCpu); }
    void power() override { dCpu = dArm = 0; held = false; clock = 0; start(); irq = busy = remap = false; }
    void start() { memset(r, 0, sizeof r); memset(bank, 0, sizeof bank); memset(spsr, 0, sizeof spsr); n = z = c = v = false; idis = fdis = true; mode = 0x13; toCpu = toArm = sig = false; refill = true; readyAt = clock + 65536; }
    // --- bus
    u32 get(u32 a, bool byte) {
        clock++; switch (a >> 29) {
        case 0: { const u8* p = &rom[a & 0x1ffff & (byte ? ~0u : ~3u)]; return byte ? *p : word(p); } case 5: { const u8* p = &rom[0x20000 + (a & 0x7fff & (byte ? ~0u : ~3u))]; return byte ? *p : word(p); } case 7: { const u8* p = &ram[a & 0x3fff & (byte ? ~0u : ~3u)]; return byte ? *p : word(p); }
        case 2: switch (a & 0xe000003f) { case 0x40000010: if (toArm) { toArm = false; return dArm; } return 0; case 0x40000020: return status(); default: return 0; }
        case 3: return 0x40404001; default: return 0; }
    }
    static u32 word(const u8* p) { u32 w; memcpy(&w, p, 4); return w; }
    void put(u32 a, u32 w, bool byte) { clock++; if (a >> 29 == 7) { if (byte) ram[a & 0x3fff] = u8(w); else memcpy(&ram[a & 0x3ffc], &w, 4); } else if (a >> 29 == 2) switch (a & 0xe000003f) { case 0x40000000: toCpu = true; dCpu = u8(w); break; case 0x40000010: sig = true; break; default: break; } }
    // --- processor
    void runTo(int64_t t) override { const int64_t e = int64_t((__int128)t * kHz / (pal ? 21281370 : 21477273)); if (held || clock > e) { if (clock < e) { readyAt += e - clock; clock = e; } return; } while (clock < e) step(); }
    u32 psr() const { return u32(n) << 31 | u32(z) << 30 | u32(c) << 29 | u32(v) << 28 | u32(idis) << 7 | u32(fdis) << 6 | mode; }
    static int slot(u8 m) { switch (m & 15) { case 1: return 1; case 2: return 2; case 3: return 3; case 7: return 4; case 11: return 5; default: return 0; } }
    void setMode(u8 m) {
        const int a = slot(mode), b = slot(m); mode = m; if (a == b) return;
        // bank 0 holds the user registers while another mode's are in use
        if (a) { const int lo = a == 1 ? 8 : 13; for (int i = lo; i < 15; i++) { bank[a][i - 8] = r[i]; r[i] = bank[0][i - 8]; } }
        if (b) { const int lo = b == 1 ? 8 : 13; for (int i = lo; i < 15; i++) { bank[0][i - 8] = r[i]; r[i] = bank[b][i - 8]; } }
    }
    void setPsr(u32 w, u32 mask) { if (mask & 0xff000000) { n = w >> 31; z = w >> 30 & 1; c = w >> 29 & 1; v = w >> 28 & 1; } if ((mask & 0xff) && (mode & 15)) { idis = w >> 7 & 1; fdis = w >> 6 & 1; setMode(u8(w & 31)); } }
    void exception(u32 vec, u8 m, u32 lr) { const u32 p = psr(); setMode(m); spsr[slot(m)] = p; r[14] = lr; idis = true; r[15] = vec; refill = true; }
    void step() {
        if (refill) { refill = false; clock += 2; r[15] &= ~3u; }
        const u32 pc = r[15], o = get(pc, false); r[15] = pc + 8;      // what the instruction sees
        const u32 next = pc + 4; bool ok; switch (o >> 28) { case 0: ok = z; break; case 1: ok = !z; break; case 2: ok = c; break; case 3: ok = !c; break; case 4: ok = n; break; case 5: ok = !n; break; case 6: ok = v; break; case 7: ok = !v; break; case 8: ok = c && !z; break; case 9: ok = !c || z; break; case 10: ok = n == v; break; case 11: ok = n != v; break; case 12: ok = !z && n == v; break; case 13: ok = z || n != v; break; case 14: ok = true; break; default: ok = false; }
        if (ok) exec(o, pc); if (!refill) r[15] = next;
    }
    void setR(int d, u32 w) { r[d] = w; if (d == 15) refill = true; }
    u32 shift(u32 w, int type, u32 k, bool imm, bool& cy) const {
        if (imm && !k) { if (type == 0) return w; if (type == 3) { const bool b = w & 1; w = w >> 1 | u32(cy) << 31; cy = b; return w; } k = 32; } if (!k) return w;
        switch (type) { case 0: cy = k <= 32 ? w >> (32 - k) & 1 : 0; return k < 32 ? w << k : 0; case 1: cy = k <= 32 ? w >> (k - 1) & 1 : 0; return k < 32 ? w >> k : 0; case 2: if (k > 31) { cy = w >> 31; return u32(s32(w) >> 31); } cy = w >> (k - 1) & 1; return u32(s32(w) >> k); default: k &= 31; if (k) w = w >> k | w << (32 - k); cy = w >> 31; return w; }
    }
    void exec(u32 o, u32 pc) {
        switch (o >> 25 & 7) {
        case 0: if ((o & 0xf0) == 0x90) { if ((o & 0x1c00000) == 0) multiply(o); else if ((o & 0x1b00000) == 0x1000000) swapMem(o); return; } [[fallthrough]];
        case 1: data(o); return; case 2: case 3: if ((o & 0x2000010) == 0x2000010) { exception(4, 0x1b, pc + 4); return; } single(o); return; case 4: block(o); return;
        case 5: if (o & 0x1000000) r[14] = pc + 4; r[15] = pc + 8 + u32(s32(o << 8) >> 6); refill = true; return;
        case 7: if (o & 0x1000000) { exception(8, 0x13, pc + 4); return; } [[fallthrough]]; default: exception(4, 0x1b, pc + 4); return; }
    }
    void multiply(u32 o) { const u32 m = r[o >> 8 & 15]; u32 q = r[o & 15] * m; if (o & 0x200000) q += r[o >> 12 & 15]; int k = 1; for (u32 x = m; x >>= 2; ) k++; clock += k; setR(int(o >> 16 & 15), q); if (o & 0x100000) { n = q >> 31; z = !q; } }
    void swapMem(u32 o) { const u32 a = r[o >> 16 & 15]; const bool b = o & 0x400000; u32 w = get(a, b); const int k = int(a & 3) * 8; if (!b && k) w = w >> k | w << (32 - k); put(a, r[o & 15], b); clock++; setR(int(o >> 12 & 15), w); }
    void data(u32 o) {
        const int op = o >> 21 & 15, d = int(o >> 12 & 15); const bool s = o & 0x100000; bool cy = c; u32 b, a;
        if (!s && op >= 8 && op < 12) {            // status register transfers
            const bool sp = o & 0x400000; const int k = slot(mode); if (!(o & 0x200000)) { setR(d, sp ? (k ? spsr[k] : psr()) : psr()); return; }
            const u32 w = o & 0x2000000 ? ror(o & 255, (o >> 8 & 15) * 2) : r[o & 15], mask = (o & 0x80000 ? 0xff000000u : 0) | (o & 0x10000 ? 0xffu : 0); if (sp) { if (k) spsr[k] = (spsr[k] & ~mask) | (w & mask); } else setPsr(w, mask); return;
        }
        if (o & 0x2000000) { const u32 k = (o >> 8 & 15) * 2; b = ror(o & 255, k); if (k) cy = b >> 31; a = r[o >> 16 & 15]; }
        else if (o & 0x10) { clock++; const u32 k = r[o >> 8 & 15] & 255; b = r[o & 15] + ((o & 15) == 15 ? 4 : 0); b = shift(b, int(o >> 5 & 3), k, false, cy); a = r[o >> 16 & 15] + ((o >> 16 & 15) == 15 ? 4 : 0); }
        else { b = shift(r[o & 15], int(o >> 5 & 3), o >> 7 & 31, true, cy); a = r[o >> 16 & 15]; }
        u32 q; bool nc = cy, nv = v; auto add = [&](u32 x, u32 y, u32 i) { const uint64_t w = uint64_t(x) + y + i; nc = w >> 32; nv = (~(x ^ y) & (x ^ u32(w))) >> 31; return u32(w); };
        switch (op) { case 0: case 8: q = a & b; break; case 1: case 9: q = a ^ b; break; case 2: case 10: q = add(a, ~b, 1); break; case 3: q = add(b, ~a, 1); break; case 4: case 11: q = add(a, b, 0); break; case 5: q = add(a, b, c); break; case 6: q = add(a, ~b, c); break; case 7: q = add(b, ~a, c); break; case 12: q = a | b; break; case 13: q = b; break; case 14: q = a & ~b; break; default: q = ~b; }
        if (s) { if (d == 15) { const int k = slot(mode); if (k) setPsr(spsr[k], ~0u); } else { n = q >> 31; z = !q; c = nc; v = nv; } } if (op < 8 || op > 11) setR(d, q);
    }
    static u32 ror(u32 w, u32 k) { k &= 31; return k ? w >> k | w << (32 - k) : w; }
    void single(u32 o) {
        const int rn = int(o >> 16 & 15), d = int(o >> 12 & 15); const bool pre = o & 0x1000000, up = o & 0x800000, byte = o & 0x400000, wb = !pre || (o & 0x200000); bool cy = c; const u32 off = o & 0x2000000 ? shift(r[o & 15], int(o >> 5 & 3), o >> 7 & 31, true, cy) : o & 0xfff, base = r[rn], moved = up ? base + off : base - off, a = pre ? moved : base;
        if (o & 0x100000) { u32 w = get(a, byte); if (!byte) w = ror(w, (a & 3) * 8); clock++; if (wb) r[rn] = moved; setR(d, w); } else { put(a, r[d] + (d == 15 ? 4 : 0), byte); if (wb) r[rn] = moved; }
    }
    void block(u32 o) {
        const int rn = int(o >> 16 & 15); const bool pre = o & 0x1000000, up = o & 0x800000, user = o & 0x400000, wb = o & 0x200000, ld = o & 0x100000; const u32 list = o & 0xffff, base = r[rn], cnt = u32(__builtin_popcount(list)) * 4, moved = up ? base + cnt : base - cnt; u32 a = up ? base + (pre ? 4 : 0) : moved + (pre ? 0 : 4);
        const u8 m = mode; const bool other = user && !(ld && (list & 0x8000)); if (other) setMode(0x10); bool first = true; if (ld) { clock++; if (wb) { if (other) setMode(m); r[rn] = moved; if (other) setMode(0x10); } }
        for (int i = 0; i < 16; i++) if (list >> i & 1) { if (ld) setR(i, get(a, false)); else { put(a, r[i] + (i == 15 ? 4 : 0), false); if (first && wb) { if (other) setMode(m); r[rn] = moved; if (other) setMode(0x10); } first = false; } a += 4; }
        if (other) setMode(m); if (ld && user && (list & 0x8000)) { const int k = slot(mode); if (k) setPsr(spsr[k], ~0u); }
    }
};
}
