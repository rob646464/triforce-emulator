// Shared mapper infrastructure for the fast core: a banked base class with
// 8 KiB CPU windows ($6000-$FFFF) and 1 KiB PPU windows ($0000-$1FFF), plus
// factory hooks for the mappers that live in their own translation units.
#pragma once
#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "nes.h"

namespace fast {

class BankedMapper : public Mapper {
public:
    BankedMapper(Nes& nes, common::Cart& cart);
    bool cpuRead(uint16_t addr, uint8_t& v) override;
    void cpuWrite(uint16_t addr, uint8_t v) override;   // PRG-RAM writes only
    uint8_t ppuRead(uint16_t addr) override;
    void ppuWrite(uint16_t addr, uint8_t v) override;
    std::vector<uint8_t>* saveRam() override {
        return (cart_.battery && !prgRam_.empty()) ? &prgRam_ : nullptr;
    }

protected:
    // ---- CPU side. Window index w = (addr - $6000) >> 13, 0..4.
    void mapPrg8(uint16_t cpuAddr, int bank);          // ROM, negative = from end
    void mapPrg16(uint16_t cpuAddr, int bank);
    void mapPrg32(int bank);
    void mapPrgRam8(uint16_t cpuAddr, int bank, bool readable, bool writable);
    void unmapPrg(uint16_t cpuAddr);                    // open bus
    int prgBanks8() const { return int(cart_.prg.size() / 8192); }
    // Byte of PRG-ROM currently visible at addr (for bus conflicts).
    uint8_t romAt(uint16_t addr) const {
        const uint8_t* p = rd_[(addr - 0x6000) >> 13];
        return p ? p[addr & 0x1FFF] : 0xFF;
    }
    uint8_t busConflict(uint16_t addr, uint8_t v) const { return v & romAt(addr); }

    // ---- PPU side (pattern tables)
    void mapChr1(uint16_t ppuAddr, int bank);
    void mapChr2(uint16_t ppuAddr, int bank);
    void mapChr4(uint16_t ppuAddr, int bank);
    void mapChr8(int bank);
    int chrBanks1() const { return int(cart_.chr.size() / 1024); }
    // Nametables: by default CIRAM through mirr_.
    common::Mirroring mirr_;

    uint8_t* rd_[5] = {};      // readable windows $6000,$8000,$A000,$C000,$E000
    uint8_t* wr_[5] = {};      // writable windows (PRG-RAM)
    uint8_t* chr_[8] = {};     // 1 KiB pattern windows
    bool chrWritable_ = false;
    std::vector<uint8_t> prgRam_;
};

// ======================================================================
// MMC3 (TxROM) and its clones. IRQ revisions (NES 2.0 submapper of mapper 4):
//   0: MMC3B/C (Sharp): IRQ whenever the counter is 0 after a clock
//   1: MMC6 (1 KiB internal RAM, revision-B IRQ)
//   3: MC-ACC (Acclaim): counts PPU A12 *falling* edges, prescaled by 8
//   4: MMC3A (NEC): no IRQ when the counter is reloaded with 0 except by $C001
// Derived boards override prgMap/chrMap/ramMap/mirrorMap. Bank values given
// to prgMap are the 8-bit MMC3 outputs: fixed banks are $FE/$FF.
// ======================================================================
class Mmc3 : public BankedMapper {
public:
    enum class IrqType { RevB, RevA, Acclaim };
    Mmc3(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        mmc6_ = c.mapper == 4 && c.submapper == 1;
        if (c.mapper == 4 && c.submapper == 4) irqType_ = IrqType::RevA;
        if (c.mapper == 4 && c.submapper == 3) irqType_ = IrqType::Acclaim;
        if (mmc6_) prgRam_.assign(1024, 0);
        else if (c.prgRamSize) prgRam_.assign(std::max<uint32_t>(c.prgRamSize, 8192), 0);
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) {
            r_[0] = 0; r_[1] = 2; r_[2] = 4; r_[3] = 5; r_[4] = 6; r_[5] = 7; r_[6] = 0; r_[7] = 1;
            sel_ = 0; ramCtl_ = 0x80; irqLatch_ = irqCounter_ = 0;
            // The mirroring latch powers up undefined: start from the header's.
            mirrReg_ = cart_.mirroring == common::Mirroring::Horizontal ? 1 : 0;
            irqReload_ = irqEnabled_ = irqPending_ = false;
            a12_ = false; a12Fall_ = int64_t(nes_.cpuCycles()); prescaler_ = 7;
        }
        update();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (mmc6_ && a >= 0x7000 && a < 0x8000) {
            // MMC6: 1 KiB internal RAM, two 512-byte halves, mirrored through $7000-$7FFF.
            if (!(sel_ & 0x20)) return false;
            bool hi = a & 0x200;
            bool rdLo = ramCtl_ & 0x20, rdHi = ramCtl_ & 0x80;
            if (!rdLo && !rdHi) return false;          // open bus
            if (hi ? rdHi : rdLo) v = prgRam_[a & 0x3FF]; else v = 0;
            return true;
        }
        if (mmc6_ && a < 0x8000) return false;
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) {
            if (mmc6_) {
                if (a >= 0x7000 && (sel_ & 0x20)) {
                    bool hi = a & 0x200;
                    bool rd = ramCtl_ & (hi ? 0x80 : 0x20), wr = ramCtl_ & (hi ? 0x40 : 0x10);
                    if (rd && wr) prgRam_[a & 0x3FF] = v;
                }
                return;
            }
            BankedMapper::cpuWrite(a, v);
            return;
        }
        regWrite(a, v);
    }
    void ppuAddress(uint16_t addr) override {
        bool a12 = addr & 0x1000;
        if (irqType_ == IrqType::Acclaim) {
            if (!a12 && a12_ && !(prescaler_++ & 7)) clockIrq();
            a12_ = a12;
            return;
        }
        if (a12 && !a12_) {
            // the A12 filter: at least 3 M2 falling edges while A12 was low
            if (nes_.ppuCycle() - a12Fall_ >= 3) clockIrq();
        } else if (!a12 && a12_) {
            a12Fall_ = nes_.ppuCycle();
        }
        a12_ = a12;
    }
    bool irq() const override { return irqPending_; }
    // Only the plain MMC3 (see the factory): /IRQ is the one thing the PPU
    // changes for the CPU. It cannot change while disabled or already low, and
    // otherwise takes as many clocks as the counter says, 3 CPU cycles apart
    // at the very least (the A12 filter).
    bool mayLag_ = false;
    int ppuLag() const override {
        if (!mayLag_) return 0;
        if (!irqEnabled_ || irqPending_) return 1 << 28;
        if (irqReload_ || irqCounter_ < 2 || irqType_ == IrqType::Acclaim) return 0;
        return (irqCounter_ - 1) * 36;
    }
    // test access
    uint8_t irqCounter() const { return irqCounter_; }
    // The MMC3's 8-bit PRG output for CPU slot 0..3 ($8000/$A000/$C000/$E000)
    // and CHR output for 1 KiB PPU slot 0..7.
    int prgBankAt(int slot) const {
        if ((sel_ & 0x40) && !(slot & 1)) slot ^= 2;
        return (slot & 2) ? 0xFE | (slot & 1) : r_[6 | (slot & 1)];
    }
    int chrBankAt(int slot) const {
        if (sel_ & 0x80) slot ^= 4;
        return (slot & 4) ? r_[slot - 2] : ((r_[slot >> 1] & 0xFE) | (slot & 1));
    }

protected:
    // Register write at $8000-$FFFF (address decoded with $E001).
    void regWrite(uint16_t a, uint8_t v) {
        switch (a & 0xE001) {
        case 0x8000:
            sel_ = v;
            if (mmc6_ && !(v & 0x20)) ramCtl_ = 0;
            break;
        case 0x8001: r_[sel_ & 7] = v; break;
        case 0xA000: mirrReg_ = v; break;
        case 0xA001:
            if (mmc6_) { if (sel_ & 0x20) ramCtl_ = v & 0xF0; }
            else ramCtl_ = v;
            break;
        case 0xC000: irqLatch_ = v; break;
        case 0xC001: irqCounter_ = 0; irqReload_ = true; prescaler_ = 7; break;
        case 0xE000: irqEnabled_ = false; irqPending_ = false; break;
        case 0xE001: irqEnabled_ = true; break;
        }
        update();
    }
    void clockIrq() {
        uint8_t old = irqCounter_;
        bool reloaded = irqReload_;
        if (irqCounter_ == 0 || irqReload_) { irqCounter_ = irqLatch_; irqReload_ = false; }
        else irqCounter_--;
        bool fire = irqCounter_ == 0 && irqEnabled_;
        if (irqType_ == IrqType::RevA) fire = fire && (old != 0 || reloaded);
        if (fire) irqPending_ = true;
    }
    // Variant hooks (MMC3-based boards).
    virtual void prgMap(uint16_t addr, int bank, int fixed) { mapPrg8(addr, fixed ? fixed : bank & 0x3F); }
    virtual void chrMap(uint16_t addr, int bank) { mapChr1(addr, bank); }
    virtual void ramMap() {
        if (prgRam_.empty()) unmapPrg(0x6000);
        else {
            // Clone ASICs (AX5202P etc.) have no WRAM enable bit.
            bool en = clone_ || (ramCtl_ & 0x80);
            mapPrgRam8(0x6000, 0, en, en && !(ramCtl_ & 0x40));
        }
    }
    virtual void mirrorMap() {
        if (cart_.mirroring != common::Mirroring::FourScreen)
            mirr_ = (mirrReg_ & 1) ? common::Mirroring::Horizontal : common::Mirroring::Vertical;
    }
    void update() {
        for (int s = 0; s < 4; s++) {
            int src = ((sel_ & 0x40) && !(s & 1)) ? s ^ 2 : s;
            int fixed = (src & 2) ? ((src & 1) ? -1 : -2) : 0;
            prgMap(uint16_t(0x8000 + s * 0x2000), prgBankAt(s), fixed);
        }
        for (int i = 0; i < 8; i++) chrMap(uint16_t(i * 0x400), chrBankAt(i));
        mirrorMap();
        if (!mmc6_) ramMap();
    }
    bool mmc6_ = false, clone_ = false;
    IrqType irqType_ = IrqType::RevB;
    uint8_t r_[8] = {}, sel_ = 0, ramCtl_ = 0x80, mirrReg_ = 0;
    uint8_t irqLatch_ = 0, irqCounter_ = 0;
    bool irqReload_ = false, irqEnabled_ = false, irqPending_ = false;
    bool a12_ = false;
    int64_t a12Fall_ = 0; uint8_t prescaler_ = 7;
};

// Mappers implemented in other translation units.
std::unique_ptr<Mapper> makeFdsMapper(Nes& nes, common::Cart& cart, std::string* err);
std::unique_ptr<Mapper> makeMmc5(Nes& nes, common::Cart& cart);
std::unique_ptr<Mapper> makeVrc6(Nes& nes, common::Cart& cart, bool swapA0A1);
std::unique_ptr<Mapper> makeVrc7(Nes& nes, common::Cart& cart);
std::unique_ptr<Mapper> makeFme7(Nes& nes, common::Cart& cart);
std::unique_ptr<Mapper> makeN163(Nes& nes, common::Cart& cart);
// mappers_extra.cpp: everything else (returns null if the mapper is unknown).
std::unique_ptr<Mapper> makeExtraMapper(Nes& nes, common::Cart& cart);
std::unique_ptr<Mapper> makeMoreMapper(Nes& nes, common::Cart& cart);    // mappers_more.cpp
std::unique_ptr<Mapper> makeMoreMapper2(Nes& nes, common::Cart& cart);   // mappers_more2.cpp
std::unique_ptr<Mapper> makeLockOnMapper(Nes& nes, common::Cart& cart);  // mappers_lockon.cpp

// VRC4/6/7 IRQ counter (prescaler 341/3 in scanline mode, or CPU cycle mode).
struct VrcIrq {
    uint8_t latch = 0, counter = 0;
    int prescaler = 341;
    bool enabled = false, enableAfterAck = false, cycleMode = false, pending = false;
    void writeControl(uint8_t v) {
        enableAfterAck = v & 1; enabled = v & 2; cycleMode = v & 4;
        if (enabled) { counter = latch; prescaler = 341; }
        pending = false;
    }
    void ack() { pending = false; enabled = enableAfterAck; }
    void clock() {
        if (!enabled) return;
        if (!cycleMode) {
            prescaler -= 3;
            if (prescaler > 0) return;
            prescaler += 341;
        }
        if (counter == 0xFF) { counter = latch; pending = true; }
        else counter++;
    }
};

} // namespace fast
