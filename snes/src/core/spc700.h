// Sony SPC700, one bus cycle at a time. Bus: uint8_t read(uint16_t); void write(uint16_t, uint8_t); void idle();
#pragma once
#include <cstdint>

namespace snes {
template <class Bus> struct Spc700 {
    using u8 = uint8_t; using u16 = uint16_t;
    enum : u8 { C = 1, Z = 2, I = 4, H = 8, B = 16, P = 32, V = 64, N = 128 };
    u8 a = 0, x = 0, y = 0, sp = 0xef, psw = 2; u16 pc = 0xffc0; bool stopped = false;
    Bus& bus;
    explicit Spc700(Bus& b) : bus(b) {}
    template <class S> void state(S& q) { q.raw(&a, size_t(reinterpret_cast<u8*>(&stopped) + 1 - reinterpret_cast<u8*>(&a))); }
    void step();

private:
#define SI inline __attribute__((always_inline))
    SI u8 rd(u16 q) { return bus.read(q); }
    SI void wr(u16 q, u8 v) { bus.write(q, v); }
    SI void io() { bus.idle(); }
    SI void peek() { bus.read(pc); }            // reads the next byte and drops it
    SI u8 fetch() { return rd(pc++); }
    SI u16 fetch16() { u16 l = fetch(); return u16(l | fetch() << 8); }
    SI u16 dp(u8 o) const { return u16((psw & P) << 3 | o); }
    SI u8 rdp(u8 o) { return rd(dp(o)); }
    SI void wdp(u8 o, u8 v) { wr(dp(o), v); }
    SI void push(u8 v) { wr(u16(0x100 | sp--), v); }
    SI u8 pull() { return rd(u16(0x100 | ++sp)); }
    SI void flag(u8 f, bool on) { psw = on ? psw | f : psw & ~f; }
    SI u8 nz(u8 v) { psw = u8((psw & ~(N | Z)) | (v & N) | (v ? 0 : Z)); return v; }
    SI u8 adc(u8 l, u8 r) { const int t = l + r + (psw & C); flag(C, t > 255); flag(H, (l ^ r ^ t) & 16); flag(V, ~(l ^ r) & (l ^ t) & 128); return nz(u8(t)); }
    SI u8 cmp(u8 l, u8 r) { flag(C, l >= r); nz(u8(l - r)); return l; }
    template <int O> SI u8 op2(u8 l, u8 r) {
        if constexpr (O == 0) return nz(l | r); else if constexpr (O == 1) return nz(l & r); else if constexpr (O == 2) return nz(l ^ r);
        else if constexpr (O == 3) return cmp(l, r); else if constexpr (O == 4) return adc(l, r); else if constexpr (O == 5) return adc(l, u8(~r)); else return nz(r);
    }
    template <int O> SI u8 op1(u8 v) {
        if constexpr (O == 0) { flag(C, v & 128); return nz(u8(v << 1)); }
        else if constexpr (O == 1) { const u8 c = psw & C; flag(C, v & 128); return nz(u8(v << 1 | c)); }
        else if constexpr (O == 2) { flag(C, v & 1); return nz(v >> 1); }
        else if constexpr (O == 3) { const u8 c = psw & C; flag(C, v & 1); return nz(u8(v >> 1 | c << 7)); }
        else if constexpr (O == 4) return nz(u8(v - 1)); else return nz(u8(v + 1));
    }
    SI u16 eIndX() { u8 o = fetch(); io(); o = u8(o + x); const u16 l = rdp(o); return u16(l | rdp(u8(o + 1)) << 8); }
    SI u16 ptrY() { u8 o = fetch(); const u16 l = rdp(o); return u16(l | rdp(u8(o + 1)) << 8); }
    template <int O> SI void group(u8 op) {
        switch (op & 0x1f) {
        case 0x04: a = op2<O>(a, rdp(fetch())); break;
        case 0x05: a = op2<O>(a, rd(fetch16())); break;
        case 0x06: peek(); a = op2<O>(a, rdp(x)); break;
        case 0x07: a = op2<O>(a, rd(eIndX())); break;
        case 0x08: a = op2<O>(a, fetch()); break;
        case 0x14: { const u8 o = fetch(); io(); a = op2<O>(a, rdp(u8(o + x))); break; }
        case 0x15: { const u16 q = fetch16(); io(); a = op2<O>(a, rd(u16(q + x))); break; }
        case 0x16: { const u16 q = fetch16(); io(); a = op2<O>(a, rd(u16(q + y))); break; }
        case 0x17: { const u8 o = fetch(); io(); const u16 l = rdp(o), q = u16(l | rdp(u8(o + 1)) << 8); a = op2<O>(a, rd(u16(q + y))); break; }   // loads idle before the pointer, stores after
        case 0x09: { const u8 r = rdp(fetch()), d = fetch(), v = op2<O>(rdp(d), r); if (O == 3) io(); else wdp(d, v); break; }
        case 0x18: { const u8 r = fetch(), d = fetch(), v = op2<O>(rdp(d), r); if (O == 3) io(); else wdp(d, v); break; }
        case 0x19: { peek(); const u8 r = rdp(y), v = op2<O>(rdp(x), r); if (O == 3) io(); else wdp(x, v); break; }
        }
    }
    template <int O> SI void shift(u8 op) {
        switch (op & 0x1f) {
        case 0x0b: { const u8 d = fetch(); const u8 v = rdp(d); wdp(d, op1<O>(v)); break; }
        case 0x0c: { const u16 q = fetch16(); const u8 v = rd(q); wr(q, op1<O>(v)); break; }
        case 0x1b: { u8 d = fetch(); io(); d = u8(d + x); const u8 v = rdp(d); wdp(d, op1<O>(v)); break; }
        case 0x1c: peek(); a = op1<O>(a); break;
        }
    }
    SI void branch(bool t) { const int8_t o = int8_t(fetch()); if (!t) return; io(); io(); pc = u16(pc + o); }
    SI void call(u16 t) { push(u8(pc >> 8)); push(u8(pc)); pc = t; }
    SI u16 rdw(u8 d, bool gap) { const u16 l = rdp(d); if (gap) io(); return u16(l | rdp(u8(d + 1)) << 8); }
    SI u16 ya() const { return u16(y << 8 | a); }
    SI void setYa(u16 v) { a = u8(v); y = u8(v >> 8); flag(Z, !v); flag(N, v >> 15); }
};

template <class Bus> void Spc700<Bus>::step() {
    if (stopped) { peek(); io(); return; }
    const u8 op = fetch();
    switch (op) {
#define G(b, O) case b + 4: case b + 5: case b + 6: case b + 7: case b + 8: case b + 9: case b + 0x14: case b + 0x15: case b + 0x16: case b + 0x17: case b + 0x18: case b + 0x19: group<O>(op); break;
    G(0x00, 0) G(0x20, 1) G(0x40, 2) G(0x60, 3) G(0x80, 4) G(0xa0, 5)
#undef G
#define S(b, O) case b + 0x0b: case b + 0x0c: case b + 0x1b: case b + 0x1c: shift<O>(op); break;
    S(0x00, 0) S(0x20, 1) S(0x40, 2) S(0x60, 3) S(0x80, 4) S(0xa0, 5)
#undef S
    // MOV, to registers
    case 0xe4: case 0xe5: case 0xe6: case 0xe7: case 0xe8: case 0xf4: case 0xf5: case 0xf6: case 0xf7: group<6>(op); break;
    case 0xbf: peek(); a = nz(rdp(x++)); io(); break;
    case 0xcd: x = nz(fetch()); break; case 0xf8: x = nz(rdp(fetch())); break; case 0xe9: x = nz(rd(fetch16())); break;
    case 0xf9: { const u8 o = fetch(); io(); x = nz(rdp(u8(o + y))); break; }
    case 0x8d: y = nz(fetch()); break; case 0xeb: y = nz(rdp(fetch())); break; case 0xec: y = nz(rd(fetch16())); break;
    case 0xfb: { const u8 o = fetch(); io(); y = nz(rdp(u8(o + x))); break; }
    case 0x7d: peek(); a = nz(x); break; case 0xdd: peek(); a = nz(y); break; case 0x5d: peek(); x = nz(a); break; case 0xfd: peek(); y = nz(a); break;
    case 0x9d: peek(); x = nz(sp); break; case 0xbd: peek(); sp = x; break;
    // MOV, to memory (the target is read first)
    case 0xc4: { const u8 d = fetch(); rdp(d); wdp(d, a); break; } case 0xd8: { const u8 d = fetch(); rdp(d); wdp(d, x); break; } case 0xcb: { const u8 d = fetch(); rdp(d); wdp(d, y); break; }
    case 0xc5: { const u16 q = fetch16(); rd(q); wr(q, a); break; } case 0xc9: { const u16 q = fetch16(); rd(q); wr(q, x); break; } case 0xcc: { const u16 q = fetch16(); rd(q); wr(q, y); break; }
    case 0xc6: peek(); rdp(x); wdp(x, a); break; case 0xaf: peek(); io(); wdp(x++, a); break;
    case 0xc7: { const u16 q = eIndX(); rd(q); wr(q, a); break; }
    case 0xd4: { u8 d = fetch(); io(); d = u8(d + x); rdp(d); wdp(d, a); break; } case 0xdb: { u8 d = fetch(); io(); d = u8(d + x); rdp(d); wdp(d, y); break; }
    case 0xd9: { u8 d = fetch(); io(); d = u8(d + y); rdp(d); wdp(d, x); break; }
    case 0xd5: { const u16 q = u16(fetch16() + x); io(); rd(q); wr(q, a); break; } case 0xd6: { const u16 q = u16(fetch16() + y); io(); rd(q); wr(q, a); break; }
    case 0xd7: { const u16 q = u16(ptrY() + y); io(); rd(q); wr(q, a); break; }
    case 0xfa: { const u8 v = rdp(fetch()); wdp(fetch(), v); break; }
    case 0x8f: { const u8 v = fetch(), d = fetch(); rdp(d); wdp(d, v); break; }
    // compares and steps of X and Y
    case 0xc8: cmp(x, fetch()); break; case 0x3e: cmp(x, rdp(fetch())); break; case 0x1e: cmp(x, rd(fetch16())); break;
    case 0xad: cmp(y, fetch()); break; case 0x7e: cmp(y, rdp(fetch())); break; case 0x5e: cmp(y, rd(fetch16())); break;
    case 0x1d: peek(); x = nz(u8(x - 1)); break; case 0x3d: peek(); x = nz(u8(x + 1)); break; case 0xdc: peek(); y = nz(u8(y - 1)); break; case 0xfc: peek(); y = nz(u8(y + 1)); break;
    // 16 bit
    case 0xba: { const u8 d = fetch(); setYa(rdw(d, true)); break; }
    case 0xda: { const u8 d = fetch(); rdp(d); wdp(d, a); wdp(u8(d + 1), y); break; }
    case 0x3a: case 0x1a: { const u8 d = fetch(); u16 v = rdp(d); v = u16(op == 0x3a ? v + 1 : v - 1); wdp(d, u8(v)); v = u16(v + (rdp(u8(d + 1)) << 8)); wdp(u8(d + 1), u8(v >> 8)); flag(Z, !v); flag(N, v >> 15); break; }
    case 0x5a: { const u8 d = fetch(); const u16 w = rdw(d, false); flag(C, ya() >= w); const u16 v = u16(ya() - w); flag(Z, !v); flag(N, v >> 15); break; }
    case 0x7a: { const u8 d = fetch(); const u16 w = rdw(d, true); psw &= ~C; const u8 l = adc(a, u8(w)); const u8 h = adc(y, u8(w >> 8)); setYa(u16(h << 8 | l)); break; }
    case 0x9a: { const u8 d = fetch(); const u16 w = u16(~rdw(d, true)); psw |= C; const u8 l = adc(a, u8(w)); const u8 h = adc(y, u8(w >> 8)); setYa(u16(h << 8 | l)); break; }
    case 0xcf: { peek(); for (int i = 0; i < 7; i++) io(); const u16 v = u16(y * a); a = u8(v); y = nz(u8(v >> 8)); break; }
    case 0x9e: { peek(); for (int i = 0; i < 10; i++) io(); const int v = ya(); flag(H, (y & 15) >= (x & 15)); flag(V, y >= x);
        if (y < x * 2) { a = u8(v / (x ? x : 1)); y = u8(v % (x ? x : 1)); } else { a = u8(255 - (v - x * 512) / (256 - x)); y = u8(x + (v - x * 512) % (256 - x)); } nz(a); break; }
    case 0xdf: peek(); io(); if ((psw & C) || a > 0x99) { a = u8(a + 0x60); psw |= C; } if ((psw & H) || (a & 15) > 9) a = u8(a + 6); nz(a); break;
    case 0xbe: peek(); io(); if (!(psw & C) || a > 0x99) { a = u8(a - 0x60); psw &= ~C; } if (!(psw & H) || (a & 15) > 9) a = u8(a - 6); nz(a); break;
    case 0x9f: peek(); io(); io(); io(); a = nz(u8(a >> 4 | a << 4)); break;
    // flow
    case 0x2f: branch(true); break; case 0xf0: branch(psw & Z); break; case 0xd0: branch(!(psw & Z)); break; case 0xb0: branch(psw & C); break; case 0x90: branch(!(psw & C)); break;
    case 0x70: branch(psw & V); break; case 0x50: branch(!(psw & V)); break; case 0x30: branch(psw & N); break; case 0x10: branch(!(psw & N)); break;
    case 0x2e: { const u8 v = rdp(fetch()); io(); branch(a != v); break; }
    case 0xde: { u8 d = fetch(); io(); const u8 v = rdp(u8(d + x)); io(); branch(a != v); break; }
    case 0x6e: { const u8 d = fetch(); const u8 v = u8(rdp(d) - 1); wdp(d, v); branch(v); break; }
    case 0xfe: peek(); io(); branch(--y); break;
    case 0x5f: pc = fetch16(); break;
    case 0x1f: { const u16 q = u16(fetch16() + x); io(); const u16 l = rd(q); pc = u16(l | rd(u16(q + 1)) << 8); break; }
    case 0x3f: { const u16 t = fetch16(); io(); push(u8(pc >> 8)); push(u8(pc)); io(); io(); pc = t; break; }
    case 0x4f: { const u8 o = fetch(); io(); push(u8(pc >> 8)); push(u8(pc)); io(); pc = u16(0xff00 | o); break; }
    case 0x0f: { peek(); push(u8(pc >> 8)); push(u8(pc)); push(psw); io(); const u16 l = rd(0xffde); pc = u16(l | rd(0xffdf) << 8); psw = u8((psw | B) & ~I); break; }
    case 0x6f: { peek(); io(); const u16 l = pull(); pc = u16(l | pull() << 8); break; }
    case 0x7f: { peek(); io(); psw = pull(); const u16 l = pull(); pc = u16(l | pull() << 8); break; }
    // stack
    case 0x0d: peek(); push(psw); io(); break; case 0x2d: peek(); push(a); io(); break; case 0x4d: peek(); push(x); io(); break; case 0x6d: peek(); push(y); io(); break;
    case 0x8e: peek(); io(); psw = pull(); break; case 0xae: peek(); io(); a = pull(); break; case 0xce: peek(); io(); x = pull(); break; case 0xee: peek(); io(); y = pull(); break;
    // single bits
    case 0x0e: case 0x4e: { const u16 q = fetch16(); const u8 v = rd(q); nz(u8(a - v)); rd(q); wr(q, op == 0x0e ? v | a : v & ~a); break; }
    case 0x0a: case 0x2a: case 0x4a: case 0x6a: case 0x8a: case 0xaa: case 0xca: case 0xea: {
        const u16 q = fetch16(), ad = q & 0x1fff; const int b = q >> 13; u8 v = rd(ad); const bool t = v >> b & 1;
        switch (op >> 5) {
        case 0: io(); flag(C, (psw & C) | t); break; case 1: io(); flag(C, (psw & C) | !t); break; case 2: flag(C, (psw & C) && t); break; case 3: flag(C, (psw & C) && !t); break;
        case 4: io(); flag(C, (psw & C) != t); break; case 5: flag(C, t); break; case 6: io(); wr(ad, u8((v & ~(1 << b)) | (psw & C) << b)); break; default: wr(ad, u8(v ^ 1 << b)); } break; }
    // flags
    case 0x60: peek(); psw &= ~C; break; case 0x80: peek(); psw |= C; break; case 0xed: peek(); io(); psw ^= C; break; case 0xe0: peek(); psw &= ~(V | H); break;
    case 0x20: peek(); psw &= ~P; break; case 0x40: peek(); psw |= P; break; case 0xa0: peek(); io(); psw |= I; break; case 0xc0: peek(); io(); psw &= ~I; break;
    case 0x00: peek(); break; case 0xef: case 0xff: peek(); io(); stopped = true; break;
    default: {
        const int b = op >> 5;
        if ((op & 15) == 1) { peek(); io(); push(u8(pc >> 8)); push(u8(pc)); io(); const u16 q = u16(0xffde - (op >> 4) * 2), l = rd(q); pc = u16(l | rd(u16(q + 1)) << 8); }   // TCALL
        else if ((op & 15) == 2) { const u8 d = fetch(); const u8 v = rdp(d); wdp(d, op & 16 ? u8(v & ~(1 << b)) : u8(v | 1 << b)); }                                              // SET1/CLR1
        else { const u8 v = rdp(fetch()); io(); branch((v >> b & 1) != (op >> 4 & 1)); }                                                                                          // BBS/BBC
    } }
}
#undef SI
}
