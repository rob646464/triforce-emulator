// More cartridge boards, part 2: MMC3-based boards and boards with their
// own multi-mode ASICs. See mappers_more.cpp for the references used.
#include <algorithm>
#include <cstring>

#include "mappers.h"
#include "mappers_api.h"

namespace fast {

using common::Mirroring;

namespace {

const Mirroring kVHAB[4] = {Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleA, Mirroring::SingleB};

// ======================================================================
// Simple AMD/Macronix-style flash command decoder for boards that save to
// their PRG flash. Program clears bits (AND), erase sets a sector to $FF.
// ======================================================================
struct FlashChip {
    uint8_t maker = 0, model = 0;
    uint32_t magic1 = 0x5555, magic2 = 0x2AAA, sectorSize = 65536;
    int state = 0, timeout = 0;
    bool dirty = false;
    bool idMode() const { return state == 0x90; }
    // `cmdAddr`: the address bits the chip sees (for command recognition);
    // `off`: the byte offset in `mem` that the access targets.
    void write(std::vector<uint8_t>& mem, uint32_t cmdAddr, size_t off, uint8_t v) {
        switch (state) {
        default: if (cmdAddr == magic1 && v == 0xAA) state = 1; else state = 0; break;
        case 1: state = (cmdAddr == magic2 && v == 0x55) ? 2 : 0; break;
        case 2: state = cmdAddr == magic1 ? v : 0; if (state != 0x80 && state != 0x90 && state != 0xA0) state = 0; break;
        case 0x80: state = (cmdAddr == magic1 && v == 0xAA) ? 0x81 : 0; break;
        case 0x81: state = (cmdAddr == magic2 && v == 0x55) ? 0x82 : 0; break;
        case 0x82:
            if (v == 0x30) {
                size_t base = (off % mem.size()) & ~size_t(sectorSize - 1);
                std::fill(mem.begin() + long(base), mem.begin() + long(std::min(mem.size(), base + sectorSize)), 0xFF);
                timeout = int(sectorSize); dirty = true;
            } else if (v == 0x10 && cmdAddr == magic1) {
                std::fill(mem.begin(), mem.end(), 0xFF);
                timeout = int(std::min<size_t>(mem.size(), 1 << 20)); dirty = true;
            }
            state = 0;
            break;
        case 0x90: if (v == 0xF0) state = 0; break;
        case 0xA0:
            mem[off % mem.size()] &= v; dirty = true;
            state = 0;
            break;
        }
    }
    // Returns true and sets v when the chip is not in read-array mode.
    bool read(uint32_t cmdAddr, uint8_t data, uint8_t& v) const {
        if (state == 0x90) { v = (cmdAddr & 1) ? model : maker; return true; }
        if (timeout) { v = uint8_t((data ^ ((timeout & 1) ? 0x40 : 0)) & ~0x88); return true; }
        return false;
    }
    void cycle() { if (timeout && !--timeout) state = 0; }
};

// ======================================================================
// 45: GA23C / TC3294 multicart (MMC3 clone + four outer registers at $6000)
// ======================================================================
class Mapper45 : public Mmc3 {
public:
    Mapper45(Nes& n, common::Cart& c) : Mmc3(n, c) {
        clone_ = true;
        chrBanked_ = !c.chrRam || c.chrRamSize > 8192;
        reset(true);
    }
    void reset(bool hard) override { idx_ = 0; reg_[0] = 0; reg_[1] = 0; reg_[2] = 0x0F; reg_[3] = 0; Mmc3::reset(hard); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x6000 && a < 0x8000) {
            if (ramCtl_ & 0x40) return;                   // write protect also blocks the registers
            BankedMapper::cpuWrite(a, v);
            if (!(reg_[3] & 0x40)) { reg_[idx_++ & 3] = v; update(); }
            return;
        }
        Mmc3::cpuWrite(a, v);
    }
protected:
    void prgMap(uint16_t addr, int bank, int) override {
        int and_ = ~reg_[3] & 0x3F, or_ = reg_[1] | ((reg_[2] << 2) & 0x300);
        mapPrg8(addr, (bank & and_) | (or_ & ~and_));
    }
    void chrMap(uint16_t addr, int bank) override {
        if (!chrBanked_) { mapChr1(addr, (addr >> 10) & 7); return; }
        int and_ = 0xFF >> (~reg_[2] & 0x0F), or_ = reg_[0] | ((reg_[2] << 4) & 0xF00);
        mapChr1(addr, (bank & and_) | (or_ & ~and_));
    }
private:
    uint8_t idx_ = 0, reg_[4] = {0, 0, 0x0F, 0};
    bool chrBanked_ = true;
};

// ======================================================================
// 215: Sugar Softec / Realtec 823x (MMC3 with scrambled registers)
// ======================================================================
class Mapper215 : public Mmc3 {
public:
    Mapper215(Nes& n, common::Cart& c) : Mmc3(n, c) {
        clone_ = true;
        sub1_ = c.submapper == 1 || (!c.nes2 && c.prg.size() >= 2048 * 1024);
        reset(true);
    }
    void reset(bool) override {
        std::memset(reg_, 0, sizeof reg_);
        reg_[1] = 0xFF; reg_[2] = 7; reg_[7] = 4;
        Mmc3::reset(true);
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x5000 && a < 0x6000) {
            static const uint8_t lut[8][8] = {
                {0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 3, 0}, {0, 0, 0, 0, 3, 4, 0, 0}, {0, 0, 0, 1, 0, 4, 5, 0},
                {0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 1, 2, 4, 15, 0}};
            v = uint8_t((v & 0xF0) | (lut[reg_[2] & 7][a & 7] & 0x0F));
            return true;
        }
        return Mmc3::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x5000 && a < 0x6000) { reg_[a & 7] = v; update(); return; }
        if (a < 0x8000) { Mmc3::cpuWrite(a, v); return; }
        static const uint16_t addrLut[8][8] = {
            {0x8000, 0x8001, 0xA000, 0xA001, 0xC000, 0xC001, 0xE000, 0xE001}, {0xA001, 0xA000, 0x8000, 0xC000, 0x8001, 0xC001, 0xE000, 0xE001},
            {0x8000, 0x8001, 0xA000, 0xA001, 0xC000, 0xC001, 0xE000, 0xE001}, {0xC001, 0x8000, 0x8001, 0xA000, 0xA001, 0xE001, 0xE000, 0xC000},
            {0xA001, 0x8001, 0x8000, 0xC000, 0xA000, 0xC001, 0xE000, 0xE001}, {0x8000, 0x8001, 0xA000, 0xA001, 0xC000, 0xC001, 0xE000, 0xE001},
            {0x8000, 0x8001, 0xA000, 0xA001, 0xC000, 0xC001, 0xE000, 0xE001}, {0x8000, 0x8001, 0xA000, 0xA001, 0xC000, 0xC001, 0xE000, 0xE001}};
        static const uint8_t dataLut[8][8] = {
            {0, 1, 2, 3, 4, 5, 6, 7}, {0, 2, 6, 1, 7, 3, 4, 5}, {0, 5, 4, 1, 7, 2, 6, 3}, {0, 6, 3, 7, 5, 2, 4, 1},
            {0, 2, 5, 3, 6, 1, 7, 4}, {0, 1, 2, 3, 4, 5, 6, 7}, {0, 1, 2, 3, 4, 5, 6, 7}, {0, 1, 2, 3, 4, 5, 6, 7}};
        int m = reg_[7] & 7;
        uint16_t t = addrLut[m][((a >> 12) & 6) | (a & 1)];
        if (t == 0x8000) v = uint8_t((v & 0xC0) | dataLut[m][v & 7]);
        regWrite(t, v);
    }
protected:
    void prgMap(uint16_t addr, int bank, int) override {
        int and_ = (reg_[0] & 0x40) ? 0x0F : 0x1F;
        int or_ = (reg_[1] & 0x10) | ((reg_[1] << 5) & 0x60) | ((reg_[1] << 4) & 0x80);
        if (reg_[0] & 0x80) {
            and_ >>= 1; or_ >>= 1;
            int p = (reg_[0] & 0x0F & and_) | (or_ & ~and_);
            bool hi = addr >= 0xC000;
            int b16 = (reg_[0] & 0x20) ? (hi ? p | 1 : p & ~1) : p;
            mapPrg8(addr, b16 * 2 + ((addr >> 13) & 1));
            return;
        }
        mapPrg8(addr, (bank & and_) | (or_ & ~and_));
    }
    void chrMap(uint16_t addr, int bank) override {
        int and_ = (reg_[0] & 0x40) ? 0x7F : 0xFF;
        int or_ = ((reg_[1] << 2) & 0x80) | ((reg_[1] << (sub1_ ? 7 : 6)) & 0x700);
        mapChr1(addr, (bank & and_) | (or_ & ~and_));
    }
private:
    uint8_t reg_[8] = {};
    bool sub1_ = false;
};

// 250: Nitra (MMC3 clone; register select = A10, value = A0-A7)
class Mapper250 : public Mmc3 {
public:
    Mapper250(Nes& n, common::Cart& c) : Mmc3(n, c) { clone_ = true; reset(true); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { Mmc3::cpuWrite(a, v); return; }
        regWrite(uint16_t((a & 0xE000) | ((a >> 10) & 1)), uint8_t(a & 0xFF));
    }
};

// 262: Sachen SHERO (Street Heroes): four-screen, CHR A8 per 2 KiB pair, CHR-RAM switch
class Mapper262 : public Mmc3 {
public:
    Mapper262(Nes& n, common::Cart& c) : Mmc3(n, c) {
        clone_ = true;
        chrRam_.assign(8192, 0);
        mirr_ = Mirroring::FourScreen;
        reset(true);
    }
    void reset(bool hard) override { if (hard) reg_ = 0; Mmc3::reset(hard); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x4020 && a < 0x5000 && (a & 0x100)) { v = dip_; return true; }
        return Mmc3::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x4020 && a < 0x6000) {
            if (a & 0x100) { reg_ = uint8_t((v & ~3) | ((v << 1) & 2) | ((v >> 1) & 1)); update(); }
            return;
        }
        Mmc3::cpuWrite(a, v);
    }
    uint8_t ppuRead(uint16_t a) override {
        if (a < 0x2000 && (reg_ & 0x40)) return chrRam_[a];
        return Mmc3::ppuRead(a);
    }
    void ppuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x2000) { if (reg_ & 0x40) chrRam_[a] = v; return; }
        Mmc3::ppuWrite(a, v);
    }
protected:
    void chrMap(uint16_t addr, int bank) override {
        int slot = (addr >> 10) & 7;
        mapChr1(addr, bank | (((reg_ << 5) << (slot >> 1)) & 0x100));
    }
    void mirrorMap() override { mirr_ = Mirroring::FourScreen; }
private:
    std::vector<uint8_t> chrRam_;
    uint8_t reg_ = 0, dip_ = 0;
};

// 516: Brilliant Com Cocoma Pack (outer bank latched from A0-A3 when A4=1)
class Mapper516 : public Mmc3 {
public:
    Mapper516(Nes& n, common::Cart& c) : Mmc3(n, c) { clone_ = true; reset(true); }
    void reset(bool hard) override { if (hard) outer_ = 0; Mmc3::reset(hard); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x8000 && (a & 0x10)) { outer_ = a & 0x0F; update(); }
        Mmc3::cpuWrite(a, v);
    }
protected:
    void prgMap(uint16_t addr, int bank, int) override { mapPrg8(addr, (bank & 0x0F) | ((outer_ & 3) << 4)); }
    void chrMap(uint16_t addr, int bank) override { mapChr1(addr, (bank & 0x7F) | ((outer_ & 0x0C) << 5)); }
private:
    uint8_t outer_ = 0;
};

// 512: Zhongguo Daheng (Sachen?): $4100 register selects CHR-RAM and VRAM nametables
class Mapper512 : public Mmc3 {
public:
    Mapper512(Nes& n, common::Cart& c) : Mmc3(n, c) {
        clone_ = true;
        chrRam_.assign(8192, 0);
        if (prgRam_.empty()) prgRam_.assign(8192, 0);
        reset(true);
    }
    void reset(bool hard) override { reg_ = 0; Mmc3::reset(hard); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x4020 && a < 0x5000) { if (a & 0x100) { reg_ = v & 3; update(); } return; }
        Mmc3::cpuWrite(a, v);
    }
    uint8_t ppuRead(uint16_t a) override {
        if (a < 0x2000) return (reg_ & 2) ? chrRam_[(size_t(chrBankAt(a >> 10) & 3) << 10) | (a & 0x3FF)] : Mmc3::ppuRead(a);
        if (reg_ == 1) return chrRam_[0x1000 | (a & 0xFFF)];
        return Mmc3::ppuRead(a);
    }
    void ppuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x2000) { if (reg_ & 2) chrRam_[(size_t(chrBankAt(a >> 10) & 3) << 10) | (a & 0x3FF)] = v; return; }
        if (reg_ == 1) { chrRam_[0x1000 | (a & 0xFFF)] = v; return; }
        Mmc3::ppuWrite(a, v);
    }
private:
    std::vector<uint8_t> chrRam_;
    uint8_t reg_ = 0;
};

// ======================================================================
// 534: ING003C / NC5xx (MMC3 clone with NROM/UNROM/ANROM/CNROM modes)
// ======================================================================
class Mapper534 : public Mmc3 {
public:
    Mapper534(Nes& n, common::Cart& c) : Mmc3(n, c) { clone_ = true; reset(true); }
    void reset(bool) override { std::memset(reg_, 0, sizeof reg_); Mmc3::reset(true); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x8000 && (reg_[1] & 1)) a = uint16_t(a & ~1);        // A0 replaced by the SL0 pad (open)
        return Mmc3::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x6000 && a < 0x8000) {
            if (ramCtl_ & 0x40) return;
            BankedMapper::cpuWrite(a, v);
            if ((a & 3) == 2) {
                int mask = 0xFF & ~((reg_[2] & 0x80) ? 0xF0 : 0) & ~((reg_[2] >> 3) & 0x0E);
                reg_[2] = uint8_t((reg_[2] & ~mask) | (v & mask));
                update();
            } else if (!(reg_[3] & 0x80)) { reg_[a & 3] = v; update(); }
            return;
        }
        if (a < 0x8000) return;
        if (reg_[3] & 0x08) a |= 1;
        if ((reg_[3] & 0x09) == 0x09) a = uint16_t(0x8000 | (a & 1));
        if ((a & 0xE000) == 0xC000) v ^= 0xFF;            // inverted scanline counter latch
        regWrite(a, v);
    }
protected:
    void prgMap(uint16_t addr, int, int) override {
        int slot = (addr - 0x8000) >> 13;
        int and_ = (reg_[0] & 0x40) ? 0x0F : 0x1F;
        int or_ = (((reg_[0] << 4) & 0x70) | (((reg_[0] ^ 0x20) << 3) & 0x180)) & ~and_;
        int s = cart_.submapper;
        if (s == 1) or_ = (or_ & 0x7F) | ((or_ >> 1) & 0x80);
        if (s == 2) or_ = (or_ & 0x7F) | ((reg_[1] << 5) & 0x80);
        if (s == 3 && (reg_[0] & 4)) { and_ &= ~2; or_ |= (reg_[0] & 0x20) ? 0 : 2; }
        int sel = (reg_[3] & 0x0D) == 0x0D ? 2 : (reg_[3] & 1) ? 0 : 3;
        int val = prgBankAt(slot & sel);
        if (reg_[3] & 0x08) switch (reg_[3] & 3) {
            case 0: val = (val & 3) | ((val << 1) & ~3); break;
            case 1: val = (slot & 3) | ((val << 1) & ~1); break;
            case 2: val = (val & 3) | ((val << 2) & ~3); break;
            case 3: val = (slot & 3) | ((val << 2) & ~3); break;
        } else if (reg_[3] & 1) {
            val = (slot & 1) | (val & ~1);
            if (reg_[3] & 2) val = (slot & 2) | (val & ~2);
        }
        mapPrg8(addr, (val & and_) | (or_ & ~and_));
    }
    void chrMap(uint16_t addr, int bank) override {
        int and_ = (reg_[0] & 0x80) ? 0x7F : 0xFF;
        int or_ = ((((reg_[0] ^ 0x20) << 4) & 0x380) | ((reg_[0] << 8) & 0x400)) & ~and_;
        if (cart_.submapper == 3 && (reg_[0] & 4)) { and_ &= ~0x10; or_ |= (reg_[0] & 0x20) ? 0 : 0x10; }
        if (reg_[3] & 0x10) {
            int b8 = (reg_[2] & (and_ >> 3)) | ((or_ & ~and_) >> 3);
            mapChr1(addr, b8 * 8 + ((addr >> 10) & 7));
        } else mapChr1(addr, (bank & and_) | or_);
    }
    void mirrorMap() override {
        if (reg_[3] & 0x20) mirr_ = (r_[6] & 0x10) ? Mirroring::SingleB : Mirroring::SingleA;
        else if (reg_[1] & 2) mirr_ = kVHAB[mirrReg_ & 3];
        else Mmc3::mirrorMap();
    }
private:
    uint8_t reg_[4] = {};
};

// ======================================================================
// 555: Nintendo Campus Challenge 1991 (MMC3 + NES-EVENT style timer)
// ======================================================================
class Mapper555 : public Mmc3, public CartExtensions {
public:
    Mapper555(Nes& n, common::Cart& c) : Mmc3(n, c) {
        prgRam_.assign(16384, 0);
        chrRam_.assign(8192, 0);
        reset(true);
    }
    void reset(bool) override { reg_[0] = reg_[1] = 0; counter_ = 0; expired_ = false; Mmc3::reset(true); }
    std::vector<uint8_t>* saveRam() override { return nullptr; }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x5000 && a < 0x6000) {
            if (a & 0x800) v = uint8_t((expired_ ? 0x80 : 0) | 0x5C);
            else v = prgRam_[0x2000 | (a & 0x7FF)];
            return true;
        }
        return Mmc3::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x5000 && a < 0x6000) {
            if (a & 0x800) { reg_[(a >> 10) & 1] = v; update(); }
            else prgRam_[0x2000 | (a & 0x7FF)] = v;
            return;
        }
        Mmc3::cpuWrite(a, v);
    }
    void cpuCycle() override {
        Mmc3::cpuCycle();
        if (!(reg_[0] & 8)) { counter_ = 0; expired_ = false; }
        else if (++counter_ == target()) expired_ = true;
    }
    uint8_t ppuRead(uint16_t a) override {
        if (a < 0x2000 && tqrom()) { int b = chrBankAt(a >> 10); if (b & 0x40) return chrRam_[(size_t(b & 7) << 10) | (a & 0x3FF)]; }
        return Mmc3::ppuRead(a);
    }
    void ppuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x2000) { if (tqrom()) { int b = chrBankAt(a >> 10); if (b & 0x40) chrRam_[(size_t(b & 7) << 10) | (a & 0x3FF)] = v; } return; }
        Mmc3::ppuWrite(a, v);
    }
    int dipSwitchCount() const override { return 4; }
    int dipSwitches() const override { return dip_; }
    void setDipSwitches(int v) override { dip_ = v & 15; }
    double timerSeconds() const override {
        if (!(reg_[0] & 8)) return -1;
        return counter_ >= target() ? 0 : double(target() - counter_) / 1789773.0;
    }
protected:
    void prgMap(uint16_t addr, int bank, int) override { mapPrg8(addr, (bank & (((reg_[0] << 3) & 0x18) | 7)) | ((reg_[0] << 3) & 0x20)); }
    void chrMap(uint16_t addr, int bank) override { mapChr1(addr, (bank & 0x7F) | ((reg_[0] << 5) & 0x80)); }
    void ramMap() override { mapPrgRam8(0x6000, 0, true, true); }
private:
    bool tqrom() const { return (reg_[0] & 6) == 2; }
    uint32_t target() const { return 0x20000000u | (uint32_t(dip_) << 25); }
    std::vector<uint8_t> chrRam_;
    uint8_t reg_[2] = {};
    uint32_t counter_ = 0;
    bool expired_ = false;
    int dip_ = 4;
};

// ======================================================================
// 406: Haradius Zero (MMC3 board saving to MX29F040 / AM29F040 flash)
// ======================================================================
class Mapper406 : public Mmc3 {
public:
    Mapper406(Nes& n, common::Cart& c) : Mmc3(n, c) {
        clone_ = true;
        prgRam_.clear();
        flash_.maker = c.submapper == 1 ? 0x01 : 0xC2; flash_.model = 0xA4;
        reset(true);
    }
    std::vector<uint8_t>* saveRam() override { return flash_.dirty ? &cart_.prg : nullptr; }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x8000) {
            uint8_t d = 0; Mmc3::cpuRead(a, d);
            if (!flash_.read(cmdAddr(a), d, v)) v = d;
            return true;
        }
        return Mmc3::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        flash_.write(cart_.prg, cmdAddr(a), prgOffset(a), v);
        if (cart_.submapper == 1) {
            int bank = a >> 12;
            if (bank <= 9 || bank >= 0xE) a ^= 0x6000;
            regWrite(a, v);
        } else regWrite(uint16_t((a & 0xE000) | ((a >> 1) & 1)), v);
    }
    void cpuCycle() override { Mmc3::cpuCycle(); flash_.cycle(); }
private:
    uint32_t cmdAddr(uint16_t a) const { return uint32_t((a & 0x1FFF) | ((prgBankAt((a >> 13) & 3) << 13) & 0x6000)); }
    size_t prgOffset(uint16_t a) const { return size_t(rd_[(a - 0x6000) >> 13] - cart_.prg.data()) + (a & 0x1FFF); }
    FlashChip flash_;
};

// ======================================================================
// 451: Haratyler HG/MP (homebrew TLROM-like board, AMIC A29040B flash,
// MP3 module at $6000-$7FFF; the MP3 audio is not played).
// ======================================================================
class Mapper451 : public Mmc3 {
public:
    Mapper451(Nes& n, common::Cart& c) : Mmc3(n, c) {
        clone_ = true;
        prgRam_.clear();
        flash_.maker = 0x37; flash_.model = 0x86; flash_.magic1 = 0x555; flash_.magic2 = 0x2AA;
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) { folder_ = 0; eq_ = 0; volume_ = 30; }
        mp3State_ = 0; mp3Count_ = 0; mp3Cmd_ = 0;
        Mmc3::reset(hard);
    }
    std::vector<uint8_t>* saveRam() override { return flash_.dirty ? &cart_.prg : nullptr; }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x6000 && a < 0x8000) { v = mp3Read(); return true; }
        if (a >= 0x8000) {
            uint8_t d = 0; Mmc3::cpuRead(a, d);
            if (!flash_.read(a & 0xFFF, d, v)) v = d;
            return true;
        }
        return Mmc3::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        size_t off = size_t(rd_[(a - 0x6000) >> 13] - cart_.prg.data()) + (a & 0x1FFF);
        switch ((a >> 12) & 0xE) {
        case 0xA: regWrite(0xA000, a & 1); break;
        case 0xC:
            regWrite(0xC000, uint8_t((a & 0xFF) - 1));
            regWrite(0xC001, 0);
            regWrite((a & 0xFFF) == 0xFF ? 0xE000 : 0xE001, 0);
            break;
        case 0xE: {
            int b = ((a << 2) & 8) | (a & 1);
            static const uint8_t lo[6] = {0, 2, 4, 5, 6, 7};
            for (int i = 0; i < 6; i++) { regWrite(0x8000, uint8_t(0x40 | i)); regWrite(0x8001, uint8_t((b << 3) | lo[i])); }
            regWrite(0x8000, 0x46); regWrite(0x8001, uint8_t(0x20 | b));
            regWrite(0x8000, 0x47); regWrite(0x8001, uint8_t(0x10 | b));
            break;
        }
        }
        flash_.write(cart_.prg, a & 0xFFF, off, v);
    }
    void cpuCycle() override {
        if (mp3Count_ && !--mp3Count_) {
            if (++mp3State_ < 9) { mp3Count_ = 1000; mp3Cmd_ = uint8_t((mp3Cmd_ << 1) | 1); }
        }
        Mmc3::cpuCycle();
        flash_.cycle();
    }
protected:
    void prgMap(uint16_t addr, int bank, int) override {
        if (addr == 0x8000) mapPrg8(addr, 0);
        else if (addr == 0xE000) mapPrg8(addr, 0x30);
        else mapPrg8(addr, bank);
    }
private:
    // FC-ARDUINO MP3 KIT: a read starts a transfer; every ~1000 cycles a bit
    // is shifted in: 1 unless the game reads (which clears it).
    uint8_t mp3Read() {
        uint8_t r = 0xFF;
        switch (mp3State_) {
        case 0: mp3Cmd_ = 0xFF; mp3Count_ = 1000; break;
        case 1: mp3Cmd_ &= 0xFE; r = 0xFF; break;
        case 2: mp3Cmd_ &= 0xFE; r = 0xA0; break;
        case 3: mp3Cmd_ &= 0xFE; r = 0x20; break;
        case 4: mp3Cmd_ &= 0xFE; r = uint8_t(eq_ << 4); break;
        case 5: mp3Cmd_ &= 0xFE; r = uint8_t(volume_ << 4); break;
        case 6: mp3Cmd_ &= 0xFE; r = uint8_t(volume_ & 0xF0); break;
        case 7: mp3Cmd_ &= 0xFE; r = uint8_t(folder_ << 4); break;
        case 8: mp3Cmd_ &= 0xFE; r = 0xFF; break;
        default:
            mp3State_ = 0;
            if (mp3Cmd_ >= 0xC0 && mp3Cmd_ <= 0xDF) volume_ = uint8_t(mp3Cmd_ - 0xC0);
            else if (mp3Cmd_ >= 0xE0 && mp3Cmd_ <= 0xEF) eq_ = uint8_t(mp3Cmd_ - 0xE0);
            else if (mp3Cmd_ >= 0xF0 && mp3Cmd_ <= 0xFC) folder_ = uint8_t(mp3Cmd_ - 0xF0);
            return 0xFF;
        }
        return r;
    }
    FlashChip flash_;
    uint8_t mp3State_ = 0, mp3Cmd_ = 0, folder_ = 0, eq_ = 0, volume_ = 30;
    uint32_t mp3Count_ = 0;
};

// ======================================================================
// 176: FK23C / FK23CA / Waixing FS005 (MMC3-compatible multicart ASIC)
// ======================================================================
class Fk23c : public BankedMapper {
public:
    Fk23c(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        sub_ = c.submapper;
        if (!c.nes2) {
            if (c.battery) sub_ = 2;
            else if ((c.prg.size() == 1024 * 1024 && c.chr.size() == 1024 * 1024) || (c.prg.size() == 256 * 1024 && c.chr.size() == 128 * 1024)) sub_ = 1;
            else if (c.prg.size() >= 8192 * 1024 && c.chrRam) sub_ = 2;
            else if (c.prg.size() == 4096 * 1024 && c.chrRam) sub_ = 3;
        }
        hasChrRom_ = !c.chrRam;
        // CHR-RAM: the declared size, or a separate 8 KiB next to CHR-ROM (SFC-12B).
        size_t ramSize = c.chrRam ? c.chr.size() : (c.nes2 ? c.chrRamSize : 0);
        if (!c.nes2 && c.chrRam) ramSize = c.prg.size() == 2048 * 1024 || c.prg.size() == 4096 * 1024 ? 131072 : 8192;
        if (ramSize) chrRamMem_.assign(std::max<size_t>(ramSize, 8192), 0);
        uint32_t wram = c.prgRamSize ? c.prgRamSize : 8192;
        if (sub_ == 2) wram = std::max<uint32_t>(wram, 32768);
        prgRam_.assign(wram, 0);
        reset(true);
    }
    void reset(bool) override {
        static const uint8_t init[12] = {0x00, 0x02, 0x04, 0x05, 0x06, 0x07, 0x00, 0x01, 0xFE, 0xFF, 0x01, 0x03};
        std::memcpy(mmc3_, init, 12);
        std::memset(fk_, 0, sizeof fk_);
        if (sub_ == 1) fk_[1] = 0xFF;
        mirroring_ = 0; wram_ = sub_ == 2 ? 0xC0 : 0x80; ptr_ = 0; counter_ = reload_ = 0; latch_ = 0;
        enabled_ = pending_ = false; a12_ = false; m2Low_ = 0; reg4800_ = 0;
        sync();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x5000 && a < 0x8000) {
            uint8_t* p = ramPtr(a);
            if (p) { v = *p; return true; }
            return false;
        }
        if (a >= 0x8000) { v = cart_.prg[prgOff_[(a >> 13) & 3] + (a & 0x1FFF)]; return true; }
        return false;
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x4020 && a < 0x5000) { if (sub_ == 5 && (a & 0x800)) { reg4800_ = v; sync(); } return; }
        if (a < 0x8000) {
            if (uint8_t* p = ramPtr(a)) *p = v;
            if (a >= 0x5000 && a < 0x6000 && enableRegs() && (a & dip_)) { fk_[a & (sub_ == 3 ? 7 : 3)] = v; sync(); }
            return;
        }
        int prgMode = fk_[0] & 7;
        if (prgMode < 5) {
            switch (a & 0xE000) {
            case 0x8000:
                if (!(a & 1)) {
                    if (!(a & 2)) {
                        ptr_ = v;
                        if (sub_ == 2 && (ptr_ & 0x40) && (v & 7) >= 6) ptr_ ^= 1;
                    }
                } else if (!(a & 2)) mmc3_[ptr_ & (ext() ? 0x0F : 0x07)] = v;
                break;
            case 0xA000: if (a & 1) wram_ = v; else mirroring_ = v; break;
            case 0xC000: if (a & 1) { counter_ = 0; } else reload_ = v; break;
            case 0xE000: enabled_ = a & 1; if (!enabled_) pending_ = false; break;
            }
        }
        latch_ = v;
        sync();
    }
    void cpuCycle() override { if (!a12_ && m2Low_ < 255) m2Low_++; }
    void ppuAddress(uint16_t addr) override {
        bool a12 = addr & 0x1000;
        if (a12 && !a12_ && m2Low_ >= 3) {
            counter_ = counter_ ? uint8_t(counter_ - 1) : reload_;
            if (!counter_ && enabled_) pending_ = true;
        }
        if (!a12 && a12_) m2Low_ = 0;
        a12_ = a12;
    }
    bool irq() const override { return pending_; }
    uint8_t ppuRead(uint16_t a) override {
        if (a < 0x2000) { const uint8_t* p = chrPtr_[a >> 10]; return p ? p[a & 0x3FF] : 0; }
        return BankedMapper::ppuRead(a);
    }
    void ppuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x2000) { if (chrIsRam_[a >> 10]) chrPtr_[a >> 10][a & 0x3FF] = v; return; }
        BankedMapper::ppuWrite(a, v);
    }
private:
    bool ext() const { return (fk_[3] & 2) && (sub_ == 1 || sub_ == 2); }
    bool enableRegs() const { return sub_ != 2 || (wram_ & 0x40); }
    bool chrRamMode() const {
        bool hasRam = !chrRamMem_.empty();
        return ((fk_[0] & 0x20) && !(fk_[0] & 0x40) && hasRam) || !hasChrRom_;
    }
    uint8_t* ramPtr(uint16_t a) {
        if (!(wram_ & 0x80) || prgRam_.empty()) return nullptr;
        size_t n = prgRam_.size();
        if (sub_ == 2) {
            switch ((wram_ >> 5) & 3) {
            case 0: if (a < 0x6000) return nullptr; return &prgRam_[(a & 0x1FFF) % n];        // RAM16 at $4000 minus $4000-$5FFF
            case 1: if (a < 0x6000) return &prgRam_[((size_t(wram_ & 1) * 16384) + (a & 0x3FFF)) % n];
                    return &prgRam_[((size_t(wram_ & 1) * 16384) + (a & 0x3FFF)) % n];
            case 2: if (a < 0x6000) return nullptr; return &prgRam_[(a & 0x1FFF) % n];
            case 3: if (a < 0x6000) return nullptr; return &prgRam_[((size_t(wram_ & 3) << 13) | (a & 0x1FFF)) % n];
            }
        }
        if (a < 0x6000) return nullptr;
        return &prgRam_[(a & 0x1FFF) % n];
    }
    int prgBank(int bank) const {
        static const int modeAnd[8] = {0x3F, 0x1F, 0x0F, 0, 0, 0, 0x7F, 0xFF};
        int mode = fk_[0] & 7;
        int and_ = modeAnd[mode];
        int or_ = fk_[1] & 0x7F;
        switch (sub_) {
        case 1: if (mode == 0 && ext()) and_ = 0xFF; break;
        case 2: or_ |= ((fk_[0] << 4) & 0x80) | ((fk_[0] << 1) & 0x100) | ((fk_[2] << 3) & 0x600) | ((fk_[2] << 6) & 0x800); break;
        case 3: or_ |= ((fk_[5] << 7) & 0x80) | ((fk_[2] << 2) & 0x100) | ((fk_[2] << 4) & 0x200); if (mode == 0) and_ = 0xFF; break;
        case 4: or_ |= fk_[2] & 0x80; break;
        case 5: or_ = (or_ & 0x1F) | (reg4800_ << 5); break;
        }
        switch (mode) {
        case 3: return (or_ << 1) | (bank & 1);
        case 4: return ((or_ << 1) & ~3) | bank;
        case 5: return ((or_ << 1) & ~15) | ((latch_ << 1) & 14) | (bank & 1) | ((bank & 2) ? 14 : 0);
        case 6: case 7: return 0;
        default: {
            or_ <<= 1;
            if (!(bank & 1) && (ptr_ & 0x40)) bank ^= 2;
            int v = (!ext() && (bank & 2)) ? (0xFE | (bank & 1)) : mmc3_[6 + bank];
            return (v & and_) | (or_ & ~and_);
        }
        }
    }
    int chrBank(int bank) const {
        int or_ = fk_[2] << 3;
        int and_ = (fk_[0] & 0x10) ? 0x7F : 0xFF;
        if (sub_ == 3) or_ |= fk_[6] << 11;
        bool nrom = (fk_[0] & 0x40) || (!hasChrRom_ && chrRamMem_.size() == 8192);
        bool cnrom = ((!(fk_[0] & 0x20)) && (sub_ == 1 || sub_ == 3)) || sub_ == 5;
        if (nrom) {
            int mask = cnrom ? ((fk_[0] & 0x10) ? 0x08 : 0x18) : 0;
            return (sub_ == 5 ? or_ : (or_ & ~mask)) | ((latch_ << 3) & mask) | bank;
        }
        static const int ext2[8] = {0, 10, 1, 11, 2, 3, 4, 5}, reg2[8] = {0, 0, 1, 1, 2, 3, 4, 5};
        if (ptr_ & 0x80) bank ^= 4;
        if (ext()) return (mmc3_[ext2[bank]] & and_) | (or_ & ~and_);
        int v = mmc3_[reg2[bank]];
        if (bank < 4) v = (v & ~1) | (bank & 1);
        return (v & and_) | (or_ & ~and_);
    }
    void sync() {
        size_t n8 = cart_.prg.size() / 8192;
        for (int b = 0; b < 4; b++) prgOff_[b] = (size_t(prgBank(b)) % n8) * 8192;
        bool mixed = sub_ == 2 && (wram_ & 4);
        for (int b = 0; b < 8; b++) {
            int v = chrBank(b);
            if ((chrRamMode() || (mixed && v < 8)) && !chrRamMem_.empty()) {
                chrPtr_[b] = chrRamMem_.data() + (size_t(v) % (chrRamMem_.size() / 1024)) * 1024; chrIsRam_[b] = true;
            } else if (hasChrRom_) {
                chrPtr_[b] = cart_.chr.data() + (size_t(v) % (cart_.chr.size() / 1024)) * 1024; chrIsRam_[b] = false;
            } else { chrPtr_[b] = cart_.chr.data() + (size_t(v) % (cart_.chr.size() / 1024)) * 1024; chrIsRam_[b] = true; }
        }
        mirr_ = kVHAB[mirroring_ & (sub_ == 2 ? 3 : 1)];
    }
    int sub_ = 0, dip_ = 0x010;
    bool hasChrRom_ = false;
    std::vector<uint8_t> chrRamMem_;
    uint8_t* chrPtr_[8] = {};
    bool chrIsRam_[8] = {};
    size_t prgOff_[4] = {};
    uint8_t mmc3_[16] = {}, fk_[8] = {}, mirroring_ = 0, wram_ = 0x80, ptr_ = 0, counter_ = 0, reload_ = 0, latch_ = 0, reg4800_ = 0, m2Low_ = 0;
    bool enabled_ = false, pending_ = false, a12_ = false;
};

// ======================================================================
// 116: SOMARI-P (Huang-1/Huang-2): VRC2b, MMC3 and MMC1 modes selected by $4100
// ======================================================================
class Mapper116 : public BankedMapper {
public:
    Mapper116(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        prgRam_.clear();
        if (c.battery || (c.nes2 && c.prgRamSize)) prgRam_.assign(8192, 0);
        game_ = c.submapper == 3 ? 4 : 0;
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) {
            // MMC3
            static const uint8_t init[8] = {0, 2, 4, 5, 6, 7, 0, 1};
            std::memcpy(m3_, init, 8); m3sel_ = 0; m3mirr_ = 0; m3ram_ = 0; latch_ = counter_ = 0; enabled_ = pending_ = false;
            // MMC1 (MMC1A behaviour)
            m1shift_ = m1count_ = 0; m1ctrl_ = 0x0C; m1chr0_ = m1chr1_ = m1prg_ = 0;
            // VRC2
            vprg_[0] = vprg_[1] = 0; for (auto& r : vchr_) r = 0xFF; vmirr_ = 0;
            if (cart_.submapper == 3 && ++game_ > 4) game_ = 0;
            mode_ = 1;
        }
        sync();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override { return BankedMapper::cpuRead(a, v); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x4020 && a < 0x6000) {
            if (a & 0x100) {
                mode_ = v;
                if ((mode_ & 2) && cart_.submapper != 1) { m1shift_ = m1count_ = 0; m1ctrl_ |= 0x0C; }
                if (!(mode_ & 1)) pending_ = false;
                sync();
            }
            return;
        }
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        if (mode_ & 2) writeMmc1(a, v);
        else if (mode_ & 1) writeMmc3(a, v);
        else writeVrc2(a, v);
        sync();
    }
    void cpuCycle() override { cycle_++; if (!a12_ && m2Low_ < 255) m2Low_++; }
    void ppuAddress(uint16_t addr) override {
        bool a12 = addr & 0x1000;
        if ((mode_ & 3) == 1 && a12 && !a12_ && m2Low_ >= 3) {
            counter_ = (counter_ == 0 || reload_) ? latch_ : uint8_t(counter_ - 1);
            reload_ = false;
            if (!counter_ && enabled_) pending_ = true;
        }
        if (!a12 && a12_) m2Low_ = 0;
        a12_ = a12;
    }
    bool irq() const override { return pending_ && (mode_ & 3) == 1; }
private:
    void writeMmc3(uint16_t a, uint8_t v) {
        switch (a & 0xE001) {
        case 0x8000: m3sel_ = v; break;
        case 0x8001: m3_[m3sel_ & 7] = v; break;
        case 0xA000: m3mirr_ = v; break;
        case 0xA001: m3ram_ = v; break;
        case 0xC000: latch_ = v; break;
        case 0xC001: counter_ = 0; reload_ = true; break;
        case 0xE000: enabled_ = false; pending_ = false; break;
        case 0xE001: enabled_ = true; break;
        }
    }
    void writeMmc1(uint16_t a, uint8_t v) {
        bool consecutive = cycle_ == lastWrite_ + 1;
        lastWrite_ = cycle_;
        if (consecutive) return;
        if (v & 0x80) { m1shift_ = m1count_ = 0; m1ctrl_ |= 0x0C; return; }
        m1shift_ |= (v & 1) << m1count_;
        if (++m1count_ < 5) return;
        switch ((a >> 13) & 3) {
        case 0: m1ctrl_ = m1shift_; break;
        case 1: m1chr0_ = m1shift_; break;
        case 2: m1chr1_ = m1shift_; break;
        case 3: m1prg_ = m1shift_; break;
        }
        m1shift_ = m1count_ = 0;
    }
    void writeVrc2(uint16_t a, uint8_t v) {
        // VRC2b: A0 -> A0, A1 -> A1 (registers repeat through each 4 KiB page)
        int r = (a & 0xF000) | (a & 3);
        switch (a & 0xF000) {
        case 0x8000: vprg_[0] = v & 0x1F; break;
        case 0xA000: vprg_[1] = v & 0x1F; break;
        case 0x9000: vmirr_ = v & 3; break;
        case 0xB000: case 0xC000: case 0xD000: case 0xE000: {
            int idx = ((((a >> 12) & 0xF) - 0xB) << 1) | ((r >> 1) & 1);
            if (r & 1) vchr_[idx] = uint8_t((vchr_[idx] & 0x0F) | ((v & 0x0F) << 4));
            else vchr_[idx] = uint8_t((vchr_[idx] & 0xF0) | (v & 0x0F));
            break;
        }
        }
    }
    void sync() {
        int prgAnd = cart_.submapper != 3 ? 0x3F : game_ ? 0x0F : 0x1F;
        int chrAnd = game_ ? 0x7F : 0xFF;
        int prgOr = game_ ? (game_ + 1) * 0x10 : 0;
        int chrOr = game_ ? (game_ + 1) * 0x80 : 0;
        int chrA18 = (mode_ << 6) & 0x100;
        if (mode_ & 2) {
            static const Mirroring m1m[4] = {Mirroring::SingleA, Mirroring::SingleB, Mirroring::Vertical, Mirroring::Horizontal};
            mirr_ = m1m[m1ctrl_ & 3];
            int bank = m1prg_ & 0x0F;
            if (cart_.submapper == 2) {
                // Huang-2: 8 KiB units, value shifted left by one compared with a normal MMC1
                int b0, b1;
                switch ((m1ctrl_ >> 2) & 3) {
                case 0: case 1: b0 = bank & ~1; b1 = bank | 1; break;
                case 2: b0 = 0; b1 = bank; break;
                default: b0 = bank; b1 = 0x0F; break;
                }
                mapPrg16(0x8000, b0 >> 1); mapPrg16(0xC000, b1 >> 1);
            } else {
                int a16 = prgAnd >> 1, o16 = prgOr >> 1;
                auto m = [&](int b) { return (b & a16) | o16; };
                switch ((m1ctrl_ >> 2) & 3) {
                case 0: case 1: mapPrg16(0x8000, m(bank & ~1)); mapPrg16(0xC000, m(bank | 1)); break;
                case 2: mapPrg16(0x8000, m(0)); mapPrg16(0xC000, m(bank)); break;
                case 3: mapPrg16(0x8000, m(bank)); mapPrg16(0xC000, m(0x0F)); break;
                }
            }
            int a4 = chrAnd >> 2, o4 = chrOr >> 2;
            if (m1ctrl_ & 0x10) { mapChr4(0x0000, (m1chr0_ & a4) | o4); mapChr4(0x1000, (m1chr1_ & a4) | o4); }
            else { mapChr4(0x0000, ((m1chr0_ & ~1) & a4) | o4); mapChr4(0x1000, ((m1chr0_ | 1) & a4) | o4); }
        } else if (mode_ & 1) {
            mirr_ = (m3mirr_ & 1) ? Mirroring::Horizontal : Mirroring::Vertical;
            for (int s = 0; s < 4; s++) {
                int slot = s;
                if ((m3sel_ & 0x40) && !(slot & 1)) slot ^= 2;
                int b = (slot & 2) ? 0xFE | (slot & 1) : m3_[6 | (slot & 1)];
                mapPrg8(uint16_t(0x8000 + s * 0x2000), (b & prgAnd) | prgOr);
            }
            for (int s = 0; s < 8; s++) {
                int slot = (m3sel_ & 0x80) ? s ^ 4 : s;
                int b = (slot & 4) ? m3_[slot - 2] : ((m3_[slot >> 1] & 0xFE) | (slot & 1));
                mapChr1(uint16_t(s * 0x400), (b & chrAnd) | chrOr | chrA18);
            }
        } else {
            mirr_ = kVHAB[vmirr_ & 3];
            mapPrg8(0x8000, (vprg_[0] & prgAnd) | prgOr);
            mapPrg8(0xA000, (vprg_[1] & prgAnd) | prgOr);
            mapPrg8(0xC000, (0xFE & prgAnd) | prgOr);
            mapPrg8(0xE000, (0xFF & prgAnd) | prgOr);
            for (int s = 0; s < 8; s++) mapChr1(uint16_t(s * 0x400), (vchr_[s] & chrAnd) | chrOr | chrA18);
        }
        if (prgRam_.empty()) unmapPrg(0x6000); else mapPrgRam8(0x6000, 0, true, true);
    }
    uint8_t mode_ = 1;
    int game_ = 0;
    uint8_t m3_[8] = {}, m3sel_ = 0, m3mirr_ = 0, m3ram_ = 0, latch_ = 0, counter_ = 0, m2Low_ = 0;
    bool reload_ = false, enabled_ = false, pending_ = false, a12_ = false;
    uint8_t m1shift_ = 0, m1count_ = 0, m1ctrl_ = 0x0C, m1chr0_ = 0, m1chr1_ = 0, m1prg_ = 0;
    uint64_t cycle_ = 0, lastWrite_ = ~0ull - 1;
    uint8_t vprg_[2] = {}, vchr_[8] = {}, vmirr_ = 0;
};

// ======================================================================
// 35, 90, 209, 211: J.Y. Company ASIC
// ======================================================================
class JyCompany : public BankedMapper {
public:
    JyCompany(Nes& n, common::Cart& c) : BankedMapper(n, c), extMirr_(c.mapper != 90) {
        if (prgRam_.empty() && (c.battery || (c.nes2 && c.prgRamSize))) prgRam_.assign(8192, 0);
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) {
            mode_ = ciram_ = vram_ = outer_ = 0; irqCtl_ = 0; irqOn_ = false; prescaler_ = counter_ = xor_ = 0;
            mul1_ = mul2_ = adder_ = test_ = 0;
            std::memset(prg_, 0, sizeof prg_); std::memset(chr_, 0, sizeof chr_); std::memset(nt_, 0, sizeof nt_);
        }
        latch_[0] = 0; latch_[1] = 4; pending_ = false;
        sync();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x5000 && a < 0x6000) {
            if ((a & 0x3FF) == 0 && a != 0x5800) { v = uint8_t((dip_ & 0xC0) | (v & 0x3F)); return true; }
            if (a & 0x800) {
                switch (a & 3) {
                case 0: v = uint8_t(mul1_ * mul2_); break;
                case 1: v = uint8_t((mul1_ * mul2_) >> 8); break;
                case 2: v = adder_; break;
                case 3: v = test_; break;
                }
                return true;
            }
            return false;
        }
        if (a >= 0x6000 && a < 0x8000 && (mode_ & 0x80)) { v = cart_.prg[(size_t(prg6000_) % (cart_.prg.size() / 8192)) * 8192 + (a & 0x1FFF)]; return true; }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if ((irqCtl_ & 3) == 3) clockIrq();
        if (a >= 0x5000 && a < 0x6000) {
            if (!(a & 0x800)) return;
            switch (a & 3) { case 0: mul1_ = v; break; case 1: mul2_ = v; break; case 2: adder_ = uint8_t(adder_ + v); break; case 3: test_ = v; adder_ = 0; break; }
            return;
        }
        if (a < 0x8000) { if (!(mode_ & 0x80)) BankedMapper::cpuWrite(a, v); return; }
        uint16_t off = a & 0xFFF;
        switch (a >> 12) {
        case 0x8: if (!(off & 0x800)) prg_[off & 3] = v; break;
        case 0x9: if (!(off & 0x800)) chr_[off & 7] = uint16_t((chr_[off & 7] & 0xFF00) | v); break;
        case 0xA: if (!(off & 0x800)) chr_[off & 7] = uint16_t((chr_[off & 7] & 0x00FF) | (v << 8)); break;
        case 0xB: if (!(off & 0x800)) { if (!(off & 4)) nt_[off & 3] = uint16_t((nt_[off & 3] & 0xFF00) | v); else nt_[off & 3] = uint16_t((nt_[off & 3] & 0x00FF) | (v << 8)); } break;
        case 0xC:
            switch (off & 7) {
            case 0: irqOn_ = v & 1; if (!irqOn_) { prescaler_ = 0; pending_ = false; } break;
            case 1: irqCtl_ = v; break;
            case 2: irqOn_ = false; prescaler_ = 0; pending_ = false; break;
            case 3: irqOn_ = true; break;
            case 4: prescaler_ = v ^ xor_; break;
            case 5: counter_ = v ^ xor_; break;
            case 6: xor_ = v; break;
            }
            return;
        case 0xD:
            if (off & 0x800) return;
            switch (off & 3) {
            case 0: mode_ = v; if (!extMirr_) mode_ &= ~0x20; break;
            case 1: ciram_ = v; if (!extMirr_) ciram_ &= ~0x08; break;
            case 2: vram_ = v; break;
            case 3: outer_ = v; break;
            }
            break;
        default: return;
        }
        sync();
    }
    void cpuCycle() override { if ((irqCtl_ & 3) == 0) clockIrq(); }
    void ppuAddress(uint16_t addr) override {
        bool a12 = addr & 0x1000;
        if ((irqCtl_ & 3) == 1 && a12 && !a12_) clockIrq();
        a12_ = a12;
    }
    bool irq() const override { return pending_; }
    uint8_t ppuRead(uint16_t addr) override {
        if ((irqCtl_ & 3) == 2) clockIrq();
        uint8_t v;
        if (addr >= 0x2000 && ntRom_[(addr >> 10) & 3] >= 0) v = cart_.chr[(size_t(ntRom_[(addr >> 10) & 3]) * 1024 + (addr & 0x3FF)) % cart_.chr.size()];
        else if (addr >= 0x2000 && ntExt_) v = nes_.ciram()[(ntPage_[(addr >> 10) & 3] << 10) | (addr & 0x3FF)];
        else v = BankedMapper::ppuRead(addr);
        if ((outer_ & 0x80) && addr < 0x2000 && (addr & 0x0FF0) >= 0x0FD0 && (addr & 0x0FF0) <= 0x0FE0) {
            int which = (addr >> 12) & 1;
            uint16_t t = addr & 0x0FF8;
            if (t == 0x0FD8) latch_[which] = uint8_t(which * 4 + 0);
            else if (t == 0x0FE8) latch_[which] = uint8_t(which * 4 + 2);
            if (((mode_ >> 3) & 3) == 1) sync();
        }
        return v;
    }
    void ppuWrite(uint16_t addr, uint8_t v) override {
        if (addr >= 0x2000) {
            if (ntRom_[(addr >> 10) & 3] >= 0) return;
            if (ntExt_) { nes_.ciram()[(ntPage_[(addr >> 10) & 3] << 10) | (addr & 0x3FF)] = v; return; }
        }
        BankedMapper::ppuWrite(addr, v);
    }
private:
    static uint8_t rev(uint8_t v) {
        return uint8_t(((v << 6) & 0x40) | ((v << 4) & 0x20) | ((v << 2) & 0x10) | (v & 0x08) | ((v >> 2) & 0x04) | ((v >> 4) & 0x02) | ((v >> 6) & 0x01));
    }
    void clockIrq() {
        if (!irqOn_) return;
        uint8_t mask = (irqCtl_ & 4) ? 0x07 : 0xFF;
        switch (irqCtl_ >> 6) {
        case 1:
            prescaler_ = uint8_t((prescaler_ & ~mask) | ((prescaler_ + 1) & mask));
            if ((prescaler_ & mask) == 0 && ((irqCtl_ & 8) ? counter_ : ++counter_) == 0) pending_ = true;
            break;
        case 2:
            prescaler_ = uint8_t((prescaler_ & ~mask) | ((prescaler_ - 1) & mask));
            if ((prescaler_ & mask) == mask && ((irqCtl_ & 8) ? counter_ : --counter_) == 0xFF) pending_ = true;
            break;
        }
    }
    void sync() {
        // PRG
        int and_ = 0x3F, or_ = (outer_ << 5) & ~0x3F;
        uint8_t p3 = (mode_ & 4) ? prg_[3] : 0xFF;
        switch (mode_ & 3) {
        case 0: mapPrg32((p3 & (and_ >> 2)) | (or_ >> 2)); prg6000_ = (prg_[3] << 2) | 3; break;
        case 1: mapPrg16(0x8000, (prg_[1] & (and_ >> 1)) | (or_ >> 1)); mapPrg16(0xC000, (p3 & (and_ >> 1)) | (or_ >> 1)); prg6000_ = (prg_[3] << 1) | 1; break;
        case 2: for (int i = 0; i < 4; i++) mapPrg8(uint16_t(0x8000 + i * 0x2000), ((i == 3 ? p3 : prg_[i]) & and_) | or_); prg6000_ = prg_[3]; break;
        case 3: for (int i = 0; i < 4; i++) mapPrg8(uint16_t(0x8000 + i * 0x2000), (rev(i == 3 ? p3 : prg_[i]) & and_) | or_); prg6000_ = rev(prg_[3]); break;
        }
        prg6000_ = (prg6000_ & and_) | or_;
        if (!(mode_ & 0x80)) { if (prgRam_.empty()) unmapPrg(0x6000); else mapPrgRam8(0x6000, 0, true, true); }
        // CHR
        int cand, cor;
        if (outer_ & 0x20) { cand = 0x1FF; cor = (outer_ << 6) & 0x600; }
        else { cand = 0x0FF; cor = ((outer_ << 8) & 0x100) | ((outer_ << 6) & 0x600); }
        switch ((mode_ >> 3) & 3) {
        case 0: mapChr8((chr_[0] & (cand >> 3)) | (cor >> 3)); break;
        case 1: for (int i = 0; i < 2; i++) mapChr4(uint16_t(i * 0x1000), (chr_[latch_[i]] & (cand >> 2)) | (cor >> 2)); break;
        case 2: for (int i = 0; i < 4; i++) mapChr2(uint16_t(i * 0x800), (chr_[i * 2] & (cand >> 1)) | (cor >> 1)); break;
        case 3: for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), (chr_[i] & cand) | cor); break;
        }
        chrWritable_ = cart_.chrRam || (vram_ & 0x40);
        // Nametables
        ntExt_ = false;
        for (int i = 0; i < 4; i++) ntRom_[i] = -1;
        if (mode_ & 0x20) {
            for (int i = 0; i < 4; i++) {
                bool rom = (((nt_[i] & 0x80) != 0) ^ ((vram_ & 0x80) != 0)) || (mode_ & 0x40);
                if (rom && !cart_.chrRam) ntRom_[i] = (nt_[i] & cand) | cor;
                ntPage_[i] = nt_[i] & 1;
            }
            ntExt_ = true;
        } else if (ciram_ & 0x08) {
            for (int i = 0; i < 4; i++) ntPage_[i] = nt_[i] & 1;
            ntExt_ = true;
        } else mirr_ = kVHAB[ciram_ & 3];
    }
    bool extMirr_;
    uint8_t mode_ = 0, ciram_ = 0, vram_ = 0, outer_ = 0, irqCtl_ = 0, prescaler_ = 0, counter_ = 0, xor_ = 0;
    uint8_t mul1_ = 0, mul2_ = 0, adder_ = 0, test_ = 0, dip_ = 0;
    uint8_t prg_[4] = {}, latch_[2] = {0, 4};
    uint16_t chr_[8] = {}, nt_[4] = {};
    int prg6000_ = 0, ntRom_[4] = {-1, -1, -1, -1}, ntPage_[4] = {};
    bool irqOn_ = false, pending_ = false, a12_ = false, ntExt_ = false;
};

// ======================================================================
// 256, 408, 436: V.R. Technology OneBus (VT01/VT02 2bpp modes only).
// Registers: PPU $2010-$201A (CHR banks), CPU $4100-$410B (PRG banks,
// IRQ), MMC3-compatible writes at $8000-$FFFF translated to those.
// ======================================================================
class OneBus : public BankedMapper {
public:
    OneBus(Nes& n, common::Cart& c) : BankedMapper(n, c), m_(c.mapper) {
        chrSrc_ = c.chrRam || c.chr.empty() ? &cart_.prg : &cart_.chr;
        if (c.chrRam && m_ != 408) chrSrc_ = &cart_.prg;
        if (m_ == 408) chrRamMem_.assign(8192, 0);
        if (c.prgRamSize >= 8192) prgRam_.assign(8192, 0); else prgRam_.clear();
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) { std::memset(r2_, 0, sizeof r2_); std::memset(r41_, 0, sizeof r41_); }
        r2_[0x10] = 0; r2_[0x12] = 4; r2_[0x13] = 5; r2_[0x14] = 6; r2_[0x15] = 7; r2_[0x16] = 0; r2_[0x17] = 2; r2_[0x18] = 0; r2_[0x1A] = 0;
        r41_[0x00] = 0; r41_[0x05] = 0; r41_[0x07] = 0; r41_[0x08] = 1; r41_[0x09] = 0xFE; r41_[0x0A] = 0; r41_[0x0B] = 0; r41_[0x0F] = 0xFF;
        counter_ = reload_ = 0; enabled_ = pending_ = false; a12_ = false; m2Low_ = 0;
        sync();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x4100 && a <= 0x410D) { v = r41_[a & 0xFF]; return true; }
        if (a == 0x415C) { v = 0x10; return true; }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x2000 && a < 0x4000) {
            uint16_t r = a & 0x7F;           // the VT01/02 decode $2000-$207F with A6 ignored
            if (r >= 0x10 && r < 0x20) { r2_[r] = v; sync(); }
            else if (r >= 0x50 && r < 0x60) { r2_[r & 0x1F] = v; sync(); }
            return;
        }
        if (a >= 0x4100 && a < 0x4200) { apuReg(a, v); return; }
        if (a >= 0x6000 && a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        if (a < 0x8000) return;
        switch (((a >> 12) & 6) | (a & 1)) {
        case 0: apuReg(0x4105, v & ~0x20); break;
        case 1: {
            int p = r41_[5] & 7;
            if (p < 2) { r2_[0x16 + p] = v; sync(); }
            else if (p < 6) { r2_[0x10 + p] = v; sync(); }
            else apuReg(uint16_t(0x4101 + p), v);
            break;
        }
        case 2: apuReg(0x4106, v & 1); break;
        case 4: apuReg(0x4101, v); break;
        case 5: apuReg(0x4102, v); break;
        case 6: apuReg(0x4103, v); break;
        case 7: apuReg(0x4104, v); break;
        }
    }
    void cpuCycle() override { if (!a12_ && m2Low_ < 255) m2Low_++; }
    void ppuAddress(uint16_t addr) override {
        bool a12 = addr & 0x1000;
        if (a12 && !a12_ && m2Low_ >= 3) {
            counter_ = counter_ ? uint8_t(counter_ - 1) : reload_;
            if (!counter_ && enabled_) pending_ = true;
        }
        if (!a12 && a12_) m2Low_ = 0;
        a12_ = a12;
    }
    bool irq() const override { return pending_; }
    uint8_t ppuRead(uint16_t a) override {
        if (a < 0x2000 && ramChr_) return chrRamMem_[a];
        return BankedMapper::ppuRead(a);
    }
    void ppuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x2000) { if (ramChr_) chrRamMem_[a] = v; return; }
        BankedMapper::ppuWrite(a, v);
    }
private:
    void apuReg(uint16_t a, uint8_t v) {
        switch (a) {
        case 0x4101: reload_ = v; break;
        case 0x4102: counter_ = 0; break;
        case 0x4103: enabled_ = false; pending_ = false; break;
        case 0x4104: enabled_ = true; break;
        }
        r41_[a & 0xFF] = v;
        sync();
    }
    void sync() {
        // PRG
        int ps = r41_[0x0B] & 7;
        int pand = ps == 7 ? 0xFF : (0x3F >> ps);
        int por = (r41_[0x0A] | ((r41_[0x00] >> 4) << 8)) & ~pand;
        int extraAnd = 0xFFFF, extraOr = 0;
        if (m_ == 436) {
            if (cart_.submapper == 1) { extraAnd = 0xF7FF; extraOr = ((r41_[0x1C] & 1) && !(r41_[0x1C] & 4)) ? 0x800 : 0; }
            else { extraAnd = 0xF3FF; extraOr = ((r41_[0x0F] & 0x20) ? 0x400 : 0) | ((r41_[0x00] & 0x40) ? 0x800 : 0); }
        } else if (m_ == 408 || m_ == 256) extraAnd = 0x0FFF;
        int flip = (r41_[0x05] & 0x40) ? 4 : 0;
        int pq2 = (r41_[0x0B] & 0x40) ? r41_[0x09] : 0xFE;
        auto pb = [&](int b) { return ((b & pand) | por) & extraAnd | extraOr; };
        mapPrg8(uint16_t(0x8000 ^ (flip << 12)), pb(r41_[0x07]));
        mapPrg8(0xA000, pb(r41_[0x08]));
        mapPrg8(uint16_t(0xC000 ^ (flip << 12)), pb(pq2));
        mapPrg8(0xE000, pb(0xFF));
        if (!prgRam_.empty()) mapPrgRam8(0x6000, 0, true, true);
        // CHR (2bpp, 1 KiB units)
        ramChr_ = m_ == 408 && r41_[0x00] == 0x6A;
        static const uint8_t vb0s[8] = {0, 1, 2, 0, 3, 4, 5, 1};
        int cand = 0xFF >> vb0s[r2_[0x1A] & 7];
        int cor = (r2_[0x1A] & 0xF8) & ~cand;
        cor |= ((r2_[0x18] >> 4) & 7) << 8;
        int va21 = r41_[0x00] & 0x0F;
        int cExtraAnd = 0xFFFF, cExtraOr = 0;
        if (m_ == 436) {
            if (cart_.submapper == 1) { cExtraAnd = 0xBFFF; cExtraOr = ((r41_[0x1C] & 1) && !(r41_[0x1C] & 4)) ? 0x4000 : 0; }
            else { cExtraAnd = 0x9FFF; cExtraOr = ((r41_[0x0F] & 0x20) ? 0x2000 : 0) | ((r41_[0x00] & 0x04) ? 0x4000 : 0); }
        } else cExtraAnd = 0x7FFF;
        int cflip = (r41_[0x05] & 0x80) ? 4 : 0;
        auto cb = [&](int reg) { return ((((reg & cand) | cor | (va21 << 11)) & cExtraAnd) | cExtraOr); };
        int banks[8] = {cb(r2_[0x16] & ~1), cb(r2_[0x16] | 1), cb(r2_[0x17] & ~1), cb(r2_[0x17] | 1),
                        cb(r2_[0x12]), cb(r2_[0x13]), cb(r2_[0x14]), cb(r2_[0x15])};
        const std::vector<uint8_t>& src = *chrSrc_;
        size_t n1 = std::max<size_t>(1, src.size() / 1024);
        for (int i = 0; i < 8; i++) chr_[i ^ cflip] = const_cast<uint8_t*>(src.data()) + (size_t(banks[i]) % n1) * 1024;
        chrWritable_ = false;
        mirr_ = (r41_[0x06] & 1) ? Mirroring::Horizontal : Mirroring::Vertical;
    }
    int m_;
    std::vector<uint8_t>* chrSrc_;
    std::vector<uint8_t> chrRamMem_;
    bool ramChr_ = false;
    uint8_t r2_[0x20] = {}, r41_[0x100] = {};
    uint8_t counter_ = 0, reload_ = 0, m2Low_ = 0;
    bool enabled_ = false, pending_ = false, a12_ = false;
};

} // namespace

std::unique_ptr<Mapper> makeMoreMapper2(Nes& nes, common::Cart& c) {
    switch (c.mapper) {
    case 45: return std::make_unique<Mapper45>(nes, c);
    case 116: return std::make_unique<Mapper116>(nes, c);
    case 176: return std::make_unique<Fk23c>(nes, c);
    case 215: case 258: return std::make_unique<Mapper215>(nes, c);
    case 250: return std::make_unique<Mapper250>(nes, c);
    case 262: return std::make_unique<Mapper262>(nes, c);
    case 406: return std::make_unique<Mapper406>(nes, c);
    case 451: return std::make_unique<Mapper451>(nes, c);
    case 512: return std::make_unique<Mapper512>(nes, c);
    case 516: return std::make_unique<Mapper516>(nes, c);
    case 534: return std::make_unique<Mapper534>(nes, c);
    case 555: return std::make_unique<Mapper555>(nes, c);
    case 35: case 90: case 209: case 211: return std::make_unique<JyCompany>(nes, c);
    case 256: case 408: case 436: return std::make_unique<OneBus>(nes, c);
    default: return nullptr;
    }
}

} // namespace fast
