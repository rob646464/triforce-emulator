// RP2A03G: 6502 core (no decimal mode), DMA unit, APU glue, controller pins.
//
// Bus model. Every CPU cycle is exactly one Nes::cpuRead/cpuWrite. Each cycle
// has two addresses:
//   * the 6502's own address output ("CPU address"), and
//   * the external address bus, which the DMA unit takes over on its get/put
//     cycles (OAM DMA source/$2004, DMC sample address).
// The 2A03 decodes its internal registers ($4000-$401F) from the CPU address
// (register space select) but takes the register index from the external
// address bus. This reproduces the "APU register activation" behaviour: a DMA
// read only hits $4015/$4016/$4017 (and mirrors by low 5 bits) while the
// halted 6502 is itself addressing $4000-$401F.
//
// Interrupts. At the end of every cycle the core samples the interrupt
// inputs: the NMI edge detector and the IRQ level (masked by I). The 6502
// decides to take an interrupt from the poll made at the end of the
// penultimate cycle of an instruction (see pollPrev_), with the documented
// exceptions (branches, interrupt hijacking) verified against the netlist.
//
// DMA. The DMA unit halts the 6502 only on read cycles: the first read cycle
// after a request becomes the halt cycle (the 6502 repeats that read until
// released). Then get/put cycles alternate with the APU clock. See runDma().
#include "cpu2a03.h"

#include "apu.h"
#include "nes.h"

namespace fast {

namespace {
enum : uint8_t { FC = 0x01, FZ = 0x02, FI = 0x04, FD = 0x08, FB = 0x10, FU = 0x20, FV = 0x40, FN = 0x80 };
// ANE/LXA "magic" constant (A | magic). Measured on the netlist: see
// tests/probe_unstable.cpp.
constexpr uint8_t kAneMagic = 0xFF;
constexpr uint8_t kLxaMagic = 0xFF;
} // namespace

struct Cpu2A03::Impl {
    explicit Impl(Nes& n) : nes(n) {}
    Nes& nes;
    Apu apu;

    // ---- registers
    uint16_t PC = 0;
    uint8_t A = 0, X = 0, Y = 0, S = 0, P = FI;

    // ---- interrupts
    bool nmiLine = false;        // /NMI low (as last sampled)
    bool nmiLock = false;        // NMI acknowledged, waiting for /NMI to go high
    bool nmiPending = false;     // edge detected, not yet serviced
    bool pollCur = false, pollPrev = false;  // interrupt poll results at the end of the last / previous cycle
    bool intPending = false;     // take an interrupt instead of the next opcode
    bool jammed = false;
    bool pal = false;            // 2A07

    // ---- DMA
    bool oamReq = false;
    uint8_t oamPage = 0;

    bool apuIrqSeen = false;

    // ---- controller port
    uint8_t outLatch = 0;        // $4016 bits 0-2 as written
    uint8_t outPins = 0;         // OUT0-2 pins (updated on the APU phase)

    // ------------------------------------------------------------ bus cycles
    static bool regSpace(uint16_t a) { return (a & 0xFFE0) == 0x4000; }

    void endCyclePoll() {
        // NMI detector (netlist-derived, tests/probe_nmi_table.cpp): a low
        // /NMI sets the pending latch unless locked out; the lockout is set
        // when an NMI is acknowledged and released when /NMI is seen high.
        if (!nmiLine) nmiLock = false;
        else if (!nmiLock) nmiPending = true;
        pollPrev = pollCur;
        pollCur = nmiPending || (nes.irqLine() && !(P & FI));
    }

    // One read cycle with separate CPU / external address.
    // Every cycle's value also lands on the 2A03 internal data bus (`ibus`),
    // DMA cycles included (netlist). For a read of an internal register
    // ($4015, also when a DMA get conflicts with it) that is the register
    // value, not the external bus: AccuracyCoin "Internal Data Bus" 2.
    uint8_t busRead(uint16_t cpuAddr, uint16_t extAddr) {
        const bool rs = regSpace(cpuAddr);
        const uint8_t reg = extAddr & 0x1F;
        nes.setJoyPins(rs && reg == 0x16, rs && reg == 0x17, outPins);
        nes.setRegSpace(rs);
        uint8_t v = nes.cpuRead(extAddr);
        ibus = v;
        endCyclePoll();
        return v;
    }
    void busWrite(uint16_t addr, uint8_t v) {
        nes.setJoyPins(false, false, outPins);
        nes.setRegSpace(regSpace(addr));
        nes.cpuWrite(addr, v);
        ibus = v;
        endCyclePoll();
    }
    uint8_t ibus = 0;   // 2A03 internal data bus (source of $4015 bit 5)

    uint8_t read(uint16_t addr) {
        if (oamReq || apu.dmcDmaReq()) runDma(addr);
        return busRead(addr, addr);
    }
    void write(uint16_t addr, uint8_t v) { busWrite(addr, v); }

    // ------------------------------------------------------------ DMA unit
    void runDma(uint16_t cpuAddr) {
        // DMC DMA needs a halt cycle and one more cycle before its get.
        int dmcStage = 0;   // 0 = not halted yet, 1 = halt done, 2 = dummy done
        bool oamActive = false, oamHave = false;
        int oamCount = 0;
        uint8_t oamLatch = 0;
        // Halt cycle.
        if (apu.dmcDmaReq()) dmcStage = 1;
        if (oamReq) { oamReq = false; oamActive = true; oamCount = 0; }
        busRead(cpuAddr, cpuAddr);
        for (;;) {
            // A DMC DMA cancelled by a $4015 disable before its halt cycle
            // never starts; cancelled during the halt cycle it ends there (a
            // 1-cycle DMA); once past the halt it runs to completion
            // (AccuracyCoin "Explicit DMA Abort" answer key).
            const bool dmcReq = apu.dmcDmaReq() || dmcStage >= 2;
            if (!dmcReq) dmcStage = 0;
            if (!dmcReq && !oamActive) break;
            const bool get = apu.getCycle();
            int nextStage = dmcReq ? (dmcStage < 2 ? dmcStage + 1 : 2) : 0;
            if (get && dmcReq && dmcStage == 2) {
                uint16_t a = apu.dmcAddress();
                uint8_t v = dmaRead(cpuAddr, a);
                apu.dmcDmaDone(v);
                nextStage = 0;
            } else if (get && oamActive && !oamHave) {
                oamLatch = dmaRead(cpuAddr, uint16_t(oamPage << 8 | (oamCount & 0xFF)));
                oamHave = true;
            } else if (!get && oamActive && oamHave) {
                busWrite(0x2004, oamLatch);
                oamHave = false;
                if (++oamCount == 256) oamActive = false;
            } else {
                // dummy / alignment: repeat the halted read. The 2A07 does not
                // (nesdev "PAL": the DMC DMA's extra register reads are fixed).
                if (pal && cpuAddr >= 0x2000 && cpuAddr < 0x4020) busRead(0, 0x4018);
                else busRead(cpuAddr, cpuAddr);
            }
            dmcStage = nextStage;
        }
    }
    uint8_t dmaRead(uint16_t cpuAddr, uint16_t addr) {
        // The DMA units latch the INTERNAL data bus: normally the external
        // value, but an internal register read caused by the CPU address
        // being in $4000-$401F (e.g. $4015) supplies the register value,
        // which the following OAM put then drives outside (AccuracyCoin
        // "APU Register Activation" 5/6 tables).
        return busRead(cpuAddr, addr);
    }

    // ------------------------------------------------------------ helpers
    void setNZ(uint8_t v) { P = uint8_t((P & ~(FN | FZ)) | (v & FN) | (v ? 0 : FZ)); }
    void setC(bool c) { P = uint8_t((P & ~FC) | (c ? FC : 0)); }
    void setV(bool v) { P = uint8_t((P & ~FV) | (v ? FV : 0)); }
    uint8_t fetch() { return read(PC++); }
    void push(uint8_t v) { write(uint16_t(0x100 | S), v); S--; }
    uint8_t pull() { S++; return read(uint16_t(0x100 | S)); }

    // ---- ALU
    void adc(uint8_t v) {
        unsigned r = A + v + (P & FC);
        setV(~(A ^ v) & (A ^ r) & 0x80);
        setC(r > 0xFF);
        A = uint8_t(r);
        setNZ(A);
    }
    void sbc(uint8_t v) { adc(uint8_t(~v)); }
    void cmp(uint8_t r, uint8_t v) { setC(r >= v); setNZ(uint8_t(r - v)); }
    uint8_t asl(uint8_t v) { setC(v & 0x80); v <<= 1; setNZ(v); return v; }
    uint8_t lsr(uint8_t v) { setC(v & 1); v >>= 1; setNZ(v); return v; }
    uint8_t rol(uint8_t v) { bool c = P & FC; setC(v & 0x80); v = uint8_t(v << 1 | c); setNZ(v); return v; }
    uint8_t ror(uint8_t v) { bool c = P & FC; setC(v & 1); v = uint8_t(v >> 1 | (c << 7)); setNZ(v); return v; }
    void bit(uint8_t v) { P = uint8_t((P & ~(FN | FV | FZ)) | (v & (FN | FV)) | ((A & v) ? 0 : FZ)); }

    // ---- addressing modes (return effective address; perform all cycles
    // up to, not including, the final data access)
    uint16_t amZp() { return fetch(); }
    uint16_t amZpI(uint8_t i) { uint8_t b = fetch(); read(b); return uint8_t(b + i); }
    uint16_t amAbs() { uint8_t lo = fetch(); uint8_t hi = fetch(); return uint16_t(hi << 8 | lo); }
    uint16_t amAbsIR(uint8_t i) {   // read: dummy read only on page cross
        uint8_t lo = fetch(); uint8_t hi = fetch();
        uint16_t ea = uint16_t((hi << 8 | lo) + i);
        if ((lo + i) > 0xFF) read(uint16_t(hi << 8 | uint8_t(lo + i)));
        return ea;
    }
    uint16_t amAbsIW(uint8_t i) {   // write/RMW: dummy read always
        uint8_t lo = fetch(); uint8_t hi = fetch();
        read(uint16_t(hi << 8 | uint8_t(lo + i)));
        return uint16_t((hi << 8 | lo) + i);
    }
    uint16_t amIndX() {
        uint8_t p = fetch(); read(p); p = uint8_t(p + X);
        uint8_t lo = read(p); uint8_t hi = read(uint8_t(p + 1));
        return uint16_t(hi << 8 | lo);
    }
    uint16_t amIndYR() {
        uint8_t p = fetch(); uint8_t lo = read(p); uint8_t hi = read(uint8_t(p + 1));
        uint16_t ea = uint16_t((hi << 8 | lo) + Y);
        if ((lo + Y) > 0xFF) read(uint16_t(hi << 8 | uint8_t(lo + Y)));
        return ea;
    }
    uint16_t amIndYW() {
        uint8_t p = fetch(); uint8_t lo = read(p); uint8_t hi = read(uint8_t(p + 1));
        read(uint16_t(hi << 8 | uint8_t(lo + Y)));
        return uint16_t((hi << 8 | lo) + Y);
    }

    template <class F> void rmw(uint16_t ea, F f) {
        uint8_t v = read(ea);
        write(ea, v);
        write(ea, f(v));
    }

    // Unstable stores SHA/SHX/SHY/SHS: value = reg & (H+1); on a page cross
    // the high byte of the address is replaced by that value. When a DMA
    // halts the CPU on the cycle before the write, the H+1 term drops out.
    void shStore(uint8_t lo, uint8_t hi, uint8_t idx, uint8_t reg) {
        const uint16_t unfixed = uint16_t(hi << 8 | uint8_t(lo + idx));
        dmaDuringDummy = false;
        uint64_t c0 = nes.cpuCycles();
        read(unfixed);
        if (nes.cpuCycles() - c0 > 1) dmaDuringDummy = true;
        uint8_t v = dmaDuringDummy ? reg : uint8_t(reg & (hi + 1));
        uint16_t ea = unfixed;
        if (lo + idx > 0xFF) ea = uint16_t(v << 8 | uint8_t(lo + idx));
        write(ea, v);
    }
    bool dmaDuringDummy = false;

    // ---- branches (with the 6502 interrupt polling quirk)
    void branch(bool cond) {
        uint8_t off = fetch();
        if (!cond) return;            // 2 cycles: normal polling (end of cycle 1)
        const bool pollC1 = pollPrev; // poll made at the end of cycle 1
        read(PC);                     // cycle 3: dummy read of the next opcode
        uint16_t np = uint16_t(PC + int8_t(off));
        if ((np & 0xFF00) == (PC & 0xFF00)) {
            PC = np;
            intPending = pollC1;      // no poll at the end of cycle 2
            branchDone = true;
            return;
        }
        read(uint16_t((PC & 0xFF00) | (np & 0xFF)));  // cycle 4: unfixed PC
        PC = np;
        intPending = pollC1 || pollPrev;
        branchDone = true;
    }
    bool branchDone = false;

    // ---- interrupt sequence (BRK / IRQ / NMI / RESET)
    void interrupt(bool brk, bool reset = false) {
        // cycle 1 (opcode fetch) has been done by the caller; cycle 2:
        if (brk) { fetch(); }
        else { read(PC); }
        if (reset) {
            read(uint16_t(0x100 | S)); S--;
            read(uint16_t(0x100 | S)); S--;
            read(uint16_t(0x100 | S)); S--;
        } else {
            push(uint8_t(PC >> 8));
            push(uint8_t(PC));
            // Vector selection happens here: an NMI edge detected by now
            // hijacks the sequence (BRK or IRQ).
            bool nmi = nmiPending;
            push(uint8_t(P | FU | (brk ? FB : 0)));
            P |= FI;
            uint16_t vec = nmi ? 0xFFFA : 0xFFFE;
            if (nmi) nmiLock = true;      // takes effect before this cycle's /NMI sample
            uint8_t lo = read(vec);
            // The pending latch is consumed after the vector low byte fetch
            // (for IRQ/BRK too); a /NMI still low afterwards re-arms it unless
            // the NMI vector was used (lockout).
            nmiPending = false;
            uint8_t hi = read(uint16_t(vec + 1));
            PC = uint16_t(hi << 8 | lo);
            return;
        }
        P |= FI;
        uint8_t lo = read(0xFFFC);
        uint8_t hi = read(0xFFFD);
        PC = uint16_t(hi << 8 | lo);
    }

    void jam() {
        // KIL/JAM (netlist, all 12 opcodes): after the operand read the bus
        // shows $FFFF, $FFFE, $FFFE, then $FFFF forever. Only reset recovers.
        read(0xFFFF); read(0xFFFE); read(0xFFFE);
        jammed = true;
    }

    void execute();
    void step() {
        if (jammed) { read(0xFFFF); return; }
        if (intPending) {
            intPending = false;
            read(PC);             // cycle 1: opcode fetch, discarded
            interrupt(false);
            // The first instruction of the handler always runs.
            return;
        }
        branchDone = false;
        execute();
        if (!branchDone) intPending = pollPrev;
    }
};

void Cpu2A03::Impl::execute() {
    const uint8_t op = fetch();

    switch (op) {
    // ---------------- loads
    case 0xA9: A = fetch(); setNZ(A); break;
    case 0xA5: A = read(amZp()); setNZ(A); break;
    case 0xB5: A = read(amZpI(X)); setNZ(A); break;
    case 0xAD: A = read(amAbs()); setNZ(A); break;
    case 0xBD: A = read(amAbsIR(X)); setNZ(A); break;
    case 0xB9: A = read(amAbsIR(Y)); setNZ(A); break;
    case 0xA1: A = read(amIndX()); setNZ(A); break;
    case 0xB1: A = read(amIndYR()); setNZ(A); break;
    case 0xA2: X = fetch(); setNZ(X); break;
    case 0xA6: X = read(amZp()); setNZ(X); break;
    case 0xB6: X = read(amZpI(Y)); setNZ(X); break;
    case 0xAE: X = read(amAbs()); setNZ(X); break;
    case 0xBE: X = read(amAbsIR(Y)); setNZ(X); break;
    case 0xA0: Y = fetch(); setNZ(Y); break;
    case 0xA4: Y = read(amZp()); setNZ(Y); break;
    case 0xB4: Y = read(amZpI(X)); setNZ(Y); break;
    case 0xAC: Y = read(amAbs()); setNZ(Y); break;
    case 0xBC: Y = read(amAbsIR(X)); setNZ(Y); break;
    // LAX (unofficial)
    case 0xA7: A = X = read(amZp()); setNZ(A); break;
    case 0xB7: A = X = read(amZpI(Y)); setNZ(A); break;
    case 0xAF: A = X = read(amAbs()); setNZ(A); break;
    case 0xBF: A = X = read(amAbsIR(Y)); setNZ(A); break;
    case 0xA3: A = X = read(amIndX()); setNZ(A); break;
    case 0xB3: A = X = read(amIndYR()); setNZ(A); break;
    case 0xAB: A = X = uint8_t((A | kLxaMagic) & fetch()); setNZ(A); break;   // LXA
    case 0xBB: { uint8_t v = uint8_t(read(amAbsIR(Y)) & S); A = X = S = v; setNZ(v); break; } // LAS

    // ---------------- stores
    case 0x85: write(amZp(), A); break;
    case 0x95: write(amZpI(X), A); break;
    case 0x8D: write(amAbs(), A); break;
    case 0x9D: write(amAbsIW(X), A); break;
    case 0x99: write(amAbsIW(Y), A); break;
    case 0x81: write(amIndX(), A); break;
    case 0x91: write(amIndYW(), A); break;
    case 0x86: write(amZp(), X); break;
    case 0x96: write(amZpI(Y), X); break;
    case 0x8E: write(amAbs(), X); break;
    case 0x84: write(amZp(), Y); break;
    case 0x94: write(amZpI(X), Y); break;
    case 0x8C: write(amAbs(), Y); break;
    // SAX
    case 0x87: write(amZp(), uint8_t(A & X)); break;
    case 0x97: write(amZpI(Y), uint8_t(A & X)); break;
    case 0x8F: write(amAbs(), uint8_t(A & X)); break;
    case 0x83: write(amIndX(), uint8_t(A & X)); break;
    // unstable stores
    case 0x9F: { uint8_t lo = fetch(), hi = fetch(); shStore(lo, hi, Y, uint8_t(A & X)); break; } // SHA abs,Y
    case 0x93: { uint8_t p = fetch(); uint8_t lo = read(p), hi = read(uint8_t(p + 1)); shStore(lo, hi, Y, uint8_t(A & X)); break; } // SHA (ind),Y
    case 0x9E: { uint8_t lo = fetch(), hi = fetch(); shStore(lo, hi, Y, X); break; }  // SHX abs,Y
    case 0x9C: { uint8_t lo = fetch(), hi = fetch(); shStore(lo, hi, X, Y); break; }  // SHY abs,X
    case 0x9B: { uint8_t lo = fetch(), hi = fetch(); S = uint8_t(A & X); shStore(lo, hi, Y, S); break; } // SHS abs,Y

    // ---------------- transfers / implied
    case 0xAA: read(PC); X = A; setNZ(X); break;
    case 0xA8: read(PC); Y = A; setNZ(Y); break;
    case 0x8A: read(PC); A = X; setNZ(A); break;
    case 0x98: read(PC); A = Y; setNZ(A); break;
    case 0xBA: read(PC); X = S; setNZ(X); break;
    case 0x9A: read(PC); S = X; break;
    case 0xE8: read(PC); X++; setNZ(X); break;
    case 0xC8: read(PC); Y++; setNZ(Y); break;
    case 0xCA: read(PC); X--; setNZ(X); break;
    case 0x88: read(PC); Y--; setNZ(Y); break;
    case 0x18: read(PC); P &= ~FC; break;
    case 0x38: read(PC); P |= FC; break;
    case 0x58: read(PC); P &= ~FI; break;
    case 0x78: read(PC); P |= FI; break;
    case 0xB8: read(PC); P &= ~FV; break;
    case 0xD8: read(PC); P &= ~FD; break;
    case 0xF8: read(PC); P |= FD; break;
    case 0xEA: case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA: read(PC); break;
    case 0x0A: read(PC); A = asl(A); break;
    case 0x4A: read(PC); A = lsr(A); break;
    case 0x2A: read(PC); A = rol(A); break;
    case 0x6A: read(PC); A = ror(A); break;

    // ---------------- stack
    case 0x48: read(PC); push(A); break;
    case 0x08: read(PC); push(uint8_t(P | FB | FU)); break;
    case 0x68: read(PC); read(uint16_t(0x100 | S)); A = pull(); setNZ(A); break;
    case 0x28: read(PC); read(uint16_t(0x100 | S)); P = uint8_t(pull() & ~(FB | FU)); break;

    // ---------------- ALU, read type
#define ALU_GROUP(base, OPEXPR)                                       \
    case base + 0x09: { uint8_t v = fetch(); OPEXPR; break; }           \
    case base + 0x05: { uint8_t v = read(amZp()); OPEXPR; break; }      \
    case base + 0x15: { uint8_t v = read(amZpI(X)); OPEXPR; break; }    \
    case base + 0x0D: { uint8_t v = read(amAbs()); OPEXPR; break; }     \
    case base + 0x1D: { uint8_t v = read(amAbsIR(X)); OPEXPR; break; }  \
    case base + 0x19: { uint8_t v = read(amAbsIR(Y)); OPEXPR; break; }  \
    case base + 0x01: { uint8_t v = read(amIndX()); OPEXPR; break; }    \
    case base + 0x11: { uint8_t v = read(amIndYR()); OPEXPR; break; }
    ALU_GROUP(0x00, A |= v; setNZ(A))
    ALU_GROUP(0x20, A &= v; setNZ(A))
    ALU_GROUP(0x40, A ^= v; setNZ(A))
    ALU_GROUP(0x60, adc(v))
    ALU_GROUP(0xC0, cmp(A, v))
    ALU_GROUP(0xE0, sbc(v))
#undef ALU_GROUP
    case 0xEB: sbc(fetch()); break;
    case 0xE0: cmp(X, fetch()); break;
    case 0xE4: cmp(X, read(amZp())); break;
    case 0xEC: cmp(X, read(amAbs())); break;
    case 0xC0: cmp(Y, fetch()); break;
    case 0xC4: cmp(Y, read(amZp())); break;
    case 0xCC: cmp(Y, read(amAbs())); break;
    case 0x24: bit(read(amZp())); break;
    case 0x2C: bit(read(amAbs())); break;
    // immediate unofficial
    case 0x0B: case 0x2B: A &= fetch(); setNZ(A); setC(A & 0x80); break;   // ANC
    case 0x4B: A &= fetch(); A = lsr(A); break;                              // ALR
    case 0x6B: {                                                             // ARR
        A &= fetch();
        A = uint8_t(A >> 1 | ((P & FC) << 7));
        setNZ(A);
        setC(A & 0x40);
        setV(((A >> 6) ^ (A >> 5)) & 1);
        break;
    }
    case 0x8B: A = uint8_t((A | kAneMagic) & X & fetch()); setNZ(A); break;  // ANE
    case 0xCB: {                                                             // AXS/SBX
        uint8_t v = fetch(); uint8_t t = A & X;
        setC(t >= v); X = uint8_t(t - v); setNZ(X);
        break;
    }

    // ---------------- RMW
#define RMW_GROUP(base, F)                                                              \
    case base + 0x06: rmw(amZp(), [&](uint8_t v) { return F; }); break;                 \
    case base + 0x16: rmw(amZpI(X), [&](uint8_t v) { return F; }); break;               \
    case base + 0x0E: rmw(amAbs(), [&](uint8_t v) { return F; }); break;                \
    case base + 0x1E: rmw(amAbsIW(X), [&](uint8_t v) { return F; }); break;
#define URMW_GROUP(base, F)                                                             \
    case base + 0x07: rmw(amZp(), [&](uint8_t v) { return F; }); break;                 \
    case base + 0x17: rmw(amZpI(X), [&](uint8_t v) { return F; }); break;               \
    case base + 0x0F: rmw(amAbs(), [&](uint8_t v) { return F; }); break;                \
    case base + 0x1F: rmw(amAbsIW(X), [&](uint8_t v) { return F; }); break;             \
    case base + 0x1B: rmw(amAbsIW(Y), [&](uint8_t v) { return F; }); break;             \
    case base + 0x03: rmw(amIndX(), [&](uint8_t v) { return F; }); break;               \
    case base + 0x13: rmw(amIndYW(), [&](uint8_t v) { return F; }); break;
    RMW_GROUP(0x00, asl(v))
    RMW_GROUP(0x20, rol(v))
    RMW_GROUP(0x40, lsr(v))
    RMW_GROUP(0x60, ror(v))
    RMW_GROUP(0xC0, ([&] { uint8_t r = uint8_t(v - 1); setNZ(r); return r; }()))
    RMW_GROUP(0xE0, ([&] { uint8_t r = uint8_t(v + 1); setNZ(r); return r; }()))
    URMW_GROUP(0x00, ([&] { uint8_t r = asl(v); A |= r; setNZ(A); return r; }()))          // SLO
    URMW_GROUP(0x20, ([&] { uint8_t r = rol(v); A &= r; setNZ(A); return r; }()))          // RLA
    URMW_GROUP(0x40, ([&] { uint8_t r = lsr(v); A ^= r; setNZ(A); return r; }()))          // SRE
    URMW_GROUP(0x60, ([&] { uint8_t r = ror(v); adc(r); return r; }()))                    // RRA
    URMW_GROUP(0xC0, ([&] { uint8_t r = uint8_t(v - 1); cmp(A, r); return r; }()))         // DCP
    URMW_GROUP(0xE0, ([&] { uint8_t r = uint8_t(v + 1); sbc(r); return r; }()))            // ISC
#undef RMW_GROUP
#undef URMW_GROUP

    // ---------------- NOPs with operands
    case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2: fetch(); break;
    case 0x04: case 0x44: case 0x64: read(amZp()); break;
    case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4: read(amZpI(X)); break;
    case 0x0C: read(amAbs()); break;
    case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC: read(amAbsIR(X)); break;

    // ---------------- control flow
    case 0x4C: PC = amAbs(); break;
    case 0x6C: {
        uint8_t lo = fetch(), hi = fetch();
        uint8_t pl = read(uint16_t(hi << 8 | lo));
        uint8_t ph = read(uint16_t(hi << 8 | uint8_t(lo + 1)));
        PC = uint16_t(ph << 8 | pl);
        break;
    }
    case 0x20: {
        uint8_t lo = fetch();
        read(uint16_t(0x100 | S));
        push(uint8_t(PC >> 8));
        push(uint8_t(PC));
        uint8_t hi = read(PC);
        PC = uint16_t(hi << 8 | lo);
        break;
    }
    case 0x60: {
        read(PC);
        read(uint16_t(0x100 | S));
        uint8_t lo = pull();
        uint8_t hi = pull();
        PC = uint16_t(hi << 8 | lo);
        read(PC);
        PC++;
        break;
    }
    case 0x40: {
        read(PC);
        read(uint16_t(0x100 | S));
        P = uint8_t(pull() & ~(FB | FU));
        uint8_t lo = pull();
        uint8_t hi = pull();
        PC = uint16_t(hi << 8 | lo);
        break;
    }
    case 0x00: interrupt(true); branchDone = true; break;   // no poll after BRK
    case 0x10: branch(!(P & FN)); break;
    case 0x30: branch(P & FN); break;
    case 0x50: branch(!(P & FV)); break;
    case 0x70: branch(P & FV); break;
    case 0x90: branch(!(P & FC)); break;
    case 0xB0: branch(P & FC); break;
    case 0xD0: branch(!(P & FZ)); break;
    case 0xF0: branch(P & FZ); break;

    // ---------------- JAM
    case 0x02: case 0x12: case 0x22: case 0x32: case 0x42: case 0x52:
    case 0x62: case 0x72: case 0x92: case 0xB2: case 0xD2: case 0xF2:
        read(PC);
        jam();
        break;
    default: break;
    }
}

// ================================================================ public API
Cpu2A03::Cpu2A03(Nes& nes) : d_(new Impl(nes)) {}
Cpu2A03::~Cpu2A03() { delete d_; }

void Cpu2A03::powerOn() {
    Impl& d = *d_;
    d.apu.powerOn();
    d.pal = d.nes.region() == Nes::Region::Pal;
    if (d.pal) d.apu.setPal(true);
    d.A = pon_[0]; d.X = pon_[1]; d.Y = pon_[2];
    d.S = pon_[3];
    d.P = uint8_t(pon_[4] | FI);
    d.PC = 0;
    d.nmiLine = d.nmiLock = d.nmiPending = false;
    d.pollCur = d.pollPrev = d.intPending = false;
    d.jammed = false;
    d.oamReq = false;
    d.outLatch = d.outPins = 0;
    // Reset sequence (7 cycles, stack reads instead of writes): S 00 -> FD
    // (with the default power-on registers).
    d.read(d.PC);
    d.interrupt(false, true);
}

void Cpu2A03::reset() {
    Impl& d = *d_;
    d.apu.reset();
    d.jammed = false;
    d.intPending = false;
    d.oamReq = false;
    d.read(d.PC);
    d.interrupt(false, true);
}

void Cpu2A03::runInstruction() { d_->step(); }
void Cpu2A03::setNmiLine(bool low) { d_->nmiLine = low; }
bool Cpu2A03::apuIrq() const { return d_->apuIrqSeen; }

bool Cpu2A03::readReg(uint16_t addr, uint8_t extBus, uint8_t& v) {
    Impl& d = *d_;
    switch (addr & 0x1F) {
    case 0x15: v = uint8_t((d.apu.read4015() & ~0x20) | (d.ibus & 0x20)); return true;
    default: v = extBus; return false;
    }
}

void Cpu2A03::writeReg(uint16_t addr, uint8_t v) {
    Impl& d = *d_;
    uint8_t r = addr & 0x1F;
    if (r == 0x14) { d.oamPage = v; d.oamReq = true; return; }
    if (r == 0x16) { d.outLatch = v & 7; return; }
    d.apu.write(r, v);
}

void Cpu2A03::apuCycle() {
    Impl& d = *d_;
    // OUT0-2 follow the $4016 latch on the APU clock phase.
    if (d.apu.getCycle()) d.outPins = d.outLatch;
    // The 6502 samples the APU's internal IRQ during this cycle, i.e. the
    // value from before this cycle's APU update (netlist irq_internal).
    d.apuIrqSeen = d.apu.irq();
    d.apu.tick();
}

const Apu& Cpu2A03::apu() const { return d_->apu; }
float Cpu2A03::audioLevel() const { return d_->apu.output(); }
uint16_t Cpu2A03::pc() const { return d_->PC; }
uint8_t Cpu2A03::a() const { return d_->A; }
uint8_t Cpu2A03::x() const { return d_->X; }
uint8_t Cpu2A03::y() const { return d_->Y; }
uint8_t Cpu2A03::s() const { return d_->S; }
uint8_t Cpu2A03::p() const { return uint8_t(d_->P | FU); }

} // namespace fast
