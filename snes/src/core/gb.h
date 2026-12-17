// Game Boy (the SGB-CPU inside a Super Game Boy: a DMG with its joypad and screen pins wired to the ICD2).
// CPU stepped per machine cycle, picture per dot. From public documentation (Pan Docs, "The Cycle-Accurate Game
// Boy Docs") and knowledge of SameBoy and the mooneye tests; no netlist was used.
#pragma once
#include <algorithm>
#include "gbapu.h"
#include "gbcart.h"
namespace snes {
// Host: pixel(2-bit colour), hreset(), vreset(), pins(p14, p15), joy() -> low 4 bits, sound() after every machine cycle
template <class Host> struct GameBoy {
    using u8 = uint8_t; using u16 = uint16_t;
    Host& host; GbCart cart; GbApu apu; u8 boot[256] = {}; int64_t t = 0;   // clocks
    u8 vram[0x2000], wram[0x2000], oam[0xa0], hram[0x80];
    // processor
    u8 A, F, B, C, D, E, H, L, ie, iflag; u16 sp, pc; bool ime, imeNext, halted, haltBug, locked, bootOn;
    // timer, joypad, serial, OAM copy
    u16 div; u8 tima, tma, tac, p1, sb, sc, dmaReg, dmaByte, dmaSrc; int reload, sbits, dmaN, dmaWait; bool dmaOn;
    // picture
    u8 lcdc, stat, scy, scx, ly, lyc, bgp, obp0, obp1, wy, wx; int dot, mode, cmpLy, irqMode; bool statLine, first, tail;
    struct Obj { u8 y, x, tile, attr; } obj[10]; struct OP { u8 c, pal, pri; } ob[8];
    int nObj, oi, winLine, bgN, bgR, fs, px, fx, objWait, startWait; u8 bg[8], ft, fl, fh; bool wyHit, inWin, winUsed, drawing;
    explicit GameBoy(Host& h) : host(h) {}

    void state(State& s) { cart.state(s); s.raw(&apu, sizeof apu); s.tail(*this, t); }
    void power() {
        memset(vram, 0, sizeof vram); uint32_t s = 1; for (auto& b : wram) { s = s * 1103515245 + 12345; b = u8(s >> 16); } memset(oam, 0, sizeof oam); memset(hram, 0, sizeof hram);
        A = F = B = C = D = E = H = L = ie = iflag = 0; sp = pc = 0; ime = imeNext = halted = haltBug = locked = false; bootOn = true;
        div = 0; tima = tma = tac = p1 = sb = sc = dmaByte = dmaSrc = 0; dmaReg = 0xff; reload = sbits = dmaN = dmaWait = 0; dmaOn = false;
        lcdc = stat = scy = scx = ly = lyc = bgp = obp0 = obp1 = wy = wx = 0; dot = mode = cmpLy = 0; irqMode = -1; statLine = first = tail = false;
        nObj = oi = winLine = bgN = bgR = fs = px = fx = objWait = startWait = 0; ft = fl = fh = 0; wyHit = inWin = winUsed = drawing = false; apu.power(); cart.power();
    }

    // ---------------------------------------------------------------- time
    void tick() {
        t += 4;
        if (reload == 1) { reload = 2; tima = tma; iflag |= 4; } else if (reload == 2) reload = 0;
        setDiv(u16(div + 4));
        if (dmaOn) { if (dmaN == 160) dmaOn = false; else { dmaByte = raw(u16((dmaSrc >= 0xe0 ? dmaSrc - 0x20 : dmaSrc) << 8 | dmaN)); oam[dmaN++] = dmaByte; } }
        if (dmaWait && !--dmaWait) { dmaOn = true; dmaN = 0; dmaSrc = dmaReg; }
        if (lcdc & 0x80) for (int i = 0; i < 4; i++) ppuDot();
        apu.clock(4); host.sound();
    }
    u16 timerBit() const { static const u16 b[4] = {512, 8, 32, 128}; return tac & 4 ? b[tac & 3] : 0; }
    void setDiv(u16 n) {
        const u16 fell = div & ~n; div = n;
        if (fell & timerBit()) incTima();
        if (fell & 0x1000) apu.frame();
        if ((fell & 0x100) && (sc & 0x81) == 0x81) { sb = u8(sb << 1 | 1); if (++sbits == 8) { sbits = 0; sc &= 0x7f; iflag |= 8; } }   // nothing plugged in
    }
    void incTima() { if (!++tima) reload = 1; }

    // ---------------------------------------------------------------- memory
    u8 raw(u16 a) {
        if (a < 0x8000) return bootOn && a < 0x100 ? boot[a] : cart.romRead(a);
        if (a < 0xa000) return vram[a & 0x1fff];
        if (a < 0xc000) return cart.ramRead(a);
        return wram[a & 0x1fff];
    }
    bool lcdOn() const { return lcdc & 0x80; }
    bool vramLocked() const { return lcdOn() && mode == 3; }
    bool oamLocked() const { return lcdOn() && (mode >= 2 || (mode == 0 && !first && ly < 144 && !drawing && dot < 4 && dot > 0)); }
    // during an OAM copy the CPU sees the copied byte on the bus that the copy uses
    bool clash(u16 a) const { return dmaOn && a < 0xfe00 && (dmaSrc >= 0x80 && dmaSrc < 0xa0) == (a >= 0x8000 && a < 0xa000); }
    u8 read(u16 a) {
        tick();
        if (clash(a)) return dmaByte;
        if (a < 0xfe00) return a >= 0x8000 && a < 0xa000 && vramLocked() ? 0xff : raw(a);
        if (a < 0xff00) return dmaOn || oamLocked() ? 0xff : a < 0xfea0 ? oam[a & 0xff] : 0;
        if (a >= 0xff80) return a == 0xffff ? ie : hram[a & 0x7f];
        if (a >= 0xff10 && a < 0xff40) return apu.read((a & 0xff) - 0x10);
        switch (a & 0xff) {
        case 0x00: return u8(0xc0 | (p1 & 0x30) | host.joy()); case 0x01: return sb; case 0x02: return sc | 0x7e;
        case 0x04: return u8(div >> 8); case 0x05: return tima; case 0x06: return tma; case 0x07: return tac | 0xf8; case 0x0f: return iflag | 0xe0;
        case 0x40: return lcdc; case 0x41: return u8(0x80 | (stat & 0x78) | (cmpLy == lyc) << 2 | (lcdOn() ? mode : 0)); case 0x42: return scy; case 0x43: return scx; case 0x44: return ly; case 0x45: return lyc;
        case 0x46: return dmaReg; case 0x47: return bgp; case 0x48: return obp0; case 0x49: return obp1; case 0x4a: return wy; case 0x4b: return wx; default: return 0xff;
        }
    }
    void write(u16 a, u8 v) {
        tick();
        if (a < 0x8000) { cart.write(a, v, t); return; }
        if (clash(a)) return;
        if (a < 0xa000) { if (!vramLocked()) vram[a & 0x1fff] = v; return; }
        if (a < 0xc000) { cart.ramWrite(a, v, t); return; }
        if (a < 0xfe00) { wram[a & 0x1fff] = v; return; }
        if (a < 0xff00) { if (a < 0xfea0 && !dmaOn && !oamLocked()) oam[a & 0xff] = v; return; }
        if (a >= 0xff80) { if (a == 0xffff) ie = v; else hram[a & 0x7f] = v; return; }
        if (a >= 0xff10 && a < 0xff40) { apu.write((a & 0xff) - 0x10, v, div & 0x1000); return; }
        switch (a & 0xff) {
        case 0x00: p1 = v; host.pins(v >> 4 & 1, v >> 5 & 1); break; case 0x01: sb = v; break; case 0x02: sc = v; sbits = 0; break; case 0x04: setDiv(0); break;
        case 0x05: if (reload != 2) { tima = v; reload = 0; } break; case 0x06: tma = v; if (reload == 2) tima = v; break;
        case 0x07: { const bool o = div & timerBit(); tac = v; if (o && !(div & timerBit())) incTima(); break; }
        case 0x0f: iflag = v & 31; break; case 0x40: setLcdc(v); break;
        case 0x41: if (lcdOn()) { stat = irqMode == 2 ? 0x58 : 0x78; irqLine(); } stat = v & 0x78; if (lcdOn()) irqLine(); break;    // DMG: all sources are on for a moment
        case 0x42: scy = v; break; case 0x43: scx = v; break; case 0x45: lyc = v; if (lcdOn()) irqLine(); break;
        case 0x46: dmaReg = v; dmaWait = 2; break; case 0x47: bgp = v; break; case 0x48: obp0 = v; break; case 0x49: obp1 = v; break; case 0x4a: wy = v; break; case 0x4b: wx = v; break;
        case 0x50: if (v & 1) bootOn = false; break; default: break;
        }
    }

    // ---------------------------------------------------------------- picture
    void setLcdc(u8 v) {
        const bool o = lcdOn(), n = v & 0x80; lcdc = v;
        if (o && !n) { ly = 0; dot = mode = 0; statLine = tail = drawing = false; irqMode = -1; host.vreset(); }
        if (!o && n) { ly = 0; dot = mode = cmpLy = 0; first = true; irqMode = -1; winLine = 0; wyHit = false; nObj = 0; irqLine(); host.vreset(); }
    }
    void irqLine() {
        const bool l = ((stat & 0x40) && cmpLy == lyc) || (irqMode == 0 && (stat & 8)) || (irqMode == 1 && (stat & 0x10)) || (irqMode == 2 && (stat & 0x20));
        if (l && !statLine) iflag |= 2; statLine = l;
    }
    void ppuDot() {
        dot++;
        if (tail) {                                                     // line 153 after its first clocks: LY already reads 0
            if (dot == 8) { cmpLy = -1; irqLine(); } else if (dot == 12) { cmpLy = 0; irqLine(); }
            else if (dot == 456) { tail = false; dot = 0; mode = 0; winLine = 0; wyHit = false; host.vreset(); }
            return;
        }
        if (drawing) drawDot();
        else if (first) { if (dot == 78) startLine(); }                 // no sprite search in the first line after switching on
        else if (ly < 144) switch (dot) {
            case 1: if (ly) { irqMode = 2; cmpLy = -1; } else { irqMode = -1; cmpLy = 0; } irqLine(); break;
            case 4: mode = 2; irqMode = 2; cmpLy = ly; irqLine(); irqMode = -1; irqLine(); if (wy == ly && (lcdc & 0x20)) wyHit = true; break;
            case 80: scan(); break; case 84: startLine(); break; default: break;
        } else switch (dot) {
            case 1: if (ly == 144) irqMode = 2; cmpLy = -1; irqLine(); break;
            case 4: if (ly == 144) { mode = 1; iflag |= 1; irqMode = 1; } cmpLy = ly; irqLine(); if (ly == 153) { ly = 0; tail = true; } break; default: break;
        }
        if (dot == 456) { dot = 0; first = false; ly++; if (ly <= 144) host.hreset(); }
    }
    void scan() {
        const int h = lcdc & 4 ? 16 : 8; nObj = 0;
        for (int i = 0; i < 40 && nObj < 10; i++) { const u8* o = oam + i * 4; const int d = ly + 16 - o[0]; if (d >= 0 && d < h) obj[nObj++] = {o[0], o[1], o[2], o[3]}; }
        std::stable_sort(obj, obj + nObj, [](const Obj& a, const Obj& b) { return a.x < b.x; });
    }
    void startLine() { mode = 3; irqMode = -1; irqLine(); drawing = true; bgN = 8; bgR = 0; memset(bg, 0, sizeof bg); memset(ob, 0, sizeof ob); fs = fx = oi = objWait = 0; px = -16; inWin = false; startWait = 4; if (wy == ly && (lcdc & 0x20)) wyHit = true; }
    int tileRow() const { const int y = inWin ? winLine : ly + scy; return (lcdc & 0x10 ? ft * 16 : 0x1000 + int8_t(ft) * 16) + (y & 7) * 2; }
    void fetchStep() {
        switch (fs) {
        case 0: { const int map = lcdc & (inWin ? 0x40 : 8) ? 0x1c00 : 0x1800, x = inWin ? fx & 31 : ((scx >> 3) + fx) & 31, y = (inWin ? winLine : (ly + scy) & 255) >> 3; ft = vram[map + y * 32 + x]; fs = 1; break; }
        case 2: fl = vram[tileRow()]; fs = 3; break;
        case 4: fh = vram[tileRow() + 1]; fs = 5; [[fallthrough]];
        case 5: case 6:
            if (bgN) { fs = 6; break; }
            for (int i = 0; i < 8; i++) bg[i] = u8((fl >> (7 - i) & 1) | (fh >> (7 - i) & 1) << 1);
            bgR = 0; bgN = 8; fs = 0; fx++; break;
        default: fs++;
        }
    }
    void drawDot() {
        if (startWait) { startWait--; return; }
        if (!inWin && wyHit && (lcdc & 0x20) && wx < 167 && px >= -8 && px == wx - 7) { inWin = winUsed = true; bgN = 0; fs = fx = 0; }
        while (oi < nObj && obj[oi].x < px + 8) oi++;
        if (oi < nObj && px >= -8 && obj[oi].x == px + 8 && (lcdc & 2)) {
            if (!objWait) { if (fs < 5 || !bgN) { fetchStep(); return; } objWait = 6; }
            if (--objWait) return;
            mixObj(obj[oi++]); if (oi < nObj && obj[oi].x == px + 8) return;
        }
        if (bgN) {
            const u8 b = bg[bgR++]; bgN--;
            if (px < -8 && (px & 7) == (scx & 7)) px = -8;      // drops the first SCX & 7 pixels
            if (px < -8) px = px == -9 ? -16 : px + 1;
            else {
                const OP o = ob[0]; memmove(ob, ob + 1, sizeof(OP) * 7); ob[7] = {};
                if (px >= 0) { const int c = lcdc & 1 ? b : 0; host.pixel(o.c && (lcdc & 2) && !(o.pri && c) ? (o.pal ? obp1 : obp0) >> o.c * 2 & 3 : bgp >> c * 2 & 3); }
                px++;
            }
        }
        fetchStep();
        if (px == 160) { drawing = false; mode = 0; irqMode = 0; irqLine(); if (winUsed) { winLine++; winUsed = false; } }
    }
    void mixObj(const Obj& o) {
        const int h = lcdc & 4 ? 16 : 8; int y = (ly + 16 - o.y) & (h - 1); if (o.attr & 0x40) y = h - 1 - y;
        const int a = (h == 16 ? o.tile & 0xfe : o.tile) * 16 + y * 2; const u8 l = vram[a], k = vram[a + 1];
        for (int i = 0; i < 8; i++) { const int b = o.attr & 0x20 ? i : 7 - i; const u8 c = u8((l >> b & 1) | (k >> b & 1) << 1); if (c && !ob[i].c) ob[i] = {c, u8(o.attr >> 4 & 1), u8(o.attr >> 7)}; }
    }

    // ---------------------------------------------------------------- processor
    u16 hl() const { return u16(H << 8 | L); }
    void hl(u16 v) { H = u8(v >> 8); L = u8(v); }
    u8 imm() { return read(pc++); }
    u16 imm16() { const u8 l = imm(); return u16(l | imm() << 8); }
    u8 get(int i) { switch (i) { case 0: return B; case 1: return C; case 2: return D; case 3: return E; case 4: return H; case 5: return L; case 6: return read(hl()); default: return A; } }
    void set(int i, u8 v) { switch (i) { case 0: B = v; break; case 1: C = v; break; case 2: D = v; break; case 3: E = v; break; case 4: H = v; break; case 5: L = v; break; case 6: write(hl(), v); break; default: A = v; } }
    u16 rp(int i) const { return i == 0 ? u16(B << 8 | C) : i == 1 ? u16(D << 8 | E) : i == 2 ? hl() : sp; }
    void rp(int i, u16 v) { if (i == 0) { B = u8(v >> 8); C = u8(v); } else if (i == 1) { D = u8(v >> 8); E = u8(v); } else if (i == 2) hl(v); else sp = v; }
    bool cond(int i) const { return bool(F & (i & 2 ? 0x10 : 0x80)) == bool(i & 1); }
    void push(u16 v) { tick(); write(--sp, u8(v >> 8)); write(--sp, u8(v)); }
    u16 pop() { const u8 l = read(sp++); return u16(l | read(sp++) << 8); }
    void alu(int op, u8 v) {
        const int c = F >> 4 & 1;
        switch (op) {
        case 0: case 1: { const int k = op ? c : 0, r = A + v + k; F = u8(!(r & 255) << 7 | ((A & 15) + (v & 15) + k > 15) << 5 | (r > 255) << 4); A = u8(r); return; }
        case 2: case 3: case 7: { const int k = op == 3 ? c : 0, r = A - v - k; F = u8(!(r & 255) << 7 | 0x40 | ((A & 15) - (v & 15) - k < 0) << 5 | (r < 0) << 4); if (op != 7) A = u8(r); return; }
        case 4: A &= v; F = u8(!A << 7 | 0x20); return; case 5: A ^= v; F = u8(!A << 7); return; default: A |= v; F = u8(!A << 7);
        }
    }
    u8 shift(int op, u8 v) {
        int c = F >> 4 & 1; u8 r;
        switch (op) { case 0: c = v >> 7; r = u8(v << 1 | c); break; case 1: c = v & 1; r = u8(v >> 1 | c << 7); break; case 2: r = u8(v << 1 | c); c = v >> 7; break; case 3: r = u8(v >> 1 | c << 7); c = v & 1; break; case 4: c = v >> 7; r = u8(v << 1); break; case 5: c = v & 1; r = u8(v >> 1 | (v & 0x80)); break; case 6: c = 0; r = u8(v << 4 | v >> 4); break; default: c = v & 1; r = v >> 1; }
        F = u8(!r << 7 | c << 4); return r;
    }
    void step() {
        if (locked) { tick(); return; }
        if (halted) { if (!(ie & iflag & 31)) { tick(); if (!(ie & iflag & 31)) return; } halted = false; }
        if (ime && (ie & iflag & 31)) {
            ime = imeNext = false; tick(); tick(); tick(); write(--sp, u8(pc >> 8)); const u8 e = ie; write(--sp, u8(pc));   // the push can change IE
            const int p = e & iflag & 31; if (!p) { pc = 0; return; } const int n = __builtin_ctz(unsigned(p)); iflag &= u8(~(1 << n)); pc = u16(0x40 + n * 8); return;
        }
        if (imeNext) { ime = true; imeNext = false; }
        const u8 o = read(pc); if (haltBug) haltBug = false; else pc++;
        const int y = o >> 3 & 7, z = o & 7;
        switch (o >> 6) {
        case 1: if (o == 0x76) { if (!ime && (ie & iflag & 31)) haltBug = true; else halted = true; } else set(y, get(z)); return;
        case 2: alu(y, get(z)); return;
        case 0: low(y, z); return;
        default: high(y, z);
        }
    }
    void low(int y, int z) {
        switch (z) {
        case 0:
            if (y == 0) return;
            if (y == 1) { const u16 a = imm16(); write(a, u8(sp)); write(u16(a + 1), u8(sp >> 8)); return; }
            if (y == 2) { pc++; setDiv(0); return; }                    // STOP: the SGB ignores it
            { const int8_t d = int8_t(imm()); if (y == 3 || cond(y - 4)) { tick(); pc = u16(pc + d); } } return;
        case 1: if (!(y & 1)) rp(y >> 1, imm16()); else { tick(); const int a = hl(), b = rp(y >> 1); F = u8((F & 0x80) | ((a & 0xfff) + (b & 0xfff) > 0xfff) << 5 | (a + b > 0xffff) << 4); hl(u16(a + b)); } return;
        case 2: { const int k = y >> 1; const u16 a = k < 2 ? rp(k) : hl(); if (y & 1) A = read(a); else write(a, A); if (k == 2) hl(u16(a + 1)); if (k == 3) hl(u16(a - 1)); return; }
        case 3: tick(); rp(y >> 1, u16(rp(y >> 1) + (y & 1 ? -1 : 1))); return;
        case 4: { const u8 v = u8(get(y) + 1); F = u8((F & 0x10) | !v << 7 | !(v & 15) << 5); set(y, v); return; }
        case 5: { const u8 v = u8(get(y) - 1); F = u8((F & 0x10) | !v << 7 | 0x40 | ((v & 15) == 15) << 5); set(y, v); return; }
        case 6: set(y, imm()); return;
        default: switch (y) {
            case 4: { int a = A; if (F & 0x40) { if (F & 0x20) a -= 6; if (F & 0x10) a -= 0x60; } else { const bool hi = (F & 0x10) || A > 0x99; if ((F & 0x20) || (a & 15) > 9) a += 6; if (hi) { a += 0x60; F |= 0x10; } } A = u8(a); F = u8((F & 0x50) | !A << 7); return; }
            case 5: A = u8(~A); F |= 0x60; return; case 6: F = u8((F & 0x80) | 0x10); return; case 7: F = u8((F & 0x80) | ((F ^ 0x10) & 0x10)); return;
            default: A = shift(y, A); F &= 0x10; return; }
        }
    }
    void high(int y, int z) {
        switch (z) {
        case 0:
            if (y < 4) { tick(); if (cond(y)) { pc = pop(); tick(); } } else if (y == 4) { const u8 k = imm(); write(u16(0xff00 | k), A); } else if (y == 6) { const u8 k = imm(); A = read(u16(0xff00 | k)); }
            else { const u8 d = imm(); F = u8(((sp & 15) + (d & 15) > 15) << 5 | ((sp & 255) + d > 255) << 4); const u16 r = u16(sp + int8_t(d)); tick(); if (y == 5) { tick(); sp = r; } else hl(r); } return;
        case 1: if (!(y & 1)) { const u16 v = pop(); if (y == 6) { A = u8(v >> 8); F = v & 0xf0; } else rp(y >> 1, v); } else if (y == 1) { pc = pop(); tick(); } else if (y == 3) { pc = pop(); tick(); ime = true; } else if (y == 5) pc = hl(); else { tick(); sp = hl(); } return;
        case 2: if (y < 4) { const u16 a = imm16(); if (cond(y)) { tick(); pc = a; } } else if (y == 4) write(u16(0xff00 | C), A); else if (y == 5) { const u16 a = imm16(); write(a, A); } else if (y == 6) A = read(u16(0xff00 | C)); else { const u16 a = imm16(); A = read(a); } return;
        case 3:
            if (y == 0) { const u16 a = imm16(); tick(); pc = a; } else if (y == 6) ime = imeNext = false; else if (y == 7) { if (!ime) imeNext = true; } else if (y != 1) locked = true;
            else { const u8 q = imm(); const int b = q >> 3 & 7, i = q & 7; const u8 v = get(i); switch (q >> 6) { case 0: set(i, shift(b, v)); break; case 1: F = u8((F & 0x10) | 0x20 | !(v >> b & 1) << 7); break; case 2: set(i, u8(v & ~(1 << b))); break; default: set(i, u8(v | 1 << b)); } } return;
        case 4: if (y < 4) { const u16 a = imm16(); if (cond(y)) { push(pc); pc = a; } } else locked = true; return;
        case 5: if (!(y & 1)) push(y == 6 ? u16(A << 8 | F) : rp(y >> 1)); else if (y == 1) { const u16 a = imm16(); push(pc); pc = a; } else locked = true; return;
        case 6: alu(y, imm()); return; default: push(pc); pc = u16(y * 8);
        }
    }
};
}
