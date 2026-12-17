// NEC uPD77C25 (DSP-1, 1B, 2, 3, 4) and uPD96050 (ST010, ST011): the processor itself, running the dumped program.
// Instruction set from NEC's data sheet and knowledge of bsnes. One instruction per clock.
#pragma once
#include "chip.h"
#include <cstring>
#include <vector>
namespace snes {
struct NecDsp final : Chip {
    using i16 = int16_t; using i32 = int32_t;
    const bool big; const int hz, pal; const bool hi, large;    // big: uPD96050; hi/large: where the cartridge puts it
    std::vector<u32> prog; std::vector<u16> data; u16 ram[2048];
    // Dump layout: program (3 bytes per word, low byte first), then data (2 bytes per word).
    NecDsp(const std::vector<u8>& fw, int clock, bool palConsole, bool hiRom, bool largeRom) : big(fw.size() > 0x2000), hz(clock), pal(palConsole), hi(hiRom), large(largeRom) {
        const size_t pn = big ? 16384 : 2048, dn = big ? 2048 : 1024; prog.resize(pn); data.resize(dn); const u8* f = fw.data();
        for (auto& w : prog) { w = u32(f[0] | f[1] << 8 | f[2] << 16); f += 3; } for (auto& w : data) { w = u16(f[0] | f[1] << 8); f += 2; } memset(ram, 0, sizeof ram);
    }
    static bool fits(const std::vector<u8>& fw) { return fw.size() == 8192 || fw.size() == 53248; }
    struct Flags { bool ov0, ov1, z, c, s0, s1; } f[2];
    u16 pc, stack[16], rp, dp, ac[2], si, tr, trb, so, dr; i16 k, l, m, n; u8 sp; bool rqm, drs, drc; u16 sr; int64_t clock;
    void power() override { memset(f, 0, sizeof f); memset(stack, 0, sizeof stack); pc = 0; sp = 0; rp = big ? 0x7ff : 0x3ff; dp = ac[0] = ac[1] = si = tr = trb = so = dr = 0; k = l = m = n = 0; rqm = drs = drc = false; sr = 0; clock = 0; if (!big) memset(ram, 0, sizeof ram); irq = busy = remap = false; }
    void battery(std::vector<Span>& v) override { if (big) v.push_back({ram, sizeof ram}); }
    void state(State& s) override { Chip::base(s); s.raw(ram, sizeof ram); s.tail(*this, f); }
    // --- console side
    bool isRam(u32 a) const { const u32 b = a >> 16 & 0x7f; return big && b >= 0x68 && b < 0x70 && !(a & 0x8000); }
    bool owns(u32 a) const override {
        const u32 b = a >> 16 & 0x7f, q = a & 0xffff; if (big) return b >= 0x60 && b < 0x70 && q < 0x8000;
        return hi ? b < 0x20 && q >= 0x6000 && q < 0x8000 : large ? b >= 0x60 && b < 0x70 && q < 0x8000 : b >= 0x20 && b < 0x40 && q >= 0x8000;
    }
    bool isStatus(u32 a) const { return big ? a & 1 : hi ? a & 0x1000 : a & 0x4000; }
    u8 read(u32 a, u8) override {
        if (isRam(a)) { const u16 w = ram[(a & 0xfff) >> 1]; return u8(a & 1 ? w >> 8 : w); }
        if (isStatus(a)) return u8(status() >> 8);
        if (drc) { rqm = false; return u8(dr); } if (!drs) { drs = true; return u8(dr); } rqm = drs = false; return u8(dr >> 8);
    }
    void write(u32 a, u8 v) override {
        if (isRam(a)) { u16& w = ram[(a & 0xfff) >> 1]; w = a & 1 ? u16((w & 0xff) | v << 8) : u16((w & 0xff00) | v); return; }
        if (isStatus(a)) return;
        if (drc) { rqm = false; dr = u16((dr & 0xff00) | v); return; } if (!drs) { drs = true; dr = u16((dr & 0xff00) | v); return; } rqm = drs = false; dr = u16((dr & 0xff) | v << 8);
    }
    u16 status() const { return u16(sr | rqm << 15 | drs << 12 | drc << 10); }
    // --- the processor
    void runTo(int64_t t) override {
        const int64_t e = int64_t((__int128)t * hz / (pal ? 21281370 : 21477273)); const u32 pm = u32(prog.size()) - 1;
        while (clock < e) {
            const u32 o = prog[pc & pm]; const u16 at = pc; pc = u16((pc + 1) & pm); clock++;
            switch (o >> 22) { case 0: op(o); break; case 1: op(o); sp = u8((sp - 1) & (big ? 7 : 3)); pc = stack[sp]; break; case 2: jump(o); if (pc == at) { clock = e; return; } /* waits for the console */ break; default: load(u16(o >> 6), int(o & 15)); }
            const i32 p = i32(k) * l; m = i16(p >> 15); n = i16(u32(p) << 1);
        }
    }
    void op(u32 o) {
        const int alu = o >> 16 & 15, src = o >> 4 & 15, dst = int(o & 15); u16 idb; const u16 dm = data.size() - 1, rm = big ? 2047 : 255;
        switch (src) { case 0: idb = trb; break; case 1: idb = ac[0]; break; case 2: idb = ac[1]; break; case 3: idb = tr; break; case 4: idb = dp; break; case 5: idb = rp; break; case 6: idb = data[rp & dm]; break; case 7: idb = u16(0x8000 - f[0].s1); break;
            case 8: idb = dr; rqm = true; break; case 9: idb = dr; break; case 10: idb = status(); break; case 11: case 12: idb = si; break; case 13: idb = u16(k); break; case 14: idb = u16(l); break; default: idb = ram[dp & rm]; }
        if (alu) {
            const int s = o >> 15 & 1; Flags& g = f[s]; const u32 c = f[s ^ 1].c; const u32 q = ac[s]; u32 p, r; switch (o >> 20 & 3) { case 0: p = ram[dp & rm]; break; case 1: p = idb; break; case 2: p = u16(m); break; default: p = u16(n); }
            switch (alu) { case 1: r = q | p; break; case 2: r = q & p; break; case 3: r = q ^ p; break; case 4: r = q - p; break; case 5: r = q + p; break; case 6: r = q - p - c; break; case 7: r = q + p + c; break; case 8: p = 1; r = q - 1; break; case 9: p = 1; r = q + 1; break;
                case 10: r = ~q & 0xffff; break; case 11: r = q >> 1 | (q & 0x8000); break; case 12: r = (q << 1 | c) & 0xffff; break; case 13: r = (q << 2 | 3) & 0xffff; break; case 14: r = (q << 4 | 15) & 0xffff; break; default: r = (q << 8 | q >> 8) & 0xffff; }
            g.s0 = r & 0x8000; g.z = !(r & 0xffff); if (!g.ov1) g.s1 = g.s0;
            if (alu >= 4 && alu <= 9) { g.c = r >> 16 & 1; g.ov0 = (alu & 1 ? (q ^ r) & ~(q ^ p) : (q ^ r) & (q ^ p)) & 0x8000; g.ov1 = g.ov0 && g.ov1 ? g.s0 == g.s1 : g.ov0 || g.ov1; }
            else { g.c = alu == 11 ? q & 1 : alu == 12 ? q >> 15 : 0; g.ov0 = g.ov1 = false; }
            ac[s] = u16(r);
        }
        load(idb, dst);
        if (dst != 4) { switch (o >> 13 & 3) { case 1: dp = u16((dp & ~15) | ((dp + 1) & 15)); break; case 2: dp = u16((dp & ~15) | ((dp - 1) & 15)); break; case 3: dp &= u16(~15); break; default: break; } dp ^= u16((o >> 9 & 15) << 4); }
        if (dst != 5 && (o & 0x100)) rp = u16((rp - 1) & dm);
    }
    void load(u16 v, int dst) {
        const u16 rm = big ? 2047 : 255;
        switch (dst) { case 1: ac[0] = v; break; case 2: ac[1] = v; break; case 3: tr = v; break; case 4: dp = v & rm; break; case 5: rp = u16(v & (data.size() - 1)); break; case 6: dr = v; rqm = true; break; case 7: sr = v & 0x6b83; drc = v & 0x400; break;
            case 8: case 9: so = v; break; case 10: k = i16(v); break; case 11: k = i16(v); l = i16(data[rp & (data.size() - 1)]); break; case 12: l = i16(v); k = i16(ram[(dp | 0x40) & rm]); break; case 13: l = i16(v); break; case 14: trb = v; break; case 15: ram[dp & rm] = v; break; default: break; }
    }
    void jump(u32 o) {
        const int b = o >> 13 & 0x1ff; const u16 to = u16((pc & 0x2000) | (o & 3) << 11 | (o >> 2 & 0x7ff)); const u16 pm = u16(prog.size() - 1); const Flags &a = f[0], &c = f[1]; bool t = false;
        switch (b) { case 0x000: pc = so & pm; return; case 0x100: pc = to & 0x1fff & pm; return; case 0x101: pc = (to | 0x2000) & pm; return;
            case 0x140: case 0x141: stack[sp] = pc; sp = u8((sp + 1) & (big ? 7 : 3)); pc = (b & 1 ? to | 0x2000 : to & 0x1fff) & pm; return;
            case 0xb0: t = !(dp & 15); break; case 0xb1: t = dp & 15; break; case 0xb2: t = (dp & 15) == 15; break; case 0xb3: t = (dp & 15) != 15; break;
            case 0xbc: t = !rqm; break; case 0xbe: t = rqm; break; case 0xb4: case 0xb8: t = true; break;   // serial port: not connected
            default: { if (b < 0x80 || b > 0xae || (b & 1)) return; const int w = (b - 0x80) >> 2; const Flags& g = w & 1 ? c : a; bool x; switch (w >> 1) { case 0: x = g.c; break; case 1: x = g.z; break; case 2: x = g.ov0; break; case 3: x = g.ov1; break; case 4: x = g.s0; break; default: x = g.s1; } t = x == bool(b & 2); } }
        if (t) pc = to & pm;
    }
};
}
