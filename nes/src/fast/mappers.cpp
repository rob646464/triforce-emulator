// Cartridge boards for the fast core: the common discrete-logic boards plus
// MMC1, MMC2/MMC4 and MMC3/MMC6. Expansion-audio mappers, MMC5 and the FDS
// live in their own files (see mappers.h).
#include "mappers.h"

#include <algorithm>
#include <cstdlib>

namespace fast {

using common::Mirroring;

// ======================================================================
// BankedMapper
// ======================================================================
BankedMapper::BankedMapper(Nes& nes, common::Cart& cart) : Mapper(nes, cart), mirr_(cart.mirroring) {
    chrWritable_ = cart.chrRam;
    if (cart_.chr.empty()) { cart_.chr.assign(8192, 0); chrWritable_ = true; }
    if (!cart_.prg.empty()) mapPrg32(0);
    mapChr8(0);
}

static int wrapBank(int bank, int count) {
    if (count <= 0) return 0;
    bank %= count;
    if (bank < 0) bank += count;
    return bank;
}

void BankedMapper::mapPrg8(uint16_t cpuAddr, int bank) {
    int w = (cpuAddr - 0x6000) >> 13;
    if (cart_.prg.empty()) { rd_[w] = nullptr; wr_[w] = nullptr; return; }
    rd_[w] = cart_.prg.data() + size_t(wrapBank(bank, prgBanks8())) * 8192;
    wr_[w] = nullptr;
}
void BankedMapper::mapPrg16(uint16_t cpuAddr, int bank) {
    if (bank < 0) bank = wrapBank(bank, std::max(1, prgBanks8() / 2));
    mapPrg8(cpuAddr, bank * 2);
    mapPrg8(cpuAddr + 0x2000, bank * 2 + 1);
}
void BankedMapper::mapPrg32(int bank) {
    if (bank < 0) bank = wrapBank(bank, std::max(1, prgBanks8() / 4));
    for (int i = 0; i < 4; i++) mapPrg8(0x8000 + i * 0x2000, bank * 4 + i);
}
void BankedMapper::mapPrgRam8(uint16_t cpuAddr, int bank, bool readable, bool writable) {
    int w = (cpuAddr - 0x6000) >> 13;
    if (prgRam_.empty()) { rd_[w] = wr_[w] = nullptr; return; }
    int n = int((prgRam_.size() + 8191) / 8192);
    uint8_t* p = prgRam_.data() + size_t(wrapBank(bank, n)) * 8192;
    rd_[w] = readable ? p : nullptr;
    wr_[w] = writable ? p : nullptr;
}
void BankedMapper::unmapPrg(uint16_t cpuAddr) {
    int w = (cpuAddr - 0x6000) >> 13;
    rd_[w] = wr_[w] = nullptr;
}

void BankedMapper::mapChr1(uint16_t ppuAddr, int bank) {
    chr_[(ppuAddr >> 10) & 7] = cart_.chr.data() + size_t(wrapBank(bank, chrBanks1())) * 1024;
}
void BankedMapper::mapChr2(uint16_t ppuAddr, int bank) {
    mapChr1(ppuAddr, bank * 2); mapChr1(ppuAddr + 0x400, bank * 2 + 1);
}
void BankedMapper::mapChr4(uint16_t ppuAddr, int bank) {
    for (int i = 0; i < 4; i++) mapChr1(ppuAddr + i * 0x400, bank * 4 + i);
}
void BankedMapper::mapChr8(int bank) {
    for (int i = 0; i < 8; i++) mapChr1(i * 0x400, bank * 8 + i);
}

bool BankedMapper::cpuRead(uint16_t addr, uint8_t& v) {
    if (addr < 0x6000) return false;
    const uint8_t* p = rd_[(addr - 0x6000) >> 13];
    if (!p) return false;
    v = p[addr & 0x1FFF];
    return true;
}

void BankedMapper::cpuWrite(uint16_t addr, uint8_t v) {
    if (addr < 0x6000) return;
    uint8_t* p = wr_[(addr - 0x6000) >> 13];
    if (p) p[addr & 0x1FFF] = v;
}

uint8_t BankedMapper::ppuRead(uint16_t addr) {
    if (addr < 0x2000) return chr_[addr >> 10][addr & 0x3FF];
    return ciramAt(addr, mirr_);
}

void BankedMapper::ppuWrite(uint16_t addr, uint8_t v) {
    if (addr < 0x2000) { if (chrWritable_) chr_[addr >> 10][addr & 0x3FF] = v; return; }
    ciramAt(addr, mirr_) = v;
}

// ======================================================================
// 0: NROM (Family BASIC has battery-backed RAM at $6000)
// ======================================================================
namespace {

class Nrom : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Nrom(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        // Only Family BASIC has RAM on an NROM-style board (2 or 4 KiB,
        // mirrored through $6000-$7FFF, battery backed).
        if (c.battery) {
            uint32_t sz = 2048;
            while (sz < c.prgRamSize && sz < 8192) sz <<= 1;
            prgRam_.assign(sz, 0);
        }
        mapPrg32(0);
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x6000 && a < 0x8000) {
            if (prgRam_.empty()) return false;
            v = prgRam_[a & (prgRam_.size() - 1)];
            return true;
        }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x6000 && a < 0x8000 && !prgRam_.empty()) prgRam_[a & (prgRam_.size() - 1)] = v;
    }
};

// ======================================================================
// 2: UxROM   3: CNROM   7: AxROM   11: Color Dreams   13: CPROM
// 34: BNROM / NINA-001   66: GxROM   71: Camerica BF909x
// ======================================================================
class Uxrom : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Uxrom(Nes& n, common::Cart& c) : BankedMapper(n, c), conflicts_(c.submapper == 2) { reset(true); }
    void reset(bool hard) override { if (hard) { bank_ = 0; } update(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        if (conflicts_) v = busConflict(a, v);
        bank_ = v; update();
    }
private:
    void update() { mapPrg16(0x8000, bank_); mapPrg16(0xC000, -1); }
    bool conflicts_; uint8_t bank_ = 0;
};

class Cnrom : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Cnrom(Nes& n, common::Cart& c) : BankedMapper(n, c), conflicts_(c.submapper == 2) { mapPrg32(0); mapChr8(0); }
    void reset(bool hard) override { if (hard) mapChr8(0); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        if (conflicts_) v = busConflict(a, v);
        mapChr8(v);
    }
private:
    bool conflicts_;
};

class Axrom : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Axrom(Nes& n, common::Cart& c) : BankedMapper(n, c), conflicts_(c.submapper == 2) { reset(true); }
    void reset(bool hard) override { if (hard) write(0); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        if (conflicts_) v = busConflict(a, v);
        write(v);
    }
private:
    void write(uint8_t v) { mapPrg32(v & 0x0F); mirr_ = (v & 0x10) ? Mirroring::SingleB : Mirroring::SingleA; }
    bool conflicts_;
};

class ColorDreams : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    // Some boards have no bus conflicts (the register is written through a
    // 74LS-buffered decoder): Raid 2020 (Beta) writes $01 over a $C0 byte.
    ColorDreams(Nes& n, common::Cart& c) : BankedMapper(n, c), conflicts_(c.crc32 != 0xEB4D468B) { reset(true); }
    void reset(bool hard) override { if (hard) { mapPrg32(0); mapChr8(0); } }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        if (conflicts_) v = busConflict(a, v);
        mapPrg32(v & 3); mapChr8(v >> 4);
    }
    bool conflicts_;
};

class Cprom : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Cprom(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        if (cart_.chr.size() < 16384) cart_.chr.resize(16384, 0);
        chrWritable_ = true;
        reset(true);
    }
    void reset(bool hard) override { if (hard) { mapPrg32(0); mapChr4(0x0000, 0); mapChr4(0x1000, 0); } }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        v = busConflict(a, v);
        mapChr4(0x1000, v & 3);
    }
};

// Mapper 34: BNROM (32 KiB PRG switch at $8000-$FFFF, bus conflicts, CHR-RAM)
// or NINA-001 ($7FFD-$7FFF registers, 8 KiB PRG-RAM, CHR-ROM 4 KiB banks).
class Mapper34 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Mapper34(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        nina_ = c.submapper == 1 || (c.submapper == 0 && !c.chrRam && c.chr.size() > 8192);
        if (nina_) { prgRam_.assign(8192, 0); mapPrgRam8(0x6000, 0, true, true); }
        reset(true);
    }
    void reset(bool hard) override {
        if (!hard) return;
        mapPrg32(0);
        if (nina_) { mapChr4(0x0000, 0); mapChr4(0x1000, 1); } else mapChr8(0);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (nina_) {
            BankedMapper::cpuWrite(a, v);   // the registers also write through to RAM
            if (a == 0x7FFD) mapPrg32(v & 1);
            else if (a == 0x7FFE) mapChr4(0x0000, v & 15);
            else if (a == 0x7FFF) mapChr4(0x1000, v & 15);
        } else if (a >= 0x8000) {
            mapPrg32(busConflict(a, v));
        }
    }
private:
    bool nina_ = false;
};

class Gxrom : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Gxrom(Nes& n, common::Cart& c) : BankedMapper(n, c) { reset(true); }
    void reset(bool hard) override { if (hard) { mapPrg32(0); mapChr8(0); } }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        v = busConflict(a, v);
        mapPrg32((v >> 4) & 3); mapChr8(v & 3);
    }
};

class Camerica : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Camerica(Nes& n, common::Cart& c) : BankedMapper(n, c), mirrorCtl_(c.submapper == 1) { reset(true); }
    void reset(bool hard) override { if (hard) { mapPrg16(0x8000, 0); mapPrg16(0xC000, -1); } }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0xC000) mapPrg16(0x8000, v);
        else if (a >= 0x9000 && a < 0xA000) {
            // BF9097 (Fire Hawk): one-screen mirroring select. iNES 1.0 images
            // do not say which chip is present, so the first write enables it.
            if (cart_.submapper == 0) mirrorCtl_ = true;
            if (mirrorCtl_) mirr_ = (v & 0x10) ? Mirroring::SingleB : Mirroring::SingleA;
        }
    }
private:
    bool mirrorCtl_;
};

// ======================================================================
// 1: MMC1 (SxROM). 155: MMC1A (PRG-RAM always enabled).
// ======================================================================
class Mmc1 : public BankedMapper {
public:
    // (A12 selects the CHR register whose upper bits bank PRG or PRG RAM: no
    // matter as long as both registers agree on those bits)
    bool ppuFree() const override { return !variant_ || !(ctrl_ & 0x10) || !((chr0_ ^ chr1_) & 0x1C); }
    Mmc1(Nes& n, common::Cart& c, bool mmc1a) : BankedMapper(n, c), mmc1a_(mmc1a) {
        uint32_t ram = c.prgRamSize ? c.prgRamSize : 0;
        if (ram) prgRam_.assign(std::max<uint32_t>(ram, 8192), 0);
        bool chr8k = cart_.chr.size() <= 8192;
        bigPrg_ = chr8k && c.prg.size() > 256 * 1024;                     // SUROM / SXROM
        ramBankShift_ = !chr8k ? -1 : prgRam_.size() >= 32768 ? 2 : prgRam_.size() >= 16384 ? 3 : -1;
        snrom_ = chr8k && !bigPrg_ && prgRam_.size() == 8192;              // CHR A16 -> PRG-RAM /CE
        variant_ = bigPrg_ || ramBankShift_ >= 0 || snrom_;
        reset(true);
    }
    void reset(bool hard) override {
        // The MMC1 has no reset input: only power on initialises it.
        if (hard) { shift_ = 0; count_ = 0; ctrl_ = 0x0C; chr0_ = chr1_ = prgReg_ = 0; lastWrite_ = ~0ull - 1; }
        update();
    }
    void cpuCycle() override { cycle_++; }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        // Writes on consecutive CPU cycles (RMW instructions): only the first counts.
        bool consecutive = cycle_ == lastWrite_ + 1;
        lastWrite_ = cycle_;
        if (consecutive) return;
        if (v & 0x80) { shift_ = 0; count_ = 0; ctrl_ |= 0x0C; update(); return; }
        shift_ |= (v & 1) << count_;
        if (++count_ < 5) return;
        switch ((a >> 13) & 3) {
        case 0: ctrl_ = shift_; break;
        case 1: chr0_ = shift_; break;
        case 2: chr1_ = shift_; break;
        case 3: prgReg_ = shift_; break;
        }
        shift_ = 0; count_ = 0;
        update();
    }
    void ppuAddress(uint16_t addr) override {
        if (!variant_ || !(ctrl_ & 0x10)) return;
        bool a12 = addr & 0x1000;
        if (a12 != a12_) { a12_ = a12; update(); }
    }
    // test access
    uint8_t ctrl() const { return ctrl_; }

private:
    void update() {
        switch (ctrl_ & 3) {
        case 0: mirr_ = Mirroring::SingleA; break;
        case 1: mirr_ = Mirroring::SingleB; break;
        case 2: mirr_ = Mirroring::Vertical; break;
        case 3: mirr_ = Mirroring::Horizontal; break;
        }
        // CHR A16..A12 outputs: from CHR reg 0 in 8 KiB mode, else selected by PPU A12.
        uint8_t active = ((ctrl_ & 0x10) && a12_) ? chr1_ : chr0_;
        int outer = bigPrg_ ? (active & 0x10) : 0;      // 256 KiB PRG half (16 KiB units)
        int bank = prgReg_ & 0x0F;
        switch ((ctrl_ >> 2) & 3) {
        case 0: case 1: mapPrg32((outer | (bank & 0x0E)) >> 1); break;
        case 2: mapPrg16(0x8000, outer); mapPrg16(0xC000, outer | bank); break;
        case 3: mapPrg16(0x8000, outer | bank); mapPrg16(0xC000, outer | 0x0F); break;
        }
        // SEROM/SHROM/SH1ROM (submapper 5; the only MMC1 boards with 32 KiB PRG):
        // PRG A14 is wired to CPU A14, the MMC1's PRG outputs are unused.
        if (cart_.prg.size() <= 32768) mapPrg32(0);
        if (ctrl_ & 0x10) { mapChr4(0x0000, chr0_); mapChr4(0x1000, chr1_); }
        else mapChr8(chr0_ >> 1);
        bool ramOn = mmc1a_ || !(prgReg_ & 0x10);
        if (snrom_ && (active & 0x10)) ramOn = false;
        int ramBank = ramBankShift_ >= 0 ? (active >> ramBankShift_) & (ramBankShift_ == 2 ? 3 : 1) : 0;
        if (prgRam_.empty()) unmapPrg(0x6000);
        else mapPrgRam8(0x6000, ramBank, ramOn, ramOn);
    }
    bool mmc1a_;
    bool bigPrg_ = false, snrom_ = false, variant_ = false;
    int ramBankShift_ = -1;
    uint8_t shift_ = 0, count_ = 0, ctrl_ = 0x0C, chr0_ = 0, chr1_ = 0, prgReg_ = 0;
    uint64_t cycle_ = 0, lastWrite_ = ~0ull - 1;
    bool a12_ = false;
};

// ======================================================================
// 9: MMC2 (PxROM)   10: MMC4 (FxROM)
// ======================================================================
class Mmc2 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Mmc2(Nes& n, common::Cart& c, bool mmc4) : BankedMapper(n, c), mmc4_(mmc4) {
        if (mmc4_) { prgRam_.assign(8192, 0); mapPrgRam8(0x6000, 0, true, true); }
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) { prg_ = 0; for (auto& r : chr_regs_) r = 0; latch_[0] = latch_[1] = 1; }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        switch (a >> 12) {
        case 0xA: prg_ = v & 0x0F; break;
        case 0xB: chr_regs_[0] = v & 0x1F; break;
        case 0xC: chr_regs_[1] = v & 0x1F; break;
        case 0xD: chr_regs_[2] = v & 0x1F; break;
        case 0xE: chr_regs_[3] = v & 0x1F; break;
        case 0xF: mirr_ = (v & 1) ? Mirroring::Horizontal : Mirroring::Vertical; break;
        default: return;
        }
        update();
    }
    uint8_t ppuRead(uint16_t addr) override {
        uint8_t v = BankedMapper::ppuRead(addr);
        // The latch switches after the fetch that triggered it.
        if (addr < 0x2000) {
            uint16_t t = addr & 0x0FF8, p = addr & 0x1000;
            bool exact0 = !mmc4_ && p == 0;
            if (exact0) {
                if (addr == 0x0FD8) { latch_[0] = 0; update(); }
                else if (addr == 0x0FE8) { latch_[0] = 1; update(); }
            } else {
                if (t == 0x0FD8) { latch_[p ? 1 : 0] = 0; update(); }
                else if (t == 0x0FE8) { latch_[p ? 1 : 0] = 1; update(); }
            }
        }
        return v;
    }
private:
    void update() {
        if (mmc4_) { mapPrg16(0x8000, prg_); mapPrg16(0xC000, -1); }
        else { mapPrg8(0x8000, prg_); mapPrg8(0xA000, -3); mapPrg8(0xC000, -2); mapPrg8(0xE000, -1); }
        mapChr4(0x0000, chr_regs_[latch_[0]]);
        mapChr4(0x1000, chr_regs_[2 + latch_[1]]);
    }
    bool mmc4_;
    uint8_t prg_ = 0, chr_regs_[4] = {}, latch_[2] = {1, 1};
};


// ======================================================================
// MMC3-based boards
//   118: TxSROM (CHR bank bit 7 drives CIRAM A10)
//   119: TQROM (CHR bank bit 6 selects 8 KiB CHR-RAM)
//   37, 47: Nintendo multicarts (outer bank at $6000-$7FFF)
// ======================================================================
class Mmc3Variant : public Mmc3 {
public:
    Mmc3Variant(Nes& n, common::Cart& c, int kind) : Mmc3(n, c), kind_(kind) {
        if (kind_ == 119 || kind_ == 192 || kind_ == 194 || kind_ == 74 || kind_ == 191) chrRam_.assign(8192, 0);
        if (kind_ == 37 || kind_ == 47 || kind_ == 115 || kind_ == 189) prgRam_.clear();
        update();
    }
    void reset(bool hard) override { if (hard) { outer_ = 0; outer2_ = 0; for (auto& e : ex_) e = 0; } Mmc3::reset(hard); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (kind_ == 115 && a >= 0x6000 && a < 0x8000) { if (a & 1) outer2_ = v; else outer_ = v; update(); return; }
        if (kind_ == 189 && a >= 0x4120 && a < 0x8000) { outer_ = v; update(); return; }
        if (kind_ == 268 && a >= (cart_.submapper == 1 ? 0x5000 : 0x6000) && a < (cart_.submapper == 1 ? 0x6000 : 0x8000)) {
            if ((ex_[3] & 0x90) != 0x80) { ex_[a & 3] = v; update(); }
            if (a < 0x6000) return;
        }
        if ((kind_ == 37 || kind_ == 47) && a >= 0x6000 && a < 0x8000) {
            if ((ramCtl_ & 0x80) && !(ramCtl_ & 0x40)) { outer_ = v; update(); }
            return;
        }
        Mmc3::cpuWrite(a, v);
    }
    uint8_t ppuRead(uint16_t addr) override {
        if (addr >= 0x2000 && kind_ == 118) return nt(addr);
        return Mmc3::ppuRead(addr);
    }
    void ppuWrite(uint16_t addr, uint8_t v) override {
        if (addr >= 0x2000 && kind_ == 118) { nt(addr) = v; return; }
        if (addr < 0x2000 && !chrRam_.empty()) { if (isRam_[addr >> 10]) chr_[addr >> 10][addr & 0x3FF] = v; return; }
        Mmc3::ppuWrite(addr, v);
    }
protected:
    void prgMap(uint16_t addr, int bank, int fixed) override {
        if (kind_ == 37) {
            bool q = outer_ & 4;
            if (!q) bank = (bank & 7) | ((outer_ & 3) == 3 ? 8 : 0);
            else bank = (bank & 0x0F) | 0x10;
            mapPrg8(addr, bank);
        } else if (kind_ == 47) {
            mapPrg8(addr, (bank & 0x0F) | ((outer_ & 1) << 4));
        } else if (kind_ == 115 && (outer_ & 0x80)) {
            int slot = (addr - 0x8000) >> 13;
            if (outer_ & 0x20) mapPrg8(addr, ((outer_ & 0x0F) >> 1) * 4 + slot);
            else mapPrg8(addr, (outer_ & 0x0F) * 2 + (slot & 1));
        } else if (kind_ == 268) {
            // COOLBOY / MINDKIDS (after FCEUX; the "weird" modes are not emulated)
            if (fixed) bank = 0x100 + fixed;
            int mask = ((0x3F | (ex_[1] & 0x40) | ((ex_[1] & 0x20) << 2)) ^ ((ex_[0] & 0x40) >> 2)) ^ ((ex_[1] & 0x80) >> 2);
            int base = (ex_[0] & 0x07) | ((ex_[1] & 0x10) >> 1) | ((ex_[1] & 0x0C) << 2) | ((ex_[0] & 0x30) << 2);
            if (!(ex_[3] & 0x10)) mapPrg8(addr, ((base << 4) & ~mask) | (bank & mask));
            else {
                mask &= 0xF0;
                int emask = (ex_[1] & 2) ? (ex_[3] & 0x0C) | ((addr & 0x4000) >> 13) : ex_[3] & 0x0E;
                mapPrg8(addr, ((base << 4) & ~mask) | (bank & mask) | emask | ((addr & 0x2000) >> 13));
            }
        } else if (kind_ == 189) {
            int slot = (addr - 0x8000) >> 13;
            mapPrg8(addr, ((outer_ | (outer_ >> 4)) & 7) * 4 + slot);
        } else Mmc3::prgMap(addr, bank, fixed);
    }
    void chrMap(uint16_t addr, int bank) override {
        int w = (addr >> 10) & 7;
        win_[w] = uint8_t(bank);
        isRam_[w] = false;
        if (kind_ == 119 && (bank & 0x40)) { chr_[w] = chrRam_.data() + (bank & 7) * 1024; isRam_[w] = true; return; }
        if (kind_ == 119) bank &= 0x3F;
        int ramBank = -1;
        if (kind_ == 192 && bank >= 8 && bank <= 11) ramBank = bank & 3;
        if (kind_ == 194 && bank <= 1) ramBank = bank & 1;
        if (kind_ == 74 && (bank == 8 || bank == 9)) ramBank = bank & 1;
        if (kind_ == 191 && (bank & 0x80)) ramBank = bank & 1;
        if (ramBank >= 0) { chr_[w] = chrRam_.data() + ramBank * 1024; isRam_[w] = true; return; }
        if (kind_ == 115) bank |= (outer2_ & 1) << 8;
        if (kind_ == 268) {
            int mask = 0xFF ^ (ex_[0] & 0x80);
            if (ex_[3] & 0x10) bank = (bank & 0x80 & mask) | (((ex_[0] & 0x08) << 4) & ~mask) | ((ex_[2] & 0x0F) << 3) | ((addr >> 10) & 7);
            else bank = (bank & mask) | (((ex_[0] & 0x08) << 4) & ~mask);
        }
        if (kind_ == 37) bank = (bank & 0x7F) | ((outer_ & 4) << 5);
        if (kind_ == 47) bank = (bank & 0x7F) | ((outer_ & 1) << 7);
        mapChr1(addr, bank);
    }
private:
    uint8_t& nt(uint16_t addr) {
        int i = (addr >> 10) & 3;
        return nes_.ciram()[((win_[i] >> 7) << 10) | (addr & 0x3FF)];
    }
    int kind_;
    uint8_t outer_ = 0, outer2_ = 0, win_[8] = {}, ex_[4] = {};
    bool isRam_[8] = {};
    std::vector<uint8_t> chrRam_;
};

// ======================================================================
// 64: Tengen RAMBO-1   158: RAMBO-1 with TxSROM-style nametables
// ======================================================================
class Rambo1 : public BankedMapper {
public:
    Rambo1(Nes& n, common::Cart& c, bool ntCtl) : BankedMapper(n, c), ntCtl_(ntCtl) {
        prgRam_.clear();
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) {
            for (auto& r : r_) r = 0;
            sel_ = 0; latch_ = counter_ = 0; reload_ = enabled_ = pending_ = cycleMode_ = false;
            a12_ = false; m2Low_ = 0; prescaler_ = 0; delay_ = 0;
        }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        switch (a & 0xE001) {
        case 0x8000: sel_ = v; break;
        case 0x8001: r_[sel_ & 0x0F] = v; break;
        case 0xA000:
            if (cart_.mirroring != Mirroring::FourScreen) mirr_ = (v & 1) ? Mirroring::Horizontal : Mirroring::Vertical;
            break;
        case 0xC000: latch_ = v; break;
        case 0xC001: cycleMode_ = v & 1; reload_ = true; prescaler_ = 0; break;
        case 0xE000: enabled_ = false; pending_ = false; delay_ = 0; break;
        case 0xE001: enabled_ = true; break;
        }
        update();
    }
    void cpuCycle() override {
        if (!a12_ && m2Low_ < 255) m2Low_++;
        if (delay_ && --delay_ == 0) pending_ = true;
        if (cycleMode_) { if (++prescaler_ >= 4) { prescaler_ = 0; clockIrq(1); } }
    }
    void ppuAddress(uint16_t addr) override {
        bool a12 = addr & 0x1000;
        if (a12 && !a12_ && m2Low_ >= 3 && !cycleMode_) clockIrq(2);
        if (!a12 && a12_) m2Low_ = 0;
        a12_ = a12;
    }
    bool irq() const override { return pending_; }
    uint8_t ppuRead(uint16_t addr) override {
        if (addr >= 0x2000 && ntCtl_) return nt(addr);
        return BankedMapper::ppuRead(addr);
    }
    void ppuWrite(uint16_t addr, uint8_t v) override {
        if (addr >= 0x2000 && ntCtl_) { nt(addr) = v; return; }
        BankedMapper::ppuWrite(addr, v);
    }
private:
    uint8_t& nt(uint16_t addr) { return nes_.ciram()[((win_[(addr >> 10) & 3] >> 7) << 10) | (addr & 0x3FF)]; }
    void clockIrq(int delay) {
        if (reload_) { counter_ = uint8_t(latch_ <= 1 ? latch_ + 1 : latch_ + 2); reload_ = false; }
        else if (counter_ == 0) counter_ = uint8_t(latch_ + 1);
        counter_--;
        if (counter_ == 0 && enabled_) delay_ = delay;
    }
    void chr(uint16_t a, int bank) { int w = (a >> 10) & 7; win_[w] = uint8_t(bank); mapChr1(a, bank); }
    void update() {
        if (sel_ & 0x40) { mapPrg8(0x8000, r_[15]); mapPrg8(0xA000, r_[6]); mapPrg8(0xC000, r_[7]); }
        else { mapPrg8(0x8000, r_[6]); mapPrg8(0xA000, r_[7]); mapPrg8(0xC000, r_[15]); }
        mapPrg8(0xE000, -1);
        uint16_t inv = (sel_ & 0x80) ? 0x1000 : 0;
        if (sel_ & 0x20) { chr(0x0000 ^ inv, r_[0]); chr(0x0400 ^ inv, r_[8]); chr(0x0800 ^ inv, r_[1]); chr(0x0C00 ^ inv, r_[9]); }
        else { chr(0x0000 ^ inv, r_[0] & 0xFE); chr(0x0400 ^ inv, r_[0] | 1); chr(0x0800 ^ inv, r_[1] & 0xFE); chr(0x0C00 ^ inv, r_[1] | 1); }
        for (int i = 0; i < 4; i++) chr(uint16_t((0x1000 + i * 0x400) ^ inv), r_[2 + i]);
    }
    bool ntCtl_;
    uint8_t r_[16] = {}, sel_ = 0, latch_ = 0, counter_ = 0, win_[8] = {};
    bool reload_ = false, enabled_ = false, pending_ = false, cycleMode_ = false, a12_ = false;
    uint8_t m2Low_ = 0; int prescaler_ = 0, delay_ = 0;
};

// ======================================================================
// Namco 108 family: 206 (DxROM), 88, 154, 76, 95
// ======================================================================
class Namco108 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Namco108(Nes& n, common::Cart& c, int kind) : BankedMapper(n, c), kind_(kind) {
        prgRam_.clear();
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) { for (auto& r : r_) r = 0; sel_ = 0; if (kind_ == 154) mirr_ = Mirroring::SingleA; }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        if (kind_ == 154) mirr_ = (v & 0x40) ? Mirroring::SingleB : Mirroring::SingleA;
        if (a >= 0xA000) return;
        if (a & 1) r_[sel_ & 7] = v; else sel_ = v;
        update();
    }
    uint8_t ppuRead(uint16_t addr) override {
        if (addr >= 0x2000 && kind_ == 95) return nt(addr);
        return BankedMapper::ppuRead(addr);
    }
    void ppuWrite(uint16_t addr, uint8_t v) override {
        if (addr >= 0x2000 && kind_ == 95) { nt(addr) = v; return; }
        BankedMapper::ppuWrite(addr, v);
    }
private:
    uint8_t& nt(uint16_t addr) {
        int page = (r_[(addr & 0x800) ? 1 : 0] >> 5) & 1;
        return nes_.ciram()[(page << 10) | (addr & 0x3FF)];
    }
    void update() {
        mapPrg8(0x8000, r_[6] & 0x0F); mapPrg8(0xA000, r_[7] & 0x0F);
        mapPrg8(0xC000, -2); mapPrg8(0xE000, -1);
        if (kind_ == 76) {
            for (int i = 0; i < 4; i++) mapChr2(uint16_t(i * 0x800), r_[2 + i]);
            return;
        }
        int lo = (kind_ == 88 || kind_ == 154) ? 0x3F : kind_ == 95 ? 0x1F : 0xFF;
        int hi = (kind_ == 88 || kind_ == 154) ? 0x40 : 0;
        mapChr2(0x0000, (r_[0] & lo) >> 1);
        mapChr2(0x0800, (r_[1] & lo) >> 1);
        for (int i = 0; i < 4; i++) mapChr1(uint16_t(0x1000 + i * 0x400), r_[2 + i] | hi);
    }
    int kind_;
    uint8_t r_[8] = {}, sel_ = 0;
};

} // namespace

// ======================================================================
static std::unique_ptr<Mapper> createMapperImpl(Nes& nes, common::Cart& cart, std::string* err);

// Battery-backed SRAM has no defined power-on content; a fresh cartridge
// without a save file gets a deterministic 00 00 00 00 FF FF FF FF ...
// pattern. All-$00 breaks Famicom Jump II (hangs at $C6F2, nesdev "Game
// bugs"); the core's FF FF FF FF 00 00 00 00 order breaks homebrew that
// treats a nonzero first byte as an existing save (Isle Quest v0.1b/c
// test $6000 != 0). This order satisfies both: zero at the start of each
// 8-byte group, nonzero data in the bank. A loaded save file overwrites it
// (frontend: copy into saveRam() after loadCart). Serial EEPROMs (Bandai
// 16/157/159) and flash keep their own erased state.
static void fillPowerOnSram(Mapper& m, common::Cart& cart) {
    if (cart.mapper == 16 || cart.mapper == 157 || cart.mapper == 159) return;
    std::vector<uint8_t>* s = m.saveRam();
    if (!s || s == &cart.prg) return;
    for (size_t i = 0; i < s->size(); i++) (*s)[i] = (i & 4) ? 0xFF : 0x00;
}

std::unique_ptr<Mapper> createMapper(Nes& nes, common::Cart& cart, std::string* err) {
    auto m = createMapperImpl(nes, cart, err);
    if (m && !cart.isFds) fillPowerOnSram(*m, cart);
    return m;
}

static std::unique_ptr<Mapper> createMapperImpl(Nes& nes, common::Cart& cart, std::string* err) {
    if (cart.isFds) return makeFdsMapper(nes, cart, err);
    if (cart.prg.empty()) { if (err) *err = "cartridge has no PRG-ROM"; return nullptr; }
    if (auto m = makeLockOnMapper(nes, cart)) return m;   // Game Genie, PAR, 68, 188
    switch (cart.mapper) {
    case 0: return std::make_unique<Nrom>(nes, cart);
    case 1: return std::make_unique<Mmc1>(nes, cart, false);
    case 155: return std::make_unique<Mmc1>(nes, cart, true);
    case 2: return std::make_unique<Uxrom>(nes, cart);
    case 3: return std::make_unique<Cnrom>(nes, cart);
    case 4: { auto m = std::make_unique<Mmc3>(nes, cart); m->mayLag_ = true; return m; }
    case 5: return makeMmc5(nes, cart);
    case 7: return std::make_unique<Axrom>(nes, cart);
    case 9: return std::make_unique<Mmc2>(nes, cart, false);
    case 10: return std::make_unique<Mmc2>(nes, cart, true);
    case 11: return std::make_unique<ColorDreams>(nes, cart);
    case 13: return std::make_unique<Cprom>(nes, cart);
    case 19: return makeN163(nes, cart);
    case 24: return makeVrc6(nes, cart, false);
    case 26: return makeVrc6(nes, cart, true);
    case 34: return std::make_unique<Mapper34>(nes, cart);
    case 66: return std::make_unique<Gxrom>(nes, cart);
    case 69: return makeFme7(nes, cart);
    case 71: return std::make_unique<Camerica>(nes, cart);
    case 85: return makeVrc7(nes, cart);
    case 118: case 119: case 37: case 47: case 115: case 248: case 189: case 192: case 194: case 74: case 191: case 268: return std::make_unique<Mmc3Variant>(nes, cart, cart.mapper == 248 ? 115 : cart.mapper);
    case 64: return std::make_unique<Rambo1>(nes, cart, false);
    case 158: return std::make_unique<Rambo1>(nes, cart, true);
    case 206: case 88: case 154: case 76: case 95: return std::make_unique<Namco108>(nes, cart, cart.mapper);
    default:
        if (auto m = makeExtraMapper(nes, cart)) return m;
        if (err) *err = "unsupported mapper " + std::to_string(cart.mapper);
        return nullptr;
    }
}

} // namespace fast
