// WDC 65C816, one bus cycle at a time.
//
// Bus must provide:  uint8_t read(uint32_t addr24);  void write(uint32_t addr24, uint8_t);  void idle();
// Each call is one CPU cycle, in the order the chip makes them. Interrupt lines are
// sampled before the last cycle of an instruction: the bus keeps that history and the
// caller combines it with pollI, the I flag as it was at that moment.
#pragma once
#include <cstdint>

namespace snes {
template <class Bus> struct W65816 {
    enum : uint8_t { C = 1, Z = 2, I = 4, D = 8, X = 16, M = 32, V = 64, N = 128 };
    using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t;
    u16 a = 0, x = 0, y = 0, s = 0x1ff, d = 0, pc = 0; u8 db = 0, pb = 0, p = 0x34; bool e = true;
    bool waiting = false, stopped = false; u8 pollI = I;
    Bus& bus;
    explicit W65816(Bus& b) : bus(b) {}
    template <class S> void state(S& q) { q.raw(&a, size_t(reinterpret_cast<u8*>(&pollI) + 1 - reinterpret_cast<u8*>(&a))); }

    void reset() {
        bus.idle(); bus.idle(); bus.read(s); s = 0x100 | u8(s - 1); bus.read(s); s = 0x100 | u8(s - 1); bus.read(s); s = 0x100 | u8(s - 1);
        e = true; p = (p | 0x34) & ~D; d = 0; db = pb = 0; x &= 0xff; y &= 0xff; waiting = stopped = false; vector(0xfffc); pollI = I;
    }
    // Hardware interrupt entry (the two cycles before it read the next opcode).
    void interrupt(u16 nativeVec, u16 emuVec) {
        waiting = false; rd(pb << 16 | pc); bus.idle(); enter(e ? emuVec : nativeVec, e ? p & ~X : p); pollI = I;
    }
    void step() {
        const u8 op = fetch();
        pollI = 0xff;
        switch (p >> 4 & 3) { case 0: exec<0, 0>(op); break; case 1: exec<0, 1>(op); break; case 2: exec<1, 0>(op); break; default: exec<1, 1>(op); }
        if (pollI == 0xff) pollI = p & I;
    }

private:
#define SI inline __attribute__((always_inline))
    SI u8 rd(u32 ad) { return bus.read(ad & 0xffffff); }
    SI void wr(u32 ad, u8 v) { bus.write(ad & 0xffffff, v); }
    SI void io() { bus.idle(); }
    // last cycle of a one-byte instruction: a program read instead when an interrupt is waiting
    SI void ioL() { if constexpr (requires(Bus& b) { b.idleLast(0u); }) bus.idleLast(u32(pb) << 16 | pc); else bus.idle(); }
    SI u8 fetch() { return rd(pb << 16 | pc++); }
    SI u16 fetch16() { u16 l = fetch(); return u16(l | fetch() << 8); }
    // stack: classic instructions stay in page 1 in emulation mode, new ones do not
    SI void push(u8 v) { wr(s, v); s = e ? u16(0x100 | u8(s - 1)) : u16(s - 1); }
    SI u8 pull() { s = e ? u16(0x100 | u8(s + 1)) : u16(s + 1); return rd(s); }
    SI void pushN(u8 v) { wr(s--, v); }
    SI u8 pullN() { return rd(++s); }
    SI void fixS() { if (e) s = u16(0x100 | u8(s)); }
    void vector(u16 v) { u16 l = rd(v); pc = u16(l | rd(v + 1u) << 8); pb = 0; }
    void enter(u16 v, u8 flags) { if (!e) push(pb); push(u8(pc >> 8)); push(u8(pc)); push(flags); p = (p | I) & ~D; vector(v); }
    void widths() { if (e) p |= M | X; if (p & X) { x &= 0xff; y &= 0xff; } }
    template <bool W8> SI void nz(u16 v) { p = u8((p & ~(N | Z)) | (W8 ? (v & 0x80) | (u8(v) ? 0 : Z) : (v >> 8 & 0x80) | (v ? 0 : Z))); }
    SI void flag(u8 f, bool on) { p = on ? p | f : p & ~f; }

    // --- effective addresses. Bank 0 ones wrap at 64K (tag = true). ---
    struct Ea { u32 ad; bool wrap; };
    SI static u32 nxt(Ea q) { return q.wrap ? (q.ad & 0xff0000) | u16(q.ad + 1) : q.ad + 1; }
    SI u16 dpByte(u16 o) const { return e && !(d & 0xff) ? u16(d | u8(o)) : u16(d + o); }
    SI u8 dl() { u8 o = fetch(); if (d & 0xff) io(); return o; }
    SI Ea eDp() { return {u16(d + dl()), true}; }
    SI Ea eDpI(u16 i) { u8 o = dl(); io(); return {dpByte(u16(o + i)), true}; }
    SI Ea eAbs() { u32 o = fetch16(); return {(u32(db) << 16) + o, false}; }
    template <bool X8, bool Wr> SI Ea eAbsI(u16 i) { u32 o = fetch16(), r = o + i; if (Wr || !X8 || (o ^ r) >> 8) io(); return {(u32(db) << 16) + r, false}; }
    SI Ea eLong() { u32 o = fetch16(); return {o | u32(fetch()) << 16, false}; }
    SI Ea eLongX() { Ea q = eLong(); q.ad += x; return q; }
    SI u16 ptr(u8 o) { u16 l = rd(dpByte(o)); return u16(l | rd(dpByte(u16(o + 1))) << 8); }
    SI Ea eInd() { return {(u32(db) << 16) + ptr(dl()), false}; }
    SI Ea eIndX() {
        u8 o = dl(); io(); const u16 q = dpByte(u16(o + x)); u32 l = rd(q);
        // In emulation mode the pointer's high byte never leaves the page, even for DL != 0: a chip bug that
        // bsnes and gilyon/snes-tests both describe. SingleStepTests (made by an emulator) carries instead.
        const u16 h = e ? u16((q & 0xff00) | u8(q + 1)) : u16(q + 1);
        return {(u32(db) << 16) + (l | u32(rd(h)) << 8), false};
    }
    template <bool X8, bool Wr> SI Ea eIndY() { u32 o = ptr(dl()), r = o + y; if (Wr || !X8 || (o ^ r) >> 8) io(); return {(u32(db) << 16) + r, false}; }
    SI Ea eIndL() { u8 o = dl(); u16 q = u16(d + o); u32 l = rd(q); l |= u32(rd(u16(q + 1))) << 8; return {l | u32(rd(u16(q + 2))) << 16, false}; }
    SI Ea eIndLY() { Ea q = eIndL(); q.ad += y; return q; }
    SI Ea eSr() { u8 o = fetch(); io(); return {u16(s + o), true}; }
    SI Ea eSrY() { Ea q = eSr(); u32 l = rd(q.ad); l |= u32(rd(u16(q.ad + 1))) << 8; io(); return {(u32(db) << 16) + l + y, false}; }

    template <bool W8> SI u16 load(Ea q) { u16 l = rd(q.ad); return W8 ? l : u16(l | rd(nxt(q)) << 8); }
    template <bool W8> SI void store(Ea q, u16 v) { wr(q.ad, u8(v)); if (!W8) wr(nxt(q), u8(v >> 8)); }
    template <bool W8> SI u16 imm() { return W8 ? fetch() : fetch16(); }

    // --- operations ---
    template <bool W8> SI void setA(u16 v) { a = W8 ? u16((a & 0xff00) | u8(v)) : v; nz<W8>(v); }
    template <bool W8> SI void ora(u16 v) { setA<W8>(a | v); }
    template <bool W8> SI void and_(u16 v) { setA<W8>(a & v); }
    template <bool W8> SI void eor(u16 v) { setA<W8>(a ^ v); }
    template <bool W8> SI void lda(u16 v) { setA<W8>(v); }
    template <bool W8> SI void ldx(u16 v) { x = v; nz<W8>(v); }
    template <bool W8> SI void ldy(u16 v) { y = v; nz<W8>(v); }
    template <bool W8> SI void cmpr(u16 r, u16 v) { int q = int(W8 ? u8(r) : r) - int(v); flag(C, q >= 0); nz<W8>(u16(q)); }
    template <bool W8> SI void cmp(u16 v) { cmpr<W8>(a, v); }
    template <bool W8> SI void bit(u16 v) { const int k = W8 ? 0 : 8; p = u8((p & ~(N | V | Z)) | (v >> k & 0xc0) | ((W8 ? u8(a & v) : u16(a & v)) ? 0 : Z)); }
    template <bool W8> SI void addc(u16 v, bool sub) {
        const int top = W8 ? 0xff : 0xffff, sg = W8 ? 0x80 : 0x8000; const int l = a & top; v &= top; if (sub) v ^= top;
        int r;
        if (!(p & D)) { r = l + v + (p & C); flag(V, ~(l ^ v) & (l ^ r) & sg); }
        else {
            int c = p & C; r = 0;
            for (int sh = 0, n = W8 ? 8 : 16; sh < n; sh += 4) {
                int t = (l >> sh & 15) + (v >> sh & 15) + c; const bool last = sh == n - 4;
                if (last) { const int f = (t << sh) | r; flag(V, ~(l ^ v) & (l ^ f) & sg); }
                if (sub) { if (t <= 15) { t -= 6; c = 0; } else c = 1; r |= (t & 15) << sh; }
                else { if (t > 9) { t += 6; c = 1; } else c = 0; r |= (t & 15) << sh; }
            }
            if (c) r |= top + 1;
        }
        flag(C, r > top); setA<W8>(u16(r));
    }
    template <bool W8> SI void adc(u16 v) { addc<W8>(v, false); }
    template <bool W8> SI void sbc(u16 v) { addc<W8>(v, true); }
    enum Rmw { ASL, LSR, ROL, ROR, INC, DEC, TSB, TRB };
    template <bool W8, Rmw O> SI u16 alu(u16 v) {
        const u16 sg = W8 ? 0x80 : 0x8000, top = W8 ? 0xff : 0xffff; u16 r = v;
        if constexpr (O == ASL) { flag(C, v & sg); r = u16(v << 1); }
        if constexpr (O == LSR) { flag(C, v & 1); r = u16(v >> 1); }
        if constexpr (O == ROL) { r = u16(v << 1 | (p & C)); flag(C, v & sg); }
        if constexpr (O == ROR) { r = u16(v >> 1 | (p & C ? sg : 0)); flag(C, v & 1); }
        if constexpr (O == INC) r = u16(v + 1);
        if constexpr (O == DEC) r = u16(v - 1);
        if constexpr (O == TSB || O == TRB) { flag(Z, !(a & v & top)); return O == TSB ? u16(v | a) : u16(v & ~a); }
        r &= top; nz<W8>(r); return r;
    }
    template <bool W8, Rmw O> SI void rmw(Ea q) {
        const u16 v = load<W8>(q);
        io();   // emulation mode pulls the write line low here, but with no valid address: nothing on the bus
        const u16 r = alu<W8, O>(v);
        if (!W8) wr(nxt(q), u8(r >> 8));
        wr(q.ad, u8(r));
    }
    template <bool W8, Rmw O> SI void accu() { ioL(); const u16 r = alu<W8, O>(W8 ? u8(a) : a); a = W8 ? u16((a & 0xff00) | r) : r; }
    SI void branch(bool t) { const int8_t o = int8_t(fetch()); if (!t) return; const u16 q = u16(pc + o); if (e && (q ^ pc) >> 8) io(); io(); pc = q; }
    template <bool W8> SI void pushR(u16 v) { io(); if (!W8) push(u8(v >> 8)); push(u8(v)); }
    template <bool W8> SI u16 pullR() { io(); io(); u16 l = pull(); if (!W8) l |= u16(pull() << 8); nz<W8>(l); return l; }
    template <bool X8> SI void move(int k) {
        const u8 dst = fetch(), src = fetch(); db = dst; const u8 v = rd(u32(src) << 16 | x); wr(u32(dst) << 16 | y, v); io(); io();
        x = u16(x + k); y = u16(y + k); if (X8) { x &= 0xff; y &= 0xff; } if (a--) pc -= 3;
    }
    void software(u16 nat, u16 emu) { fetch(); enter(e ? emu : nat, p); }

    template <bool M8, bool X8> void exec(u8 op) {
#define ALU(base, f) \
        case base + 0x01: f<M8>(load<M8>(eIndX())); break; case base + 0x03: f<M8>(load<M8>(eSr())); break; \
        case base + 0x05: f<M8>(load<M8>(eDp())); break; case base + 0x07: f<M8>(load<M8>(eIndL())); break; \
        case base + 0x09: f<M8>(imm<M8>()); break; case base + 0x0d: f<M8>(load<M8>(eAbs())); break; \
        case base + 0x0f: f<M8>(load<M8>(eLong())); break; case base + 0x11: f<M8>(load<M8>(eIndY<X8, false>())); break; \
        case base + 0x12: f<M8>(load<M8>(eInd())); break; case base + 0x13: f<M8>(load<M8>(eSrY())); break; \
        case base + 0x15: f<M8>(load<M8>(eDpI(x))); break; case base + 0x17: f<M8>(load<M8>(eIndLY())); break; \
        case base + 0x19: f<M8>(load<M8>(eAbsI<X8, false>(y))); break; case base + 0x1d: f<M8>(load<M8>(eAbsI<X8, false>(x))); break; \
        case base + 0x1f: f<M8>(load<M8>(eLongX())); break;
#define RMW(base, o) \
        case base + 0x06: rmw<M8, o>(eDp()); break; case base + 0x0e: rmw<M8, o>(eAbs()); break; \
        case base + 0x16: rmw<M8, o>(eDpI(x)); break; case base + 0x1e: rmw<M8, o>(eAbsI<X8, true>(x)); break;
        switch (op) {
        ALU(0x00, ora) ALU(0x20, and_) ALU(0x40, eor) ALU(0x60, adc) ALU(0xa0, lda) ALU(0xc0, cmp) ALU(0xe0, sbc)
        RMW(0x00, ASL) RMW(0x20, ROL) RMW(0x40, LSR) RMW(0x60, ROR) RMW(0xc0, DEC) RMW(0xe0, INC)
        case 0x0a: accu<M8, ASL>(); break; case 0x2a: accu<M8, ROL>(); break; case 0x4a: accu<M8, LSR>(); break; case 0x6a: accu<M8, ROR>(); break;
        case 0x1a: accu<M8, INC>(); break; case 0x3a: accu<M8, DEC>(); break;
        case 0x04: rmw<M8, TSB>(eDp()); break; case 0x0c: rmw<M8, TSB>(eAbs()); break; case 0x14: rmw<M8, TRB>(eDp()); break; case 0x1c: rmw<M8, TRB>(eAbs()); break;
        // STA / STZ / STX / STY
        case 0x81: store<M8>(eIndX(), a); break; case 0x83: store<M8>(eSr(), a); break; case 0x85: store<M8>(eDp(), a); break; case 0x87: store<M8>(eIndL(), a); break;
        case 0x8d: store<M8>(eAbs(), a); break; case 0x8f: store<M8>(eLong(), a); break; case 0x91: store<M8>(eIndY<X8, true>(), a); break; case 0x92: store<M8>(eInd(), a); break;
        case 0x93: store<M8>(eSrY(), a); break; case 0x95: store<M8>(eDpI(x), a); break; case 0x97: store<M8>(eIndLY(), a); break;
        case 0x99: store<M8>(eAbsI<X8, true>(y), a); break; case 0x9d: store<M8>(eAbsI<X8, true>(x), a); break; case 0x9f: store<M8>(eLongX(), a); break;
        case 0x64: store<M8>(eDp(), 0); break; case 0x74: store<M8>(eDpI(x), 0); break; case 0x9c: store<M8>(eAbs(), 0); break; case 0x9e: store<M8>(eAbsI<X8, true>(x), 0); break;
        case 0x86: store<X8>(eDp(), x); break; case 0x8e: store<X8>(eAbs(), x); break; case 0x96: store<X8>(eDpI(y), x); break;
        case 0x84: store<X8>(eDp(), y); break; case 0x8c: store<X8>(eAbs(), y); break; case 0x94: store<X8>(eDpI(x), y); break;
        // LDX / LDY / CPX / CPY / BIT
        case 0xa2: ldx<X8>(imm<X8>()); break; case 0xa6: ldx<X8>(load<X8>(eDp())); break; case 0xae: ldx<X8>(load<X8>(eAbs())); break;
        case 0xb6: ldx<X8>(load<X8>(eDpI(y))); break; case 0xbe: ldx<X8>(load<X8>(eAbsI<X8, false>(y))); break;
        case 0xa0: ldy<X8>(imm<X8>()); break; case 0xa4: ldy<X8>(load<X8>(eDp())); break; case 0xac: ldy<X8>(load<X8>(eAbs())); break;
        case 0xb4: ldy<X8>(load<X8>(eDpI(x))); break; case 0xbc: ldy<X8>(load<X8>(eAbsI<X8, false>(x))); break;
        case 0xe0: cmpr<X8>(x, imm<X8>()); break; case 0xe4: cmpr<X8>(x, load<X8>(eDp())); break; case 0xec: cmpr<X8>(x, load<X8>(eAbs())); break;
        case 0xc0: cmpr<X8>(y, imm<X8>()); break; case 0xc4: cmpr<X8>(y, load<X8>(eDp())); break; case 0xcc: cmpr<X8>(y, load<X8>(eAbs())); break;
        case 0x24: bit<M8>(load<M8>(eDp())); break; case 0x2c: bit<M8>(load<M8>(eAbs())); break; case 0x34: bit<M8>(load<M8>(eDpI(x))); break;
        case 0x3c: bit<M8>(load<M8>(eAbsI<X8, false>(x))); break; case 0x89: { const u16 v = imm<M8>(); flag(Z, M8 ? !u8(a & v) : !(a & v)); break; }
        // registers
        case 0xe8: ioL(); ldx<X8>(X8 ? u8(x + 1) : u16(x + 1)); break; case 0xca: ioL(); ldx<X8>(X8 ? u8(x - 1) : u16(x - 1)); break;
        case 0xc8: ioL(); ldy<X8>(X8 ? u8(y + 1) : u16(y + 1)); break; case 0x88: ioL(); ldy<X8>(X8 ? u8(y - 1) : u16(y - 1)); break;
        case 0xaa: ioL(); ldx<X8>(X8 ? u8(a) : a); break; case 0xa8: ioL(); ldy<X8>(X8 ? u8(a) : a); break;
        case 0x8a: ioL(); setA<M8>(x); break; case 0x98: ioL(); setA<M8>(y); break; case 0x9b: ioL(); ldy<X8>(x); break; case 0xbb: ioL(); ldx<X8>(y); break;
        case 0xba: ioL(); ldx<X8>(X8 ? u8(s) : s); break; case 0x9a: ioL(); s = e ? u16(0x100 | u8(x)) : x; break;
        case 0x1b: ioL(); s = e ? u16(0x100 | u8(a)) : a; break; case 0x3b: ioL(); a = s; nz<false>(a); break;
        case 0x5b: ioL(); d = a; nz<false>(d); break; case 0x7b: ioL(); a = d; nz<false>(a); break;
        case 0xeb: io(); io(); a = u16(a >> 8 | a << 8); nz<true>(u8(a)); break;
        // flags
        case 0x18: ioL(); p &= ~C; break; case 0x38: ioL(); p |= C; break; case 0xb8: ioL(); p &= ~V; break; case 0xd8: ioL(); p &= ~D; break; case 0xf8: ioL(); p |= D; break;
        case 0x58: ioL(); pollI = p & I; p &= ~I; break; case 0x78: ioL(); pollI = p & I; p |= I; break;
        case 0xc2: { const u8 v = fetch(); io(); pollI = p & I; p &= ~v; widths(); break; }
        case 0xe2: { const u8 v = fetch(); io(); pollI = p & I; p |= v; widths(); break; }
        case 0xfb: { ioL(); const bool c = p & C; flag(C, e); e = c; if (e) { s = u16(0x100 | u8(s)); widths(); } break; }
        // branches and jumps
        case 0x10: branch(!(p & N)); break; case 0x30: branch(p & N); break; case 0x50: branch(!(p & V)); break; case 0x70: branch(p & V); break;
        case 0x90: branch(!(p & C)); break; case 0xb0: branch(p & C); break; case 0xd0: branch(!(p & Z)); break; case 0xf0: branch(p & Z); break; case 0x80: branch(true); break;
        case 0x82: { const u16 o = fetch16(); io(); pc = u16(pc + o); break; }
        case 0x4c: pc = fetch16(); break;
        case 0x5c: { const u16 o = fetch16(); pb = fetch(); pc = o; break; }
        case 0x6c: { const u16 o = fetch16(); const u16 l = rd(o); pc = u16(l | rd(u16(o + 1)) << 8); break; }
        case 0x7c: { const u16 o = u16(fetch16() + x); io(); const u16 l = rd(pb << 16 | o); pc = u16(l | rd(pb << 16 | u16(o + 1)) << 8); break; }
        case 0xdc: { const u16 o = fetch16(); u16 l = rd(o); l |= u16(rd(u16(o + 1)) << 8); pb = rd(u16(o + 2)); pc = l; break; }
        case 0x20: { const u16 o = fetch16(); io(); pc--; push(u8(pc >> 8)); push(u8(pc)); pc = o; break; }
        case 0x22: { const u16 o = fetch16(); pushN(pb); io(); const u8 b = fetch(); pc--; pushN(u8(pc >> 8)); pushN(u8(pc)); pc = o; pb = b; fixS(); break; }
        case 0xfc: { u16 o = fetch(); pushN(u8(pc >> 8)); pushN(u8(pc)); o |= u16(fetch() << 8); io(); o = u16(o + x); const u16 l = rd(pb << 16 | o); pc = u16(l | rd(pb << 16 | u16(o + 1)) << 8); fixS(); break; }
        case 0x60: { io(); io(); const u16 l = pull(); pc = u16(l | pull() << 8); io(); pc++; break; }
        case 0x6b: { io(); io(); u16 l = pullN(); l |= u16(pullN() << 8); pb = pullN(); pc = u16(l + 1); fixS(); break; }
        case 0x40: { io(); io(); p = pull(); widths(); const u16 l = pull(); pc = u16(l | pull() << 8); if (!e) pb = pull(); break; }
        case 0x00: software(0xffe6, 0xfffe); break; case 0x02: software(0xffe4, 0xfff4); break;
        // stack
        case 0x48: pushR<M8>(a); break; case 0xda: pushR<X8>(x); break; case 0x5a: pushR<X8>(y); break;
        case 0x68: { const u16 v = pullR<M8>(); a = M8 ? u16((a & 0xff00) | v) : v; break; } case 0xfa: x = pullR<X8>(); break; case 0x7a: y = pullR<X8>(); break;
        case 0x08: io(); push(p); break; case 0x28: io(); io(); pollI = p & I; p = pull(); widths(); break;
        case 0x8b: io(); push(db); break; case 0x4b: io(); push(pb); break; case 0xab: io(); io(); db = pullN(); nz<true>(db); fixS(); break;
        case 0x0b: io(); pushN(u8(d >> 8)); pushN(u8(d)); fixS(); break;
        case 0x2b: { io(); io(); const u16 l = pullN(); d = u16(l | pullN() << 8); nz<false>(d); fixS(); break; }
        case 0xf4: { const u16 v = fetch16(); pushN(u8(v >> 8)); pushN(u8(v)); fixS(); break; }
        case 0xd4: { const u16 q = u16(d + dl()); const u8 l = rd(q), h = rd(u16(q + 1)); pushN(h); pushN(l); fixS(); break; }
        case 0x62: { u16 v = fetch16(); io(); v = u16(v + pc); pushN(u8(v >> 8)); pushN(u8(v)); fixS(); break; }
        case 0x44: move<X8>(-1); break; case 0x54: move<X8>(1); break;
        case 0x42: fetch(); break;   // bsnes: operand fetch; SingleStepTests: internal cycle
         case 0xea: ioL(); break;
        case 0xcb: waiting = true; if constexpr (requires(Bus& b) { b.wait(); }) bus.wait(); else { io(); io(); } break; case 0xdb: io(); io(); stopped = true; break;
        default: break;
        }
#undef ALU
#undef RMW
    }
};
}
