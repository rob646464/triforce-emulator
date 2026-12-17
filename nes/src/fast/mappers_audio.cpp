// Expansion-audio cartridges: Konami VRC6 (24/26), VRC7 (85),
// Sunsoft FME-7 / 5B (69) and Namco 163 (19).
//
// Audio levels are expressed relative to the 2A03: one APU pulse channel at
// volume 15 produces 95.88 / (8128/15 + 100) ~= 0.1494 in Nes's mix units.
#include <algorithm>
#include <cmath>

#include "mappers.h"
#include "opll.h"

namespace fast {

using common::Mirroring;

namespace {

constexpr float kApuSquare = 0.14937f;
constexpr float kVrc7Level = 0.001125f;

// ======================================================================
// VRC6
// ======================================================================
struct Vrc6Pulse {
    uint8_t vol = 0, duty = 0; bool mode = false, en = false;
    uint16_t period = 0, div = 0; uint8_t step = 15;
    void write(int r, uint8_t v) {
        switch (r) {
        case 0: vol = v & 15; duty = (v >> 4) & 7; mode = v & 0x80; break;
        case 1: period = uint16_t((period & 0xF00) | v); break;
        case 2:
            period = uint16_t((period & 0xFF) | ((v & 15) << 8));
            en = v & 0x80;
            if (!en) step = 15;
            break;
        }
    }
    void clock(int shift) {
        if (div == 0) { div = uint16_t(period >> shift); if (en) step = (step - 1) & 15; }
        else div--;
    }
    int out() const { return !en ? 0 : (mode || step <= duty) ? vol : 0; }
};

struct Vrc6Saw {
    uint8_t rate = 0, acc = 0, step = 0; bool en = false;
    uint16_t period = 0, div = 0;
    void write(int r, uint8_t v) {
        switch (r) {
        case 0: rate = v & 0x3F; break;
        case 1: period = uint16_t((period & 0xF00) | v); break;
        case 2:
            period = uint16_t((period & 0xFF) | ((v & 15) << 8));
            en = v & 0x80;
            if (!en) { acc = 0; step = 0; }
            break;
        }
    }
    void clock(int shift) {
        if (div == 0) {
            div = uint16_t(period >> shift);
            if (!en) return;
            if (++step == 14) { step = 0; acc = 0; }
            else if (!(step & 1)) acc = uint8_t(acc + rate);
        } else div--;
    }
    int out() const { return en ? acc >> 3 : 0; }
};

class Vrc6 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Vrc6(Nes& n, common::Cart& c, bool swap) : BankedMapper(n, c), swap_(swap) {
        if (c.prgRamSize) prgRam_.assign(8192, 0);
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) {
            prg16_ = 0; prg8_ = 0; b003_ = 0; freqCtl_ = 0;
            for (int i = 0; i < 8; i++) chr_r_[i] = uint8_t(i);
            irq_ = VrcIrq{}; p_[0] = p_[1] = Vrc6Pulse{}; saw_ = Vrc6Saw{};
        }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        int r = a & 3;
        if (swap_) r = ((r & 1) << 1) | ((r & 2) >> 1);
        switch (a >> 12) {
        case 0x8: prg16_ = v & 0x0F; break;
        case 0x9: if (r == 3) freqCtl_ = v & 7; else p_[0].write(r, v); return;
        case 0xA: if (r < 3) p_[1].write(r, v); return;
        case 0xB: if (r == 3) b003_ = v; else saw_.write(r, v); break;
        case 0xC: prg8_ = v & 0x1F; break;
        case 0xD: chr_r_[r] = v; break;
        case 0xE: chr_r_[4 + r] = v; break;
        case 0xF:
            if (r == 0) irq_.latch = v;
            else if (r == 1) irq_.writeControl(v);
            else if (r == 2) irq_.ack();
            return;
        default: return;
        }
        update();
    }
    void cpuCycle() override {
        irq_.clock();
        if (!(freqCtl_ & 1)) {
            int shift = (freqCtl_ & 4) ? 8 : (freqCtl_ & 2) ? 4 : 0;
            p_[0].clock(shift); p_[1].clock(shift); saw_.clock(shift);
        }
    }
    bool irq() const override { return irq_.pending; }
    float audio() override {
        // Linear 6-bit DAC, inverted relative to the 2A03; pulse at 15 ~ APU pulse at 15.
        int s = p_[0].out() + p_[1].out() + saw_.out();
        return -float(s) * (kApuSquare / 15.0f);
    }

private:
    void update() {
        mapPrg16(0x8000, prg16_);
        mapPrg8(0xC000, prg8_);
        mapPrg8(0xE000, -1);
        bool ram = b003_ & 0x80;
        if (prgRam_.empty()) unmapPrg(0x6000); else mapPrgRam8(0x6000, 0, ram, ram);
        switch (b003_ & 3) {
        case 0: for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), chr_r_[i]); break;
        case 1: for (int i = 0; i < 4; i++) mapChr2(uint16_t(i * 0x800), chr_r_[i]); break;
        default:
            for (int i = 0; i < 4; i++) mapChr1(uint16_t(i * 0x400), chr_r_[i]);
            mapChr2(0x1000, chr_r_[4]); mapChr2(0x1800, chr_r_[5]);
            break;
        }
        static const Mirroring m[4] = {Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleA, Mirroring::SingleB};
        mirr_ = m[(b003_ >> 2) & 3];
    }
    bool swap_;
    uint8_t prg16_ = 0, prg8_ = 0, b003_ = 0, freqCtl_ = 0, chr_r_[8] = {};
    VrcIrq irq_;
    Vrc6Pulse p_[2];
    Vrc6Saw saw_;
};

// ======================================================================
// VRC7 (banking, IRQ, six-channel FM synth). Only the VRC7a board of Lagrange
// Point has the synth's oscillator and output.
// ======================================================================
class Vrc7 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Vrc7(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        if (c.prgRamSize) prgRam_.assign(8192, 0);
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) { prg_[0] = prg_[1] = prg_[2] = 0; for (auto& r : chr_r_) r = 0; ctl_ = 0; irq_ = VrcIrq{}; fm_.reset(); fmReg_ = 0; div_ = 0; out_ = 0; }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        // VRC7a decodes A4, VRC7b A3 as the register-select line.
        int hi = (a & 0x18) ? 1 : 0;
        switch (a >> 12) {
        case 0x8: prg_[hi] = v & 0x3F; break;
        case 0x9: if (!hi) prg_[2] = v & 0x3F; else { if (cart_.submapper != 1 && !(ctl_ & 0x40) && (a & 0x10)) { if (a & 0x20) fm_.write(fmReg_, v); else fmReg_ = v; } return; } break;
        case 0xA: chr_r_[0 + hi] = v; break;
        case 0xB: chr_r_[2 + hi] = v; break;
        case 0xC: chr_r_[4 + hi] = v; break;
        case 0xD: chr_r_[6 + hi] = v; break;
        case 0xE: if (!hi) { ctl_ = v; if (v & 0x40) { fm_.reset(); fmReg_ = 0; out_ = 0; } } else { irq_.latch = v; return; } break;
        case 0xF: if (!hi) irq_.writeControl(v); else irq_.ack(); return;
        default: return;
        }
        update();
    }
    void cpuCycle() override {
        irq_.clock();
        // 72 clocks of the 3.58 MHz oscillator; the console clock is half of it.
        if (++div_ == 36) { div_ = 0; out_ = (ctl_ & 0x40) ? 0 : fm_.sample(); }
    }
    // Level: the VRC7 "square" patch measures 10.9 dB above the 2A03's at full
    // volume (RMS, HVC-CPU-07 consoles, nesdev expansion audio survey).
    float audio() override { return float(out_) * kVrc7Level; }
    bool irq() const override { return irq_.pending; }
private:
    void update() {
        mapPrg8(0x8000, prg_[0]); mapPrg8(0xA000, prg_[1]); mapPrg8(0xC000, prg_[2]); mapPrg8(0xE000, -1);
        for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), chr_r_[i]);
        static const Mirroring m[4] = {Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleA, Mirroring::SingleB};
        mirr_ = m[ctl_ & 3];
        bool ram = ctl_ & 0x80;
        if (prgRam_.empty()) unmapPrg(0x6000); else mapPrgRam8(0x6000, 0, ram, ram);
    }
    uint8_t prg_[3] = {}, chr_r_[8] = {}, ctl_ = 0;
    VrcIrq irq_;
    Opll fm_{true}; uint8_t fmReg_ = 0; int div_ = 0, out_ = 0;
};

// ======================================================================
// Sunsoft FME-7 + 5B (YM2149F core with SEL low)
// ======================================================================
struct Sunsoft5B {
    uint8_t reg[16] = {};
    uint16_t toneCnt[3] = {}; bool toneOut[3] = {};
    uint16_t noiseCnt = 0; uint32_t lfsr = 1;
    uint32_t envCnt = 0; int envPos = 0; bool envAttack = false, envHold = false; int envFinal = 0;
    int div16 = 0; bool noisePhase = false;
    float dac[32];
    Sunsoft5B() {
        dac[0] = dac[1] = 0;
        for (int i = 2; i < 32; i++) dac[i] = std::pow(10.0f, -(31 - i) * 1.5f / 20.0f);
    }
    void write(uint8_t r, uint8_t v) {
        reg[r & 15] = v;
        if ((r & 15) == 0x0D) { envPos = 0; envHold = false; envAttack = v & 4; envCnt = 0; }
    }
    int envLevel() const { return envHold ? envFinal : (envAttack ? envPos : 31 - envPos); }
    void stepEnvelope() {
        if (envHold) return;
        if (++envPos <= 31) return;
        uint8_t s = reg[0x0D];
        if (!(s & 8)) { envHold = true; envFinal = 0; }
        else if (s & 1) { envHold = true; envFinal = (envAttack != bool(s & 2)) ? 31 : 0; }
        else { if (s & 2) envAttack = !envAttack; envPos = 0; }
    }
    void clock() {          // once per CPU cycle
        if (++div16 < 16) return;
        div16 = 0;
        for (int c = 0; c < 3; c++) {
            uint16_t p = uint16_t(reg[c * 2] | ((reg[c * 2 + 1] & 15) << 8));
            if (!p) p = 1;
            if (++toneCnt[c] >= p) { toneCnt[c] = 0; toneOut[c] = !toneOut[c]; }
        }
        noisePhase = !noisePhase;
        if (noisePhase) {
            uint16_t p = reg[6] & 31; if (!p) p = 1;
            if (++noiseCnt >= p) {
                noiseCnt = 0;
                lfsr = (lfsr >> 1) | (((lfsr ^ (lfsr >> 3)) & 1) << 16);
            }
        }
        uint32_t ep = uint32_t(reg[0x0B] | (reg[0x0C] << 8)); if (!ep) ep = 1;
        if (++envCnt >= ep) { envCnt = 0; stepEnvelope(); }
    }
    float out() const {
        float s = 0;
        bool noise = lfsr & 1;
        for (int c = 0; c < 3; c++) {
            bool toneOff = reg[7] & (1 << c), noiseOff = reg[7] & (8 << c);
            bool gate = (toneOut[c] || toneOff) && (noise || noiseOff);
            if (!gate) continue;
            uint8_t v = reg[8 + c];
            int level = (v & 0x10) ? envLevel() : ((v & 15) ? (v & 15) * 2 + 1 : 0);
            s += dac[level];
        }
        return s;
    }
};

class Fme7 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Fme7(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        if (c.prgRamSize) prgRam_.assign(std::max<uint32_t>(c.prgRamSize, 8192), 0);
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) {
            cmd_ = 0; for (auto& r : r_) r = 0; r_[8] = 0; r_[9] = 0; r_[10] = 1; r_[11] = 2;
            irqCounter_ = 0; irqCtl_ = 0; irqPending_ = false; audioSel_ = 0; snd_ = Sunsoft5B{};
        }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        switch (a & 0xE000) {
        case 0x8000: cmd_ = v & 15; return;
        case 0xA000:
            switch (cmd_) {
            case 0xD: irqCtl_ = v; irqPending_ = false; return;
            case 0xE: irqCounter_ = uint16_t((irqCounter_ & 0xFF00) | v); return;
            case 0xF: irqCounter_ = uint16_t((irqCounter_ & 0x00FF) | (v << 8)); return;
            default: r_[cmd_] = v; update(); return;
            }
        case 0xC000: audioSel_ = v; return;
        case 0xE000: if (!(audioSel_ & 0xF0)) snd_.write(audioSel_ & 15, v); return;
        }
    }
    void cpuCycle() override {
        if (irqCtl_ & 0x80) {
            if (irqCounter_ == 0 && (irqCtl_ & 1)) irqPending_ = true;
            irqCounter_--;
        }
        snd_.clock();
    }
    bool irq() const override { return irqPending_; }
    float audio() override { return snd_.out() * (kApuSquare * 2.0f); }
private:
    void update() {
        for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), r_[i]);
        uint8_t r8 = r_[8];
        if (r8 & 0x40) {
            bool en = r8 & 0x80;
            if (prgRam_.empty()) unmapPrg(0x6000); else mapPrgRam8(0x6000, r8 & 0x3F, en, en);
        } else mapPrg8(0x6000, r8 & 0x3F);
        mapPrg8(0x8000, r_[9] & 0x3F); mapPrg8(0xA000, r_[10] & 0x3F); mapPrg8(0xC000, r_[11] & 0x3F);
        mapPrg8(0xE000, -1);
        static const Mirroring m[4] = {Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleA, Mirroring::SingleB};
        mirr_ = m[r_[12] & 3];
    }
    uint8_t cmd_ = 0, r_[16] = {}, irqCtl_ = 0, audioSel_ = 0;
    uint16_t irqCounter_ = 0;
    bool irqPending_ = false;
    Sunsoft5B snd_;
};

// ======================================================================
// Namco 163 (mapper 19)
// ======================================================================
class N163 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    N163(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        if (c.prgRamSize) prgRam_.assign(8192, 0);
        float db = c.submapper == 5 ? 18.75f : c.submapper == 4 ? 16.5f : 12.0f;
        // Full-scale single channel (sample 0..15 at volume 15) relative to an APU pulse.
        scale_ = kApuSquare * std::pow(10.0f, db / 20.0f) / 225.0f;
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) {
            for (auto& r : chr_r_) r = 0;
            for (auto& r : nt_r_) r = 0xE0;
            prg_[0] = 0; prg_[1] = 1; prg_[2] = 2; e000_ = 0; e800_ = 0; f800_ = 0;
            irqCounter_ = 0; irqPending_ = false; sndCycle_ = 0; curCh_ = 7; outLevel_ = 0;
            std::fill(std::begin(sndRam_), std::end(sndRam_), uint8_t(0));
        }
        update();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x4800 && a < 0x5000) {
            v = sndRam_[f800_ & 0x7F];
            if (f800_ & 0x80) f800_ = uint8_t(0x80 | std::min(0x7F, (f800_ & 0x7F) + 1));
            return true;
        }
        if (a >= 0x5000 && a < 0x5800) { v = uint8_t(irqCounter_); return true; }
        if (a >= 0x5800 && a < 0x6000) { v = uint8_t(irqCounter_ >> 8); return true; }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x4800) return;
        if (a < 0x5000) {
            sndRam_[f800_ & 0x7F] = v;
            if (f800_ & 0x80) f800_ = uint8_t(0x80 | std::min(0x7F, (f800_ & 0x7F) + 1));
            return;
        }
        if (a < 0x5800) { irqCounter_ = uint16_t((irqCounter_ & 0xFF00) | v); irqPending_ = false; return; }
        if (a < 0x6000) { irqCounter_ = uint16_t((irqCounter_ & 0x00FF) | (v << 8)); irqPending_ = false; return; }
        if (a < 0x8000) {
            // PRG-RAM write protect: $F800 = $4x, bit n protects 2 KiB region n.
            int region = (a - 0x6000) >> 11;
            bool ok = (f800_ & 0xF0) == 0x40 && !(f800_ & (1 << region));
            if (ok && !prgRam_.empty()) prgRam_[a & 0x1FFF] = v;   // wr_[0] is null: write here
            return;
        }
        int r = (a >> 11) & 15;   // $8000 + r * $800
        if (r < 8) chr_r_[r] = v;
        else if (r < 12) nt_r_[r - 8] = v;
        else if (r == 12) e000_ = v;
        else if (r == 13) e800_ = v;
        else if (r == 14) prg_[2] = v & 0x3F;
        else { f800_ = v; return; }
        if (r == 12) prg_[0] = v & 0x3F;
        if (r == 13) prg_[1] = v & 0x3F;
        update();
    }
    uint8_t ppuRead(uint16_t addr) override {
        uint8_t* p = page(addr);
        return p[addr & 0x3FF];
    }
    void ppuWrite(uint16_t addr, uint8_t v) override {
        int w = (addr >> 10) & 15;
        bool ciram = w >= 8 ? nt_r_[w & 3] >= 0xE0 : isCiramChr(w);
        if (ciram || chrWritable_) page(addr)[addr & 0x3FF] = v;
    }
    void cpuCycle() override {
        if ((irqCounter_ & 0x8000) && (irqCounter_ & 0x7FFF) != 0x7FFF) {
            irqCounter_++;
            if ((irqCounter_ & 0x7FFF) == 0x7FFF) irqPending_ = true;
        }
        if (e000_ & 0x40) { outLevel_ = 0; return; }
        if (++sndCycle_ < 15) return;
        sndCycle_ = 0;
        int count = ((sndRam_[0x7F] >> 4) & 7) + 1;
        int base = 0x40 + curCh_ * 8;
        uint8_t* c = sndRam_ + base;
        uint32_t freq = c[0] | (c[2] << 8) | ((c[4] & 3) << 16);
        uint32_t phase = c[1] | (c[3] << 8) | (c[5] << 16);
        uint32_t len = 256 - (c[4] & 0xFC);
        phase = (phase + freq) % (len << 16);
        c[1] = uint8_t(phase); c[3] = uint8_t(phase >> 8); c[5] = uint8_t(phase >> 16);
        uint8_t idx = uint8_t((phase >> 16) + c[6]);
        int sample = (sndRam_[idx >> 1] >> ((idx & 1) * 4)) & 15;
        outLevel_ = (sample - 8) * (c[7] & 15);
        // Channels run from 8 down to 8 - count + 1, then wrap.
        curCh_--;
        if (curCh_ < 8 - count) curCh_ = 7;
    }
    bool irq() const override { return irqPending_; }
    float audio() override { return float(outLevel_) * scale_; }
private:
    bool isCiramChr(int w) const {
        return chr_r_[w] >= 0xE0 && !(e800_ & (w < 4 ? 0x40 : 0x80));
    }
    uint8_t* page(uint16_t addr) {
        int w = (addr >> 10) & 15;
        if (w < 8) {
            if (isCiramChr(w)) return nes_.ciram() + (chr_r_[w] & 1) * 1024;
            return chr_[w];
        }
        uint8_t r = nt_r_[w & 3];
        if (r >= 0xE0) return nes_.ciram() + (r & 1) * 1024;
        return cart_.chr.data() + size_t(r % std::max(1, chrBanks1())) * 1024;
    }
    void update() {
        mapPrg8(0x8000, prg_[0]); mapPrg8(0xA000, prg_[1]); mapPrg8(0xC000, prg_[2]); mapPrg8(0xE000, -1);
        for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), chr_r_[i]);
        if (prgRam_.empty()) unmapPrg(0x6000);
        else { rd_[0] = prgRam_.data(); wr_[0] = nullptr; }   // writes go through cpuWrite's protect check
    }
    uint8_t chr_r_[8] = {}, nt_r_[4] = {}, prg_[3] = {}, e000_ = 0, e800_ = 0, f800_ = 0;
    uint16_t irqCounter_ = 0;
    bool irqPending_ = false;
    uint8_t sndRam_[128] = {};
    int sndCycle_ = 0, curCh_ = 7, outLevel_ = 0;
    float scale_ = 0;
};

} // namespace

std::unique_ptr<Mapper> makeVrc6(Nes& nes, common::Cart& cart, bool swap) { return std::make_unique<Vrc6>(nes, cart, swap); }
std::unique_ptr<Mapper> makeVrc7(Nes& nes, common::Cart& cart) { return std::make_unique<Vrc7>(nes, cart); }
std::unique_ptr<Mapper> makeFme7(Nes& nes, common::Cart& cart) { return std::make_unique<Fme7>(nes, cart); }
std::unique_ptr<Mapper> makeN163(Nes& nes, common::Cart& cart) { return std::make_unique<N163>(nes, cart); }

} // namespace fast
