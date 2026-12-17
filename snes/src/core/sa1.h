// SA-1: a second 65C816 at 10.74 MHz with mapper, DMA, arithmetic and timers.
// Behaviour and timing from public documentation and knowledge of bsnes; there is no netlist.
#pragma once
#include "chip.h"
#include "w65816.h"
#include <vector>
#include <cstring>
namespace snes {
struct Sa1 final : Chip {
    const std::vector<u8>& rom; std::vector<u8>& bw; u32 bwMask; bool pal;
    Sa1(const std::vector<u8>& ro, std::vector<u8>& ra, bool p) : rom(ro), bw(ra), bwMask(u32(ra.size()) - 1), pal(p) {}
    struct Bus { Sa1& c; u8 read(u32 a) { return c.cpuRead(a); } void write(u32 a, u8 v) { c.cpuWrite(a, v); } void idle() { c.idle(); } void wait() { c.idle(); c.idle(); } } bus{*this};
    W65816<Bus> cpu{bus}; u8 iram[2048];
    int64_t clock = 0, target = 0; u8 mdr = 0; int vec = -1; u32 lastProg = 0; u8 curOp = 0, prevOp = 0; bool opFirst = false, snapN = false, snapI = false;
    // registers
    bool rdyb, resb, irqFl, nmiFl, nmiPend, tmFl, dmFl, irqEn, tmEn, dmEn, nmiEn, cIrqFl, cdFl, cIrqEn, cdEn, ivsw, nvsw; u8 smeg, cmeg; u16 crv, cnv, civ, snv, siv;
    u8 tmc; u16 hcnt, vcnt, hcr, vcr; int hc, vc; u8 xb[4], sbm, cbm; bool sw46, swen, cwen; u8 bwpa, siwp, ciwp;
    u8 dcnt, cdma; u32 dsa, dda; u16 dtc; bool bbf; u8 brf[16]; int line; bool cc1; u8 mcnt; u16 ma, mb; uint64_t mr; bool ovf; u8 vbd; u32 va; int vbit;

    void state(State& s) override { Chip::base(s); cpu.state(s); s.tail(*this, iram); }
    void power() override {
        memset(iram, 0, sizeof iram); clock = target = 0; mdr = 0; vec = -1; irq = busy = remap = false; snapN = snapI = opFirst = false; curOp = prevOp = 0; lastProg = 0;
        rdyb = false; resb = true; irqFl = nmiFl = nmiPend = tmFl = dmFl = irqEn = tmEn = dmEn = nmiEn = cIrqFl = cdFl = cIrqEn = cdEn = ivsw = nvsw = false; smeg = cmeg = 0; crv = cnv = civ = snv = siv = 0;
        tmc = 0; hcnt = vcnt = hcr = vcr = 0; hc = vc = lag = 0; for (int i = 0; i < 4; i++) xb[i] = u8(i); sbm = cbm = 0; sw46 = swen = cwen = false; bwpa = 15; siwp = ciwp = 0;
        dcnt = cdma = 0; dsa = dda = 0; dtc = 0; bbf = false; memset(brf, 0, 16); line = 0; cc1 = false; mcnt = 0; ma = mb = 0; mr = 0; ovf = false; vbd = 0; va = 0; vbit = 0;
    }

    // ---------------------------------------------------------------- memory
    static bool isRom(u32 a) { return (a & 0x408000) == 0x8000 || (a & 0xc00000) == 0xc00000; }
    static bool isBw(u32 a) { return (a & 0xe00000) == 0x400000 || (a & 0x40e000) == 0x6000; }
    static bool isIram(u32 a) { return (a & 0x40f800) == 0x3000; }
    u32 romAt(u32 a) const {
        if ((a & 0xc00000) == 0xc00000) return u32(xb[a >> 20 & 3] & 7) << 20 | (a & 0xfffff);
        const int i = (a >> 21 & 1) | (a >> 22 & 2); return (u32(xb[i] & 0x80 ? xb[i] & 7 : i) << 20) | (a >> 1 & 0xf8000) | (a & 0x7fff);
    }
    u8 romByte(u32 o) const { return rom[o < rom.size() ? o : o % rom.size()]; }
    void bwWrite(u32 o, u8 v) { if (!swen && !cwen && (o & 0x3ffff) < (0x100u << (bwpa & 15))) return; bw[o & bwMask] = v; }
    u8 bmRead(u32 o) const { if (!bbf) return bw[(o >> 1) & bwMask] >> (o & 1) * 4 & 15; return bw[(o >> 2) & bwMask] >> (o & 3) * 2 & 3; }
    void bmWrite(u32 o, u8 v) { const int s = bbf ? int(o & 3) * 2 : int(o & 1) * 4, m = bbf ? 3 : 15; const u32 q = bbf ? o >> 2 : o >> 1; bwWrite(q, u8((bw[q & bwMask] & ~(m << s)) | (v & m) << s)); }

    // ---------------------------------------------------------------- console side
    bool owns(u32 a) const override { const u32 b = a >> 16, k = a & 0xffff; return (b & 0x40) ? (b & 0xe0) == 0x40 : (k >= 0x2200 && k < 0x2400) || (k >= 0x3000 && k < 0x3800) || (k >= 0x6000 && k < 0x8000) || (b == 0 && k >= 0xe000); }
    u8 read(u32 a, u8 m) override {
        const u32 k = a & 0xffff; if (a & 0x400000) return cc1 ? cc1Read(a & 0xfffff) : bw[a & 0xfffff & bwMask];
        if (k >= 0xe000) { if (nvsw && (k & ~1u) == 0xffea) return u8(snv >> (k & 1) * 8); if (ivsw && (k & ~1u) == 0xffee) return u8(siv >> (k & 1) * 8); return romByte(romAt(a)); }
        if (k >= 0x6000) return bw[(u32(sbm) << 13 | (k & 0x1fff)) & bwMask]; if (k >= 0x3000) return iram[k & 0x7ff];
        if (k == 0x2300) return u8(cIrqFl << 7 | ivsw << 6 | cdFl << 5 | nvsw << 4 | cmeg); if (k == 0x230e) return 0x23; return m;
    }
    void write(u32 a, u8 v) override {
        const u32 k = a & 0xffff; if (a & 0x400000) { bwWrite(a & 0xfffff, v); return; } if (k >= 0xe000) return;
        if (k >= 0x6000) { bwWrite(u32(sbm) << 13 | (k & 0x1fff), v); return; } if (k >= 0x3000) { if (siwp >> (k >> 8 & 7) & 1) iram[k & 0x7ff] = v; return; }
        switch (k) {
        case 0x2200: { if (resb && !(v & 0x20)) start(); resb = v & 0x20; rdyb = v & 0x40; smeg = v & 15; if (v & 0x80) irqFl = true; if (v & 0x10) { nmiFl = true; if (nmiEn) nmiPend = true; } busy = true; break; }
        case 0x2201: cIrqEn = v & 0x80; cdEn = v & 0x20; line5a22(); break;
        case 0x2202: if (v & 0x80) cIrqFl = false; if (v & 0x20) cdFl = false; line5a22(); break;
        case 0x2203: lo(crv, v); break; case 0x2204: hi(crv, v); break; case 0x2205: lo(cnv, v); break; case 0x2206: hi(cnv, v); break; case 0x2207: lo(civ, v); break; case 0x2208: hi(civ, v); break;
        case 0x2220: case 0x2221: case 0x2222: case 0x2223: xb[k & 3] = v & 0x87; remap = true; break;
        case 0x2224: sbm = v & 31; break; case 0x2226: swen = v & 0x80; break; case 0x2228: bwpa = v & 15; break; case 0x2229: siwp = v; break;
        default: if (k >= 0x2231 && k < 0x2238) dmaReg(k, v); }
    }
    static void lo(u16& r, u8 v) { r = u16((r & 0xff00) | v); } static void hi(u16& r, u8 v) { r = u16((r & 255) | v << 8); }
    void line5a22() { irq = (cIrqFl && cIrqEn) || (cdFl && cdEn); }
    void start() { cpu.pc = 0; vec = crv; opFirst = false; pendingReset = true; } bool pendingReset = false;

    // ---------------------------------------------------------------- second CPU
    void runTo(int64_t t) override {
        target = t;
        while (clock < target) {
            if (resb || rdyb) { const int64_t n = (target - clock + 1) & ~int64_t(1); if (!(tmc & 3)) tick(int(n)); else tick(2); continue; }
            if (pendingReset) { pendingReset = false; vec = crv; cpu.reset(); vec = -1; snapN = snapI = false; continue; }
            if (cpu.stopped) { tick(2); continue; }
            if (cpu.waiting) { if (nmiPend || irqLevel()) { cpu.waiting = false; tick(2); snapN = nmiPend; snapI = irqLevel(); } else tick(2); if (cpu.waiting) continue; }
            if (snapN) { snapN = false; nmiPend = false; vec = cnv; cpu.interrupt(0xffea, 0xfffa); vec = -1; continue; }
            if (snapI) { snapI = false; if (!(cpu.pollI & 4)) { vec = civ; cpu.interrupt(0xffee, 0xfffe); vec = -1; continue; } }
            opFirst = true; cpu.step();
        }
    }
    bool irqLevel() const { return (irqFl && irqEn) || (tmFl && tmEn) || (dmFl && dmEn); }
    void poll() { snapN = nmiPend; snapI = irqLevel(); }
    void skipTime(int n) { if (tmc & 0x80) { vc = (vc + ((hc + n) >> 11)) & 0x1ff; hc = (hc + n) & 0x7ff; } else { hc += n; while (hc >= 1364) { hc -= 1364; if (++vc >= (pal ? 312 : 262)) vc = 0; } } }
    int lag = 0; void settle() { if (lag) { const int n = lag; lag = 0; skipTime(n); } }
    void tick(int n) {
        clock += n; if (!(tmc & 3)) { lag += n; if (lag > 1 << 24) settle(); return; }   // no timer on: the counters can wait until someone looks
        for (; n > 0; n -= 2) { skipTime(2); bool t; switch (tmc & 3) { case 1: t = hc == hcnt << 2; break; case 2: t = vc == vcnt && hc == 0; break; default: t = vc == vcnt && hc == hcnt << 2; } if (t) tmFl = true; }
    }
    void idle() { poll(); tick(2); }
    u8 cpuRead(u32 a) {
        poll(); if (vec >= 0 && a >= 0xffe0 && a < 0x10000) { tick(2); return mdr = u8(vec >> (a & 1) * 8); }
        const bool prog = (a & 0xffff) == u16(cpu.pc - 1) && a >> 16 == cpu.pb;
        if (isRom(a)) {
            int c = isRom(cpuAddr) ? 4 : 2; if (opFirst && prog && a != lastProg + 1) { const bool rel = (curOp & 0x1f) == 0x10 || curOp == 0x80; if (!rel || (a & 1)) c += isRom(cpuAddr) ? 4 : 2; } tick(c); mdr = romByte(romAt(a));
        } else if (a & 0x400000) { const u32 b = a >> 16; if ((b & 0xe0) == 0x40) { tick(isBw(cpuAddr) ? 8 : 4); mdr = bw[a & 0xfffff & bwMask]; } else if ((b & 0xf0) == 0x60) { tick(isBw(cpuAddr) ? 8 : 4); mdr = bmRead(a & 0xfffff); } else tick(2); }
        else { const u32 k = a & 0xffff; if (k >= 0x6000) { tick(isBw(cpuAddr) ? 8 : 4); mdr = sw46 ? bmRead(u32(cbm) << 13 | (k & 0x1fff)) : bw[(u32(cbm & 31) << 13 | (k & 0x1fff)) & bwMask]; }
            else if (k < 0x800 || (k >= 0x3000 && k < 0x3800)) { tick(isIram(cpuAddr) ? 4 : 2); mdr = iram[k & 0x7ff]; } else { tick(2); if (k >= 0x2300 && k < 0x2400) mdr = ioRead(k); } }
        if (prog) { if (opFirst) { curOp = mdr; opFirst = false; } lastProg = a; } return mdr;
    }
    void cpuWrite(u32 a, u8 v) {
        poll(); mdr = v; if (isRom(a)) { tick(2); return; }
        if (a & 0x400000) { const u32 b = a >> 16; if ((b & 0xe0) == 0x40) { tick(isBw(cpuAddr) ? 8 : 4); bwWrite(a & 0xfffff, v); } else if ((b & 0xf0) == 0x60) { tick(isBw(cpuAddr) ? 8 : 4); bmWrite(a & 0xfffff, v); } else tick(2); return; }
        const u32 k = a & 0xffff; if (k >= 0x6000) { tick(isBw(cpuAddr) ? 8 : 4); if (sw46) bmWrite(u32(cbm) << 13 | (k & 0x1fff), v); else bwWrite(u32(cbm & 31) << 13 | (k & 0x1fff), v); return; }
        if (k < 0x800 || (k >= 0x3000 && k < 0x3800)) { tick(isIram(cpuAddr) ? 4 : 2); if (ciwp >> (k >> 8 & 7) & 1) iram[k & 0x7ff] = v; return; } tick(2); if (k >= 0x2200 && k < 0x2300) ioWrite(k, v);
    }
    u8 ioRead(u32 k) {
        switch (k) { case 0x2301: return u8(irqFl << 7 | tmFl << 6 | dmFl << 5 | nmiFl << 4 | smeg); case 0x2302: settle(); hcr = u16(hc >> 2); vcr = u16(vc); return u8(hcr); case 0x2303: return u8(hcr >> 8); case 0x2304: return u8(vcr); case 0x2305: return u8(vcr >> 8);
        case 0x2306: case 0x2307: case 0x2308: case 0x2309: case 0x230a: return u8(mr >> (k - 0x2306) * 8); case 0x230b: return u8(ovf << 7); case 0x230c: return u8(vlb()); case 0x230d: { const u8 v = u8(vlb() >> 8); if (vbd & 0x80) { vbit += vbd & 15 ? vbd & 15 : 16; va += vbit >> 3; vbit &= 7; } return v; } default: return mdr; }
    }
    u8 vbr(u32 a) const { a &= 0xffffff; if (isRom(a)) return romByte(romAt(a)); if ((a & 0xe00000) == 0x400000) return bw[a & 0xfffff & bwMask]; const u32 k = a & 0xffff; if (a & 0x400000) return 0; if (k >= 0x6000) return bw[(u32(cbm & 31) << 13 | (k & 0x1fff)) & bwMask]; return iram[k & 0x7ff]; }
    u32 vlb() const { return (vbr(va) | u32(vbr(va + 1)) << 8 | u32(vbr(va + 2)) << 16) >> vbit; }
    void ioWrite(u32 k, u8 v) {
        switch (k) {
        case 0x2209: ivsw = v & 0x40; nvsw = v & 0x10; cmeg = v & 15; if (v & 0x80) cIrqFl = true; line5a22(); break;
        case 0x220a: irqEn = v & 0x80; tmEn = v & 0x40; dmEn = v & 0x20; if (!nmiEn && (v & 0x10) && nmiFl) nmiPend = true; nmiEn = v & 0x10; break;
        case 0x220b: if (v & 0x80) irqFl = false; if (v & 0x40) tmFl = false; if (v & 0x20) dmFl = false; if (v & 0x10) nmiFl = false; break;
        case 0x220c: lo(snv, v); break; case 0x220d: hi(snv, v); break; case 0x220e: lo(siv, v); break; case 0x220f: hi(siv, v); break;
        case 0x2210: settle(); tmc = v & 0x83; break; case 0x2211: lag = 0; hc = vc = 0; break; case 0x2212: lo(hcnt, v); break; case 0x2213: hi(hcnt, v & 1); break; case 0x2214: lo(vcnt, v); break; case 0x2215: hi(vcnt, v & 1); break;
        case 0x2225: sw46 = v & 0x80; cbm = v & 0x7f; break; case 0x2227: cwen = v & 0x80; break; case 0x222a: ciwp = v; break;
        case 0x2230: dcnt = v; if (!(v & 0x80)) line = 0; break; case 0x2238: lo(dtc, v); break; case 0x2239: hi(dtc, v); break; case 0x223f: bbf = v & 0x80; break;
        case 0x2250: mcnt = v & 3; if (v & 2) mr = 0; break; case 0x2251: lo(ma, v); break; case 0x2252: hi(ma, v); break; case 0x2253: lo(mb, v); break; case 0x2254: hi(mb, v); arith(); break;
        case 0x2258: vbd = v & 0x8f; if (!(v & 0x80)) { vbit += v & 15 ? v & 15 : 16; va += vbit >> 3; vbit &= 7; } break; case 0x2259: va = (va & 0xffff00) | v; break; case 0x225a: va = (va & 0xff00ff) | u32(v) << 8; break; case 0x225b: va = (va & 0xffff) | u32(v) << 16; vbit = 0; break;
        default: if (k >= 0x2231 && k < 0x2238) dmaReg(k, v); else if (k >= 0x2240 && k < 0x2250) { brf[k & 15] = v; if ((k & 7) == 7 && (dcnt & 0xb0) == 0xa0) cc2(); } }
    }
    void arith() {
        if (!(mcnt & 2)) { if (!(mcnt & 1)) mr = u32(int16_t(ma) * int16_t(mb)); else { if (!mb) mr = 0; else { const int n = int16_t(ma), d = mb; int r = n % d; if (r < 0) r += d; mr = u32(r) << 16 | u16((n - r) / d); } ma = 0; } }
        else { mr += uint64_t(int64_t(int16_t(ma) * int16_t(mb))); ovf = mr >> 40; mr &= (uint64_t(1) << 40) - 1; } mb = 0;
    }

    // ---------------------------------------------------------------- DMA
    void dmaReg(u32 k, u8 v) {
        auto set = [&](u32& r, int s) { r = (r & ~(255u << s)) | u32(v) << s; };
        switch (k) { case 0x2231: cdma = v; if (v & 0x80) cc1 = false; break; case 0x2232: set(dsa, 0); break; case 0x2233: set(dsa, 8); break; case 0x2234: set(dsa, 16); break; case 0x2235: set(dda, 0); break;
        case 0x2236: set(dda, 8); if ((dcnt & 0xa4) == 0x80) dma(); else if ((dcnt & 0xb0) == 0xb0) { cc1 = true; cdFl = true; line5a22(); } break; case 0x2237: set(dda, 16); if ((dcnt & 0xa4) == 0x84) dma(); break; }
    }
    void dma() {
        const int sd = dcnt & 3; const bool dd = dcnt & 4;
        while (dtc) { dtc--; const u32 s = dsa++, d = dda++; u8 v = 0; if (sd == 0) v = romByte(romAt(s)); else if (sd == 1) v = bw[s & bwMask]; else if (sd == 2) v = iram[s & 0x7ff]; tick(dd || sd == 1 ? 4 : 2); if (dd) bw[d & bwMask] = v; else iram[d & 0x7ff] = v; }
        dmFl = true;
    }
    int cb() const { return (cdma & 3) > 2 ? 2 : cdma & 3; } int width() const { const int n = cdma >> 2 & 7; return n > 5 ? 5 : n; }
    u8 cc1Read(u32 a) {
        const int c = cb(); const u32 m = (1u << (6 - c)) - 1;
        if (!(a & m)) { const int bpp = 2 << (2 - c), bpl = (8 << width()) >> c; const u32 tile = ((a - dsa) & bwMask) >> (6 - c), ty = tile >> width(), tx = tile & ((1u << width()) - 1); u32 p = dsa + ty * 8 * u32(bpl) + tx * u32(bpp);
            for (int y = 0; y < 8; y++, p += u32(bpl)) { uint64_t d = 0; for (int i = 0; i < bpp; i++) d |= uint64_t(bw[(p + u32(i)) & bwMask]) << i * 8; u8 o[8] = {}; for (int x = 0; x < 8; x++) for (int i = 0; i < bpp; i++) { o[i] |= u8((d & 1) << (7 - x)); d >>= 1; }
                for (int i = 0; i < bpp; i++) iram[(dda + u32(y << 1) + u32((i & 6) << 3) + u32(i & 1)) & 0x7ff] = o[i]; } }
        return iram[(dda + (a & m)) & 0x7ff];
    }
    void cc2() {
        const u8* b = &brf[(line & 1) << 3]; const int c = cb(), bpp = 2 << (2 - c); u32 p = dda & 0x7ff & ~((1u << (7 - c)) - 1); p += u32((line & 8) * bpp + (line & 7) * 2);
        for (int i = 0; i < bpp; i++) { u8 o = 0; for (int x = 0; x < 8; x++) o |= u8((b[x] >> i & 1) << (7 - x)); iram[(p + u32((i & 6) << 3) + u32(i & 1)) & 0x7ff] = o; } line = (line + 1) & 15;
    }
};
}
