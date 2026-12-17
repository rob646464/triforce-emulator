// More cartridge boards for the fast core: the rarer NES 2.0 boards, lock-on
// and pass-through hardware. Reference: the nesdev wiki mapper pages; where
// the wiki is only a stub, behaviour follows NintendulatorNRS (whose author
// documented most of these boards on the wiki) or Mesen.
//
//   discrete / latch: 62, 136, 190, 216, 218, 242, 290, 389, 400, 409, 521,
//                     533, 553
//   special:          178 (Waixing), 355 (3D-BLOCK, PIC16C54), 413 (BATLAB),
//                     515/517 (Korean karaoke, microphone), 547 (Konami QTa)
//   MMC3 based:       45, 176 (FK23C), 215, 250, 262, 406, 451, 512, 516,
//                     534, 555 (Nintendo Campus Challenge 1991)
//   other ASICs:      116 (SOMARI: VRC2/MMC3/MMC1), 35/90/209/211 (J.Y.
//                     Company), 256/408/436 (V.R. Technology OneBus, 2bpp)
//   pass-through:     Game Genie, Pro Action Replay (see makePassThrough)
#include <algorithm>
#include <array>
#include <cstring>

#include "mappers.h"
#include "opll.h"
#include "mappers_api.h"

namespace fast {

using common::Mirroring;

namespace {

const Mirroring kVHAB[4] = {Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleA, Mirroring::SingleB};

Mirroring headerMirroring(const common::Cart& c) { return c.mirroring; }

// ======================================================================
// Generic address/data latch at $8000-$FFFF. `resetOnSoft` for multicarts
// whose latch is cleared by the console's reset line.
// ======================================================================
class LatchBoard : public BankedMapper {
public:
    LatchBoard(Nes& n, common::Cart& c, bool resetOnSoft = false, bool conflicts = false)
        : BankedMapper(n, c), resetOnSoft_(resetOnSoft), conflicts_(conflicts) {}
    void reset(bool hard) override {
        if (hard || resetOnSoft_) { addr_ = 0; data_ = 0; }
        sync();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        if (!latchAt(a)) return;
        if (conflicts_) v = busConflict(a, v);
        addr_ = a; data_ = v;
        sync();
    }
protected:
    virtual bool latchAt(uint16_t a) const { (void)a; return true; }
    virtual void sync() = 0;
    uint16_t addr_ = 0;
    uint8_t data_ = 0;
    bool resetOnSoft_, conflicts_;
};

// 62: K-1016 / N-190B multicart (Super 190-in-1)
class Mapper62 : public LatchBoard {
public:
    Mapper62(Nes& n, common::Cart& c) : LatchBoard(n, c, true) { prgRam_.clear(); reset(true); }
private:
    void sync() override {
        int prg = ((addr_ >> 8) & 0x3F) | (addr_ & 0x40);
        if (addr_ & 0x20) { mapPrg16(0x8000, prg); mapPrg16(0xC000, prg); }
        else mapPrg32(prg >> 1);
        mapChr8(((addr_ & 0x1F) << 2) | (data_ & 3));
        mirr_ = (addr_ & 0x80) ? Mirroring::Horizontal : Mirroring::Vertical;
    }
};

// 290: BMC-NTD-03 (Asder 20-in-1)
class Mapper290 : public LatchBoard {
public:
    Mapper290(Nes& n, common::Cart& c) : LatchBoard(n, c, true) { prgRam_.clear(); reset(true); }
private:
    void sync() override {
        int prg = ((addr_ >> 10) & 0x1E) | ((addr_ >> 6) & 1);
        bool nrom256 = !(addr_ & 0x80);
        mapPrg16(0x8000, nrom256 ? prg & ~1 : prg);
        mapPrg16(0xC000, nrom256 ? prg | 1 : prg);
        mapChr8(((addr_ >> 5) & 0x18) | (addr_ & 7));
        mirr_ = (addr_ & 0x400) ? Mirroring::Horizontal : Mirroring::Vertical;
    }
};

// 216: Bonza / RCM (Magic Jewelry 2): address latch, $5000 reads 0.
class Mapper216 : public LatchBoard {
public:
    Mapper216(Nes& n, common::Cart& c) : LatchBoard(n, c) { prgRam_.clear(); reset(true); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x5000 && a < 0x6000) { v = 0; return true; }
        return LatchBoard::cpuRead(a, v);
    }
private:
    void sync() override { mapPrg32(addr_ & 1); mapChr8((addr_ >> 1) & 7); }
};

// 409: retroUSB DPCMcart: 16 KiB bank = latched address, $C000 fixed to the last bank.
class Mapper409 : public LatchBoard {
public:
    Mapper409(Nes& n, common::Cart& c) : LatchBoard(n, c) { prgRam_.clear(); reset(true); }
private:
    void sync() override { mapPrg16(0x8000, addr_ & 0x0FFF); mapPrg16(0xC000, -1); mapChr8(0); }
};

// 242: Waixing 43272 / ET-113
class Mapper242 : public LatchBoard {
public:
    Mapper242(Nes& n, common::Cart& c) : LatchBoard(n, c, true) {
        prgRam_.assign(8192, 0);
        int n16 = int(c.prg.size() / 16384);
        twoChips_ = (c.prg.size() & 0x20000) && c.prg.size() > 0x20000 && (n16 & (n16 - 1));
        reset(true);
    }
private:
    void sync() override {
        int prg = (addr_ >> 2) & 0x1F;
        bool a14 = addr_ & 1, nrom = addr_ & 0x80, last = addr_ & 0x200;
        if (twoChips_) {
            int pow2 = int(cart_.prg.size() / 16384) & ~8;
            if (addr_ & 0x600) prg &= pow2 - 1;
            else prg = (prg & 7) + pow2;
        }
        mapPrgRam8(0x6000, 0, true, true);
        mapPrg16(0x8000, prg & ~int(a14));
        int hi = prg | int(a14);
        if (!nrom) hi = last ? (hi | 7) : (hi & ~7);
        mapPrg16(0xC000, hi);
        mapChr8(0);
        mirr_ = (addr_ & 2) ? Mirroring::Horizontal : Mirroring::Vertical;
    }
    bool twoChips_ = false;
};

// 533: Sachen 3014 (Dong Dong Nao II): CHR A13 = D4; $E000-$EFFF reads
// return the latch in the low nibble.
class Mapper533 : public LatchBoard {
public:
    Mapper533(Nes& n, common::Cart& c) : LatchBoard(n, c, false, true) { prgRam_.clear(); reset(true); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0xE000 && a < 0xF000) {
            v = uint8_t((cart_.prg[(0x6000 | (a & 0xFFF)) % cart_.prg.size()] & 0xF0) | (data_ >> 4));
            return true;
        }
        return LatchBoard::cpuRead(a, v);
    }
private:
    void sync() override { mapPrg32(0); mapChr8((data_ >> 4) & 1); }
};

// 553: Sachen 3013 (Dong Dong Nao 1): NROM whose $8000-$BFFF reads return $3A.
class Mapper553 : public BankedMapper {
public:
    Mapper553(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); mapPrg16(0x8000, 0); mapPrg16(0xC000, 0); mapChr8(0); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x8000 && a < 0xC000) { v = 0x3A; return true; }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t, uint8_t) override {}
};

// 218: Magic Floor: no CHR memory; CIRAM is the pattern table too. CIRAM A10
// comes from PPU A10/A11/A12/A13 depending on how the board is wired.
class Mapper218 : public BankedMapper {
public:
    Mapper218(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        prgRam_.clear();
        uint8_t f = c.header[6];
        shift_ = !(f & 8) ? ((f & 1) ? 10 : 11) : ((f & 1) ? 13 : 12);
        mapPrg16(0x8000, 0); mapPrg16(0xC000, -1);
    }
    void cpuWrite(uint16_t, uint8_t) override {}
    uint8_t ppuRead(uint16_t a) override { return nes_.ciram()[(((a >> shift_) & 1) << 10) | (a & 0x3FF)]; }
    void ppuWrite(uint16_t a, uint8_t v) override { nes_.ciram()[(((a >> shift_) & 1) << 10) | (a & 0x3FF)] = v; }
private:
    int shift_;
};

// 521: Dreamtech 01 (Korean Igo): 16 KiB bank written at $5020-$502F-ish
// ($5xxx with A5=1, A4=0), last 16 KiB fixed, CHR-RAM.
class Mapper521 : public BankedMapper {
public:
    Mapper521(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); reset(true); }
    void reset(bool hard) override { if (hard) prg_ = 0; sync(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x5000 && a < 0x6000 && (a & 0x20) && !(a & 0x10)) { prg_ = v; sync(); }
    }
private:
    void sync() { mapPrg16(0x8000, prg_); mapPrg16(0xC000, int(cart_.prg.size() / 16384) - 1); mapChr8(0); }
    uint8_t prg_ = 0;
};

// 389: Caltron 9-in-1
class Mapper389 : public BankedMapper {
public:
    Mapper389(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); reset(true); }
    void reset(bool) override { prgHi_ = chrHi_ = inner_ = 0; sync(); }
    void cpuWrite(uint16_t a, uint8_t) override {
        if (a < 0x8000) return;
        if (a < 0x9000) prgHi_ = a & 0xFF;
        else if (a < 0xA000) chrHi_ = a & 0xFF;
        else inner_ = a & 0xFF;
        sync();
    }
private:
    void sync() {
        if (chrHi_ & 2) { mapPrg16(0x8000, (prgHi_ >> 2) | ((inner_ >> 2) & 3)); mapPrg16(0xC000, (prgHi_ >> 2) | 3); }
        else mapPrg32(prgHi_ >> 3);
        mapChr8(((chrHi_ >> 1) & 0xFC) | (inner_ & 3));
        mirr_ = (prgHi_ & 1) ? Mirroring::Horizontal : Mirroring::Vertical;
    }
    uint8_t prgHi_ = 0, chrHi_ = 0, inner_ = 0;
};

// 400: retroUSB 8-BIT XMAS 2017 (UNROM-512 variant with outer banks, LEDs
// and an ILI9341 LCD as the label; the LCD is not displayed).
class Mapper400 : public BankedMapper {
public:
    Mapper400(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        prgRam_.clear();
        if (cart_.chr.size() < 32768) cart_.chr.resize(32768, 0);
        chrWritable_ = true;
        reset(true);
    }
    void reset(bool) override { reg_[0] = reg_[1] = 0; reg_[2] = 0x00; reg_[3] = 0x80; latch_ = 0; sync(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x6000 && a < 0x8000) {
            // 8 Bit Xmas 2008 writes a second APU at $7001-$7015: ignored.
            if ((a & 0x7FF) == 0) { reg_[((a >> 11) & 2) | ((a >> 11) & 1)] = v; sync(); }
        } else if (a >= 0xC000) { latch_ = v; sync(); }
        else if (a >= 0x8000) leds = v;
    }
    uint8_t leds = 0xFF;
private:
    void sync() {
        mapPrg16(0x8000, (latch_ & 7) | (reg_[2] & ~7));
        mapPrg16(0xC000, 7 | (reg_[3] & ~7));
        mapChr8(latch_ >> 5);
        mirr_ = (reg_[3] & 0x20) ? Mirroring::Horizontal : Mirroring::Vertical;
    }
    uint8_t reg_[4] = {}, latch_ = 0;
};

// 190: Magic Kid GooGoo
class Mapper190 : public BankedMapper {
public:
    Mapper190(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.assign(8192, 0); reset(true); }
    void reset(bool hard) override { if (hard) { prg_ = 0; for (auto& r : chrR_) r = 0; } sync(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        switch (a >> 12) {
        case 0x8: case 0x9: prg_ = v & 7; break;
        case 0xC: case 0xD: prg_ = (v & 7) | 8; break;
        case 0xA: case 0xB: chrR_[a & 3] = v; break;
        default: return;
        }
        sync();
    }
private:
    void sync() {
        mapPrgRam8(0x6000, 0, true, true);
        mapPrg16(0x8000, prg_); mapPrg16(0xC000, 0);
        for (int i = 0; i < 4; i++) mapChr2(uint16_t(i * 0x800), chrR_[i]);
    }
    uint8_t prg_ = 0, chrR_[4] = {};
};

// ======================================================================
// 136: Sachen 3011 (JV001 latch/adder/inverter)
// ======================================================================
class Mapper136 : public BankedMapper {
public:
    Mapper136(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); reset(true); }
    void reset(bool hard) override {
        if (hard) { output_ = 0; invert_ = 0xFF; staging_ = 0; acc_ = 0; inverter_ = 0; increase_ = false; }
        sync();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x4020 && a < 0x6000) {
            if ((a & 0x103) == 0x100) v = uint8_t((v & 0xC0) | (((acc_ & 0x0F) | ((inverter_ ^ invert_) & 0xF0)) & 0x3F));
            return true;
        }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x4020 || (a >= 0x6000 && a < 0x8000)) return;
        v &= 0x3F;
        if (a & 0x8000) output_ = uint8_t((acc_ & 0x0F) | (inverter_ & 0xF0));
        else switch (a & 0x103) {
            case 0x100: acc_ = increase_ ? uint8_t(acc_ + 1) : uint8_t((acc_ & 0xF0) | ((staging_ ^ invert_) & 0x0F)); break;
            case 0x101: invert_ = (v & 1) ? 0xFF : 0x00; break;
            case 0x102: staging_ = v & 0x0F; inverter_ = v & 0xF0; break;
            case 0x103: increase_ = v & 1; break;
        }
        sync();
    }
    // test access
    uint8_t output() const { return output_; }
private:
    void sync() { mapPrg32((output_ >> 4) & 1); mapChr8(output_ & 7); }
    uint8_t output_ = 0, invert_ = 0xFF, staging_ = 0, acc_ = 0, inverter_ = 0;
    bool increase_ = false;
};

// ======================================================================
// 178: Waixing / Education boards ($4800-$4803 registers)
// ======================================================================
class Mapper178 : public BankedMapper {
public:
    Mapper178(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        prgRam_.assign(std::max<size_t>(8192, c.prgRamSize ? c.prgRamSize : 8192), 0);
        reset(true);
    }
    void reset(bool) override { for (auto& r : reg_) r = 0; sync(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x4800 && a < 0x5000) { reg_[a & 3] = v; sync(); return; }
        if (a >= 0x6000 && a < 0x8000) BankedMapper::cpuWrite(a, v);
    }
private:
    void sync() {
        mapPrgRam8(0x6000, reg_[3], true, true);
        mapChr8(0);
        mirr_ = (reg_[0] & 1) ? Mirroring::Horizontal : Mirroring::Vertical;
        bool unrom = reg_[0] & 2, nrom128 = reg_[0] & 4;
        int prg = (reg_[1] & 7) | (reg_[2] << 3);
        mapPrg16(0x8000, prg & ~int(!nrom128 && !unrom));
        mapPrg16(0xC000, prg | int(!nrom128) | (unrom ? 6 : 0));
    }
    uint8_t reg_[4] = {};
};

// ======================================================================
// Korean karaoke boards with a microphone ADC.
//   515: Yaroze Family Noraebang (YM2413 at $6000/$6001)
//   517: Kkachi-wa Norae Chingu
// ======================================================================
class Mapper515 : public BankedMapper, public CartExtensions {
public:
    Mapper515(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); reset(true); }
    void reset(bool hard) override { if (hard) { data_ = 0; fm_.reset(); } sync(); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x6000 && a < 0x7000) {
            if ((a & 0xFFF) == 3) { v = adc_ & 0x80; adc_ = uint8_t(adc_ << 1); }
            return true;
        }
        return BankedMapper::cpuRead(a, v);
    }
    // YM2413 level: assumed to be the VRC7's (no measurement of this board is known).
    float audio() override { return float(out_) * 0.001125f; }
    void cpuCycle() override { if (++div_ == 36) { div_ = 0; out_ = fm_.sample(); } }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x6000 && a < 0x7000) { if ((a & 0xFFF) == 0) fmReg_ = v; else if ((a & 0xFFF) == 1) fm_.write(fmReg_, v); return; }
        if (a >= 0xC000 && a < 0xD000) { if ((a & 0xFFF) == 2) adc_ = uint8_t(mic_ * 64.0f); return; }
        if (a >= 0x8000) { data_ = v; sync(); }
    }
    bool hasMicrophone() const override { return true; }
    void setMicrophone(float level) override { mic_ = std::clamp(level, 0.0f, 1.0f); }
private:
    void sync() {
        int n16 = int(cart_.prg.size() / 16384);
        int bank = (data_ & 0x3F) + ((data_ & 0x80) ? n16 - 64 : 0);
        mapPrg16(0x8000, bank); mapPrg16(0xC000, n16 - 1);
        mapChr8(0);
    }
    uint8_t data_ = 0, adc_ = 0;
    float mic_ = 0;
    Opll fm_{false}; uint8_t fmReg_ = 0; int div_ = 0, out_ = 0;
};

class Mapper517 : public BankedMapper, public CartExtensions {
public:
    Mapper517(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); reset(true); }
    void reset(bool hard) override { if (hard) data_ = 0; state_ = 0; sync(); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x6000 && a < 0x7000) {
            int r = 0;
            if ((a & 0xFFF) == 0) {
                // The original NRS code falls through all three states: the
                // net effect is a countdown of the low part of the sample.
                if (adcLow_ > 0) { adcLow_--; r = 1; } else { state_ = 0; r = 0; }
            } else r = adcHigh_-- > 0 ? 0 : 1;
            v = uint8_t(r);
            return true;
        }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        if (a < 0x9000) {
            int d = int(mic_ * 63.0f);
            adcHigh_ = d >> 2;
            adcLow_ = 0x40 - adcHigh_ - ((d & 3) << 2);
            state_ = 0;
        }
        data_ = v; sync();
    }
    bool hasMicrophone() const override { return true; }
    void setMicrophone(float level) override { mic_ = std::clamp(level, 0.0f, 1.0f); }
private:
    void sync() { mapPrg16(0x8000, data_); mapPrg16(0xC000, -1); mapChr8(0); }
    uint8_t data_ = 0;
    int adcHigh_ = 0, adcLow_ = 0, state_ = 0;
    float mic_ = 0;
};

// ======================================================================
// 413: BATLAB Super Russian Roulette: 4/8 KiB banks, MMC3-like scanline
// IRQ and a serial PCM ROM (stored as the NES 2.0 misc ROM) read at
// $4800-$4FFF / $C000-$CFFF.
// ======================================================================
class Mapper413 : public BankedMapper {
public:
    Mapper413(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); reset(true); }
    void reset(bool) override {
        for (auto& r : reg_) r = 0;
        serial_ = 0; control_ = 0; counter_ = 0; reload_ = 0; enabled_ = pending_ = false; a12_ = false; m2Low_ = 0;
        sync();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if ((a >= 0x4800 && a < 0x5000) || (a >= 0xC000 && a < 0xD000)) { v = pcm(); return true; }
        if (a >= 0x5000 && a < 0x6000) { v = prgByte(1 * 4096 + (a & 0xFFF)); return true; }
        if (a >= 0xD000 && a < 0xE000) { v = prgByte(7 * 4096 + (a & 0xFFF)); return true; }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        switch (a >> 12) {
        case 0x8: reload_ = v; break;
        case 0x9: counter_ = 0; break;
        case 0xA: enabled_ = false; pending_ = false; break;
        case 0xB: enabled_ = true; break;
        case 0xC: serial_ = (serial_ << 1) | (v >> 7); break;
        case 0xD: control_ = v; break;
        default: reg_[v >> 6] = v & 0x3F; sync(); break;
        }
    }
    void cpuCycle() override { if (!a12_ && m2Low_ < 255) m2Low_++; }
    void ppuAddress(uint16_t addr) override {
        bool a12 = addr & 0x1000;
        if (a12 && !a12_ && m2Low_ >= 3) {
            counter_ = counter_ ? uint8_t(counter_ - 1) : reload_;
            if (!counter_ && enabled_) pending_ = true;
        }
        if (!a12) { if (a12_) m2Low_ = 0; }
        a12_ = a12;
    }
    bool irq() const override { return pending_; }
private:
    uint8_t prgByte(size_t off) const { return cart_.prg[off % cart_.prg.size()]; }
    uint8_t pcm() {
        if (cart_.misc.empty()) return 0;
        size_t n = cart_.misc.size();
        uint8_t v = cart_.misc[serial_ % n];
        if (control_ & 2) serial_++;
        return v;
    }
    void sync() {
        mapPrg8(0x6000, reg_[0]);
        mapPrg8(0x8000, reg_[1]);
        mapPrg8(0xA000, reg_[2]);
        mapPrg8(0xE000, 4);
        mapChr4(0x0000, reg_[3]);
        mapChr4(0x1000, 0xFD);
    }
    uint8_t reg_[4] = {};
    uint32_t serial_ = 0;
    uint8_t control_ = 0, counter_ = 0, reload_ = 0, m2Low_ = 0;
    bool enabled_ = false, pending_ = false, a12_ = false;
};

// ======================================================================
// 355: 3D-BLOCK. NROM-256 + CHR-RAM; a PIC16C54 watches CPU A4-A14 and
// raises /IRQ. Its 512-word program is the NES 2.0 misc ROM (1 KiB, LE).
// The PIC runs from M2: one instruction cycle per 4 CPU cycles.
// ======================================================================
class Pic16C54 {
public:
    void load(const std::vector<uint8_t>& image) {
        for (int i = 0; i < 512; i++) {
            size_t lo = size_t(i) * 2, hi = lo + 1;
            rom_[i] = uint16_t(((hi < image.size() ? image[hi] : 0) << 8) | (lo < image.size() ? image[lo] : 0)) & 0xFFF;
        }
    }
    void reset() {
        pc_ = 0x1FF; status_ = 0x18; option_ = 0x3F; trisA_ = 0x0F; trisB_ = 0xFF;
        skip_ = false; busy_ = 0; sleeping_ = false; inhibit_ = 0; prescaler_ = 0;
    }
    uint8_t portAIn = 0x0F, portBIn = 0xFF;      // pin levels driven by the board
    // Port A pins as seen from outside: inputs (TRIS=1) float high.
    uint8_t portAOut() const { return uint8_t(((latA_ & ~trisA_) | trisA_) & 0x0F); }
    // One instruction cycle (4 oscillator clocks).
    void step() {
        if (sleeping_) return;
        tickTimer();
        if (busy_) { busy_--; return; }                  // 2nd cycle of GOTO/CALL/RETLW/skip/PCL write
        uint16_t op = rom_[pc_ & 0x1FF];
        pc_ = uint16_t((pc_ & 0x600) | ((pc_ + 1) & 0x1FF));
        if (skip_) { skip_ = false; return; }            // skipped instruction executes as a NOP
        exec(op);
    }
private:
    uint8_t rd(int f) {
        f &= 0x1F;
        if (f == 0) { f = fsr_ & 0x1F; if (f == 0) return 0; }
        switch (f) {
        case 1: return tmr0_;
        case 2: return uint8_t(pc_);
        case 3: return status_;
        case 4: return uint8_t(fsr_ | 0xE0);
        case 5: return uint8_t(((latA_ & ~trisA_) | (portAIn & trisA_)) & 0x0F);
        case 6: return uint8_t((latB_ & ~trisB_) | (portBIn & trisB_));
        default: return ram_[f];
        }
    }
    void wr(int f, uint8_t v) {
        f &= 0x1F;
        if (f == 0) { f = fsr_ & 0x1F; if (f == 0) return; }
        switch (f) {
        case 1: tmr0_ = v; inhibit_ = 2; break;
        case 2: pc_ = uint16_t(((status_ & 0x60) << 4) | v); busy_ = 1; break;
        case 3: status_ = uint8_t((status_ & 0x18) | (v & 0xE7)); break;
        case 4: fsr_ = v; break;
        case 5: latA_ = v & 0x0F; break;
        case 6: latB_ = v; break;
        default: ram_[f] = v; break;
        }
    }
    void setZ(uint8_t r) { status_ = uint8_t((status_ & ~4) | (r ? 0 : 4)); }
    void setC(bool c) { status_ = uint8_t((status_ & ~1) | (c ? 1 : 0)); }
    void setDC(bool c) { status_ = uint8_t((status_ & ~2) | (c ? 2 : 0)); }
    void store(int f, bool d, uint8_t r) { if (d) wr(f, r); else w_ = r; }
    void tickTimer() {
        if (option_ & 0x20) return;                      // T0CS=1: T0CKI pin (not connected)
        if (inhibit_) { inhibit_--; return; }
        if (!(option_ & 0x08)) {                         // prescaler assigned to TMR0
            if (++prescaler_ < (2 << (option_ & 7))) return;
            prescaler_ = 0;
        }
        tmr0_++;
    }
    void exec(uint16_t op) {
        const int f = op & 0x1F;
        const bool d = op & 0x20;
        const int b = (op >> 5) & 7;
        const uint8_t k = op & 0xFF;
        switch (op >> 8) {
        case 0x0:
            if (op == 0x002) option_ = w_;                                       // OPTION
            else if (op == 0x003) sleeping_ = true;                              // SLEEP
            else if (op == 0x004) status_ |= 0x18;                               // CLRWDT
            else if (op == 0x005) trisA_ = w_ & 0x0F;                            // TRIS 5
            else if (op == 0x006) trisB_ = w_;                                   // TRIS 6
            else if ((op & 0xFE0) == 0x020) wr(f, w_);                           // MOVWF
            else if (op == 0x040) { w_ = 0; setZ(0); }                           // CLRW
            else if ((op & 0xFE0) == 0x060) { wr(f, 0); setZ(0); }               // CLRF
            else if ((op & 0xFC0) == 0x080) {                                    // SUBWF
                uint8_t x = rd(f); int r = x - w_;
                setC(r >= 0); setDC((x & 0xF) >= (w_ & 0xF)); setZ(uint8_t(r)); store(f, d, uint8_t(r));
            } else if ((op & 0xFC0) == 0x0C0) { uint8_t r = uint8_t(rd(f) - 1); setZ(r); store(f, d, r); }  // DECF
            return;
        case 0x1: {
            uint8_t x = rd(f), r = 0;
            switch ((op >> 6) & 3) {
            case 0: r = x | w_; break;                                            // IORWF
            case 1: r = x & w_; break;                                            // ANDWF
            case 2: r = x ^ w_; break;                                            // XORWF
            case 3: { int s = x + w_; setC(s > 0xFF); setDC((x & 0xF) + (w_ & 0xF) > 0xF); r = uint8_t(s); break; } // ADDWF
            }
            setZ(r); store(f, d, r);
            return;
        }
        case 0x2: {
            uint8_t x = rd(f);
            switch ((op >> 6) & 3) {
            case 0: setZ(x); store(f, d, x); break;                                              // MOVF
            case 1: { uint8_t r = uint8_t(~x); setZ(r); store(f, d, r); break; }                 // COMF
            case 2: { uint8_t r = uint8_t(x + 1); setZ(r); store(f, d, r); break; }              // INCF
            case 3: { uint8_t r = uint8_t(x - 1); store(f, d, r); if (!r) skip_ = true; break; } // DECFSZ
            }
            return;
        }
        case 0x3: {
            uint8_t x = rd(f);
            switch ((op >> 6) & 3) {
            case 0: { uint8_t r = uint8_t((x >> 1) | ((status_ & 1) << 7)); setC(x & 1); store(f, d, r); break; }   // RRF
            case 1: { uint8_t r = uint8_t((x << 1) | (status_ & 1)); setC(x & 0x80); store(f, d, r); break; }        // RLF
            case 2: store(f, d, uint8_t((x << 4) | (x >> 4))); break;                                                // SWAPF
            case 3: { uint8_t r = uint8_t(x + 1); store(f, d, r); if (!r) skip_ = true; break; }                    // INCFSZ
            }
            return;
        }
        case 0x4: wr(f, uint8_t(rd(f) & ~(1 << b))); return;                                    // BCF
        case 0x5: wr(f, uint8_t(rd(f) | (1 << b))); return;                                     // BSF
        case 0x6: if (!(rd(f) & (1 << b))) skip_ = true; return;                                // BTFSC
        case 0x7: if (rd(f) & (1 << b)) skip_ = true; return;                                   // BTFSS
        case 0x8: w_ = k; pc_ = stack_[0]; stack_[0] = stack_[1]; busy_ = 1; return;            // RETLW
        case 0x9: stack_[1] = stack_[0]; stack_[0] = pc_;                                        // CALL
                  pc_ = uint16_t(((status_ & 0x60) << 4) | k); busy_ = 1; return;
        case 0xA: case 0xB: pc_ = uint16_t(((status_ & 0x60) << 4) | (op & 0x1FF)); busy_ = 1; return; // GOTO
        case 0xC: w_ = k; return;                                                                // MOVLW
        case 0xD: w_ |= k; setZ(w_); return;                                                     // IORLW
        case 0xE: w_ &= k; setZ(w_); return;                                                     // ANDLW
        case 0xF: w_ ^= k; setZ(w_); return;                                                     // XORLW
        }
    }
    uint16_t rom_[512] = {};
    uint16_t pc_ = 0x1FF, stack_[2] = {};
    uint8_t w_ = 0, status_ = 0x18, fsr_ = 0, option_ = 0x3F, tmr0_ = 0, latA_ = 0, latB_ = 0, trisA_ = 0x0F, trisB_ = 0xFF;
    uint8_t ram_[32] = {};
    int busy_ = 0, inhibit_ = 0, prescaler_ = 0;
    bool skip_ = false, sleeping_ = false;
};

class Mapper355 : public BankedMapper {
public:
    Mapper355(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        prgRam_.clear();
        havePic_ = c.misc.size() >= 1024;
        if (havePic_) pic_.load(c.misc);
        mapPrg32(0); mapChr8(0);
        reset(true);
    }
    void reset(bool) override { pic_.reset(); div_ = 0; }
    bool cpuRead(uint16_t a, uint8_t& v) override { addr_ = a; return BankedMapper::cpuRead(a, v); }
    void cpuWrite(uint16_t a, uint8_t) override { addr_ = a; }
    void cpuCycle() override {
        if (!havePic_) return;
        // The 2A03 bus address of this cycle is only known for cart-space
        // accesses ($4020+): sample what the mapper saw last.
        if (++div_ < 4) return;
        div_ = 0;
        uint16_t a = addr_;
        pic_.portAIn = uint8_t(1 | ((a & 0x40) ? 2 : 0) | ((a & 0x20) ? 4 : 0) | ((a & 0x10) ? 8 : 0));
        pic_.portBIn = uint8_t(((a & 0x1000) ? 1 : 0) | ((a & 0x80) ? 2 : 0) | ((a & 0x400) ? 4 : 0) | ((a & 0x800) ? 8 : 0) |
                               ((a & 0x200) ? 16 : 0) | ((a & 0x100) ? 32 : 0) | ((a & 0x2000) ? 64 : 0) | ((a & 0x4000) ? 128 : 0));
        pic_.step();
    }
    bool irq() const override { return havePic_ && !(pic_.portAOut() & 1); }
    void cpuAddress(uint16_t a) { addr_ = a; }
private:
    Pic16C54 pic_;
    bool havePic_ = false;
    uint16_t addr_ = 0;
    int div_ = 0;
};

// ======================================================================
// 547: Konami QTa adapter (VRC5) with Kanji ROM. NES 2.0 layout: PRG =
// 128 KiB adapter ROM + 512 KiB cartridge ROM; CHR = 128 KiB Kanji mask ROM;
// PRG-RAM = 8 KiB battery (cartridge) + 8 KiB (adapter); 8 KiB CHR-RAM.
// ======================================================================
class Mapper547 : public BankedMapper {
public:
    Mapper547(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        kanji_ = c.chr;                 // 1bpp glyph ROM
        chrRam_.assign(8192, 0);
        sram_.assign(8192, 0);          // cartridge, battery backed
        wram_.assign(8192, 0);          // adapter
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) { std::memset(reg_, 0, sizeof reg_); counter_ = 0; pending_ = false; qt_ = 0; std::memset(qtram_, 0, sizeof qtram_); }
        sync();
    }
    std::vector<uint8_t>* saveRam() override { return &sram_; }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x6000 && a < 0x8000) { v = ramAt(a); return true; }
        if (a == 0xDC00 || a == 0xDD00) { v = translate(a == 0xDC00); return true; }
        if (a >= 0x8000) {
            int slot = (a - 0x8000) >> 13;
            int bank = slot == 3 ? 0x4F : prgBank(reg_[2 + slot]);
            v = cart_.prg[(size_t(bank) * 8192 + (a & 0x1FFF)) % cart_.prg.size()];
            return true;
        }
        return false;
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x6000 && a < 0x8000) { ramAt(a) = v; return; }
        if (a < 0xD000 || a >= 0xE000) return;
        int r = (a >> 8) & 0x0F;
        reg_[r] = v;
        if (r == 8) {
            if (reg_[9] & 1) reg_[9] |= 2; else reg_[9] &= ~2;
            pending_ = false;
        } else if (r == 9) {
            if (reg_[9] & 2) counter_ = uint16_t(reg_[6] | (reg_[7] << 8));
            pending_ = false;
        }
        sync();
    }
    void cpuCycle() override {
        if ((reg_[9] & 2) && ++counter_ == 0) { pending_ = true; counter_ = uint16_t(reg_[6] | (reg_[7] << 8)); }
    }
    bool irq() const override { return pending_; }
    uint8_t ppuRead(uint16_t addr) override {
        if (addr >= 0x2000) {
            uint16_t off = addr & 0x3FF;
            int page = ntPage(addr);
            if (off < 0x3C0) qt_ = qtram_[page * 1024 + off];
            return nes_.ciram()[page * 1024 + off];
        }
        int dot = nes_.ppuDot();
        bool sprite = dot >= 257 && dot <= 320;
        if (qt_ & 0x40 && !sprite) {
            if (addr & 8) return (qt_ & 0x80) ? 0xFF : 0x00;
            uint32_t full = (uint32_t(qt_ & 0x3F) << 12) | (addr & 0xFFF);
            if (kanji_.size() == 128 * 1024) full = ((full & 7) << 1) | ((full & 0x10) >> 4) | ((full & 0x3FFE0) >> 1);
            return kanji_.empty() ? 0 : kanji_[full % kanji_.size()];
        }
        if (!sprite && addr < 0x2000) return chrRam_[((qt_ & 1) << 12) | (addr & 0xFFF)];
        return chrRam_[(((addr & 0x1000) ? 1 : (reg_[5] & 1)) << 12) | (addr & 0xFFF)];
    }
    void ppuWrite(uint16_t addr, uint8_t v) override {
        if (addr >= 0x2000) {
            int page = ntPage(addr);
            if (reg_[10] & 1) qtram_[page * 1024 + (addr & 0x3FF)] = v;
            else nes_.ciram()[page * 1024 + (addr & 0x3FF)] = v;
            return;
        }
        chrRam_[(((addr & 0x1000) ? 1 : (reg_[5] & 1)) << 12) | (addr & 0xFFF)] = v;
    }
private:
    int ntPage(uint16_t addr) const { int b = (addr >> 10) & 3; return ((reg_[10] & 2) ? (b >> 1) : b) & 1; }
    static int prgBank(uint8_t r) { return (r & 0x40) ? (r & 0x3F) + 0x10 : (r & 0x0F); }
    uint8_t& ramAt(uint16_t a) {
        uint8_t r = reg_[(a >> 12) & 1];
        int bank = (r & 1) | ((r >> 2) & 2);       // bit 3 = chip select (1 = adapter)
        std::vector<uint8_t>& m = (bank & 2) ? wram_ : sram_;
        return m[(size_t(bank & 1) << 12) | (a & 0xFFF)];
    }
    uint8_t translate(bool tile) const {
        static const uint8_t pageTable[0x24] = {0x0, 0x0, 0x2, 0x2, 0x1, 0x1, 0x4, 0x5, 0x6, 0x7, 0x8, 0x9,
                                                0xA, 0xB, 0xC, 0xD, 0xE, 0xF, 0x0, 0x1, 0x2, 0x3, 0x4, 0x5,
                                                0x6, 0x7, 0x8, 0x9, 0xA, 0xB, 0xC, 0xD, 0xE, 0xF, 0xD, 0xD};
        uint8_t row = uint8_t(reg_[13] - 0x20), col = uint8_t(reg_[12] - 0x20);
        if (row >= 0x60 || col >= 0x60) return 0;
        uint16_t code = uint16_t((col % 32) + (row % 16) * 32 + (col / 32) * 512 + (row / 16) * 1536);
        uint16_t glyph = uint16_t((code & 0xFF) | (pageTable[code >> 8] << 8));
        uint32_t t = uint32_t(glyph) * 4;
        if (tile) return uint8_t((t & 0xFF) | (reg_[11] & 3));
        return uint8_t((t >> 8) | ((reg_[11] & 4) ? 0x80 : 0) | 0x40);
    }
    void sync() { mirr_ = (reg_[10] & 2) ? Mirroring::Horizontal : Mirroring::Vertical; }
    std::vector<uint8_t> kanji_, chrRam_, sram_, wram_;
    uint8_t reg_[16] = {}, qtram_[2048] = {}, qt_ = 0;
    uint16_t counter_ = 0;
    bool pending_ = false;
};

} // namespace

// Factory for this file's discrete/special boards (MMC3-based and other
// ASIC boards are in mappers_more2.cpp).
std::unique_ptr<Mapper> makeMoreMapper(Nes& nes, common::Cart& c) {
    switch (c.mapper) {
    case 62: return std::make_unique<Mapper62>(nes, c);
    case 136: return std::make_unique<Mapper136>(nes, c);
    case 178: return std::make_unique<Mapper178>(nes, c);
    case 190: return std::make_unique<Mapper190>(nes, c);
    case 216: return std::make_unique<Mapper216>(nes, c);
    case 218: return std::make_unique<Mapper218>(nes, c);
    case 242: return std::make_unique<Mapper242>(nes, c);
    case 290: return std::make_unique<Mapper290>(nes, c);
    case 355: return std::make_unique<Mapper355>(nes, c);
    case 389: return std::make_unique<Mapper389>(nes, c);
    case 400: return std::make_unique<Mapper400>(nes, c);
    case 409: return std::make_unique<Mapper409>(nes, c);
    case 413: return std::make_unique<Mapper413>(nes, c);
    case 515: return std::make_unique<Mapper515>(nes, c);
    case 517: return std::make_unique<Mapper517>(nes, c);
    case 521: return std::make_unique<Mapper521>(nes, c);
    case 533: return std::make_unique<Mapper533>(nes, c);
    case 547: return std::make_unique<Mapper547>(nes, c);
    case 553: return std::make_unique<Mapper553>(nes, c);
    default: return nullptr;
    }
}

} // namespace fast
