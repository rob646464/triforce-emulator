// Nintendo MMC5 (ExROM, mapper 5): PRG/CHR banking with separate sprite and
// background CHR sets, ExRAM (extra nametable / extended attributes / RAM),
// fill mode, vertical split, scanline IRQ (hardware-style detection from
// three identical consecutive nametable reads), 8x8 multiplier and audio.
#include <algorithm>

#include "mappers.h"

namespace fast {

namespace {

constexpr float kApuSquare = 0.14937f;

const uint8_t kLengthTable[32] = {10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14,
                                  12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30};

struct Mmc5Pulse {
    uint8_t duty = 0, vol = 0, envDiv = 0, envVol = 0, length = 0, seq = 0;
    bool halt = false, constVol = false, envStart = false, enabled = false;
    uint16_t period = 0, timer = 0;
    void write(int r, uint8_t v) {
        switch (r) {
        case 0: duty = v >> 6; halt = v & 0x20; constVol = v & 0x10; vol = v & 15; break;
        case 2: period = uint16_t((period & 0x700) | v); break;
        case 3:
            period = uint16_t((period & 0xFF) | ((v & 7) << 8));
            if (enabled) length = kLengthTable[v >> 3];
            seq = 0; envStart = true;
            break;
        }
    }
    void clockTimer() {   // every APU cycle (2 CPU cycles)
        if (timer == 0) { timer = period; seq = (seq + 1) & 7; }
        else timer--;
    }
    void clockQuarter() {
        if (envStart) { envStart = false; envVol = 15; envDiv = vol; }
        else if (envDiv == 0) { envDiv = vol; if (envVol) envVol--; else if (halt) envVol = 15; }
        else envDiv--;
    }
    void clockHalf() { if (!halt && length) length--; }
    int out() const {
        static const uint8_t dutyTab[4][8] = {{0,1,0,0,0,0,0,0},{0,1,1,0,0,0,0,0},{0,1,1,1,1,0,0,0},{1,0,0,1,1,1,1,1}};
        if (!length || !dutyTab[duty][seq]) return 0;   // no sweep unit: no period muting
        return constVol ? vol : envVol;
    }
};

class Mmc5 : public BankedMapper {
public:
    Mmc5(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        uint32_t ram = c.prgRamSize ? c.prgRamSize : 0;
        if (ram) prgRam_.assign(std::max<uint32_t>(ram, 8192), 0);
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) {
            prgMode_ = 3; chrMode_ = 0; ramProt_[0] = ramProt_[1] = 0; exMode_ = 0; ntMap_ = 0;
            fillTile_ = 0; fillAttr_ = 0; ramBank_ = 0;
            prgRegs_[0] = prgRegs_[1] = prgRegs_[2] = prgRegs_[3] = 0xFF;
            for (auto& r : chrRegs_) r = 0;
            chrHi_ = 0; lastSetB_ = false;
            splitCtl_ = splitScroll_ = splitBank_ = 0;
            irqCompare_ = 0; irqEnabled_ = irqPending_ = inFrame_ = false; scanline_ = 0;
            mulA_ = mulB_ = 0xFF;
            std::fill(std::begin(exram_), std::end(exram_), uint8_t(0));
            p_[0] = p_[1] = Mmc5Pulse{}; pcm_ = 0; pcmCtl_ = 0; pcmIrq_ = false; quarter_ = 0; half_ = false;
        }
        updatePrg();
    }

    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a < 0x6000 || a >= 0xFFFA) settle(nes_.cpuCycles());
        if (a == 0xFFFA || a == 0xFFFB) { inFrame_ = false; lastNt_ = 0xFFFF; ntMatch_ = 0; irqPending_ = false; }
        if (a >= 0x5C00 && a < 0x6000) {
            if (exMode_ < 2) return false;
            v = exram_[a - 0x5C00];
            return true;
        }
        switch (a) {
        case 0x5204:
            v = uint8_t((v & 0x3F) | (irqPending_ ? 0x80 : 0) | (inFrame_ ? 0x40 : 0));
            irqPending_ = false;
            return true;
        case 0x5205: v = uint8_t(mulA_ * mulB_); return true;
        case 0x5206: v = uint8_t((mulA_ * mulB_) >> 8); return true;
        case 0x5010: v = uint8_t((v & 0x7E) | (pcmIrq_ ? 0x80 : 0) | (pcmCtl_ & 1)); pcmIrq_ = false; return true;
        case 0x5015: v = uint8_t((v & 0xFC) | (p_[0].length ? 1 : 0) | (p_[1].length ? 2 : 0)); return true;
        }
        if (a < 0x6000) return false;
        bool r = BankedMapper::cpuRead(a, v);
        if (r && a >= 0x8000 && a < 0xC000 && (pcmCtl_ & 1)) {
            if (v == 0) { if (pcmCtl_ & 0x80) pcmIrq_ = true; }
            else pcm_ = v;
        }
        return r;
    }

    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a == 0x2000) { largeSprites_ = v & 0x20; return; }
        if (a == 0x2001) { renderOn_ = v & 0x18; return; }
        if (a >= 0x5000 && a < 0x5016) { writeAudio(a, v); return; }
        if (a >= 0x5C00 && a < 0x6000) {
            settle(nes_.cpuCycles());
            if (exMode_ == 3) return;
            exram_[a - 0x5C00] = (exMode_ < 2 && !inFrame_) ? 0 : v;
            return;
        }
        if (a >= 0x6000) {
            if (ramProt_[0] == 2 && ramProt_[1] == 1) {
                int w = (a - 0x6000) >> 13;
                if (isRam_[w] && rdRam_[w]) rdRam_[w][a & 0x1FFF] = v;
            }
            return;
        }
        switch (a) {
        case 0x5100: prgMode_ = v & 3; updatePrg(); break;
        case 0x5101: chrMode_ = v & 3; break;
        case 0x5102: ramProt_[0] = v & 3; break;
        case 0x5103: ramProt_[1] = v & 3; break;
        case 0x5104: exMode_ = v & 3; break;
        case 0x5105: ntMap_ = v; break;
        case 0x5106: fillTile_ = v; break;
        case 0x5107: fillAttr_ = v & 3; break;
        case 0x5113: ramBank_ = v & 7; updatePrg(); break;
        case 0x5114: case 0x5115: case 0x5116: case 0x5117: prgRegs_[a - 0x5114] = v; updatePrg(); break;
        case 0x5130: chrHi_ = v & 3; break;
        case 0x5200: splitCtl_ = v; break;
        case 0x5201: splitScroll_ = v; break;
        case 0x5202: splitBank_ = v; break;
        case 0x5203: irqCompare_ = v; break;
        case 0x5204: irqEnabled_ = v & 0x80; break;
        case 0x5205: mulA_ = v; break;
        case 0x5206: mulB_ = v; break;
        default:
            if (a >= 0x5120 && a <= 0x512B) {
                chrRegs_[a - 0x5120] = uint16_t(v | (chrHi_ << 8));
                lastSetB_ = a >= 0x5128;
            }
            break;
        }
    }

    void cpuCycle() override {
        // Audio: pulses at the APU rate, envelopes/length at a fixed 240 Hz.
        if ((half_ = !half_)) { p_[0].clockTimer(); p_[1].clockTimer(); }
        if (++quarter_ >= 7457) {
            quarter_ = 0;
            p_[0].clockQuarter(); p_[1].clockQuarter();
            p_[0].clockHalf(); p_[1].clockHalf();   // 240 Hz for both on the MMC5
        }
    }

    bool irq() const override { return (irqPending_ && irqEnabled_) || (pcmIrq_ && (pcmCtl_ & 0x80)); }

    // /IRQ (while enabled and not yet low) needs as many more scanlines as the
    // counter says; one is counted at dot 2 of a line, and nowhere else while
    // no PPU register is accessed. Status reads and ExRAM writes synchronise.
    int ppuLag() const override {
        if (!irqEnabled_ || irqPending_ || irqCompare_ == 0) return 1 << 28;
        int lines = inFrame_ && irqCompare_ > scanline_ ? irqCompare_ - scanline_ : irqCompare_ + 1;
        const int dot = nes_.ppuDot();
        if (dot < 8) lines--;          // (this line's may still be coming)
        return lines <= 0 ? 0 : (339 - dot) * 4 + (lines - 1) * 340 * 4;
    }

    float audio() override {
        float s = float(p_[0].out() + p_[1].out()) * (kApuSquare / 15.0f);
        s += float(pcm_) * (kApuSquare * 2.0f / 255.0f);
        return s;
    }

    void ppuAddress(uint16_t) override {}

    uint8_t ppuRead(uint16_t addr) override {
        settle(uint64_t(nes_.ppuCycle()));
        lastRead_ = uint64_t(nes_.ppuCycle());
        int dot = nes_.ppuDot();
        bool spriteFetch = dot >= 257 && dot <= 320;
        if (addr >= 0x2000) {
            // Scanline detection: third consecutive read of the same nametable address.
            if (addr == lastNt_) {
                if (++ntMatch_ == 2) {
                    if (!inFrame_) { inFrame_ = true; scanline_ = 0; irqPending_ = false; }
                    else if (++scanline_ == irqCompare_) irqPending_ = true;
                }
            } else ntMatch_ = 0;
            lastNt_ = addr;
            return ntRead(addr, spriteFetch, dot);
        }
        lastNt_ = 0xFFFF; ntMatch_ = 0;
        if (inFrame_ && renderOn_ && !spriteFetch) {
            if (splitActive_) {
                int y = splitY();
                size_t off = size_t(splitBank_ % std::max(1, chrBanks1() / 4)) * 4096 + ((addr & 0xFF8) | (y & 7));
                return cart_.chr[off];
            }
            if (exMode_ == 1) {
                size_t bank = size_t(((exTile_ & 0x3F) | (chrHi_ << 6)) % std::max(1, chrBanks1() / 4));
                return cart_.chr[bank * 4096 + (addr & 0xFFF)];
            }
        }
        bool useB;
        if (!inFrame_ || !renderOn_) useB = lastSetB_;
        else useB = largeSprites_ && !spriteFetch;
        return chrByte(addr, useB);
    }

    void ppuWrite(uint16_t addr, uint8_t v) override {
        if (addr < 0x2000) {
            if (chrWritable_) cart_.chr[chrOffset(addr, lastSetB_) % cart_.chr.size()] = v;
            return;
        }
        int slot = (addr >> 10) & 3;
        switch ((ntMap_ >> (slot * 2)) & 3) {
        case 0: nes_.ciram()[addr & 0x3FF] = v; break;
        case 1: nes_.ciram()[0x400 | (addr & 0x3FF)] = v; break;
        case 2: if (exMode_ < 2) exram_[addr & 0x3FF] = v; break;
        case 3: break;
        }
    }

    // test access
    int scanlineCounter() const { return scanline_; }

private:
    // In-frame detection: cleared once 3 M2 cycles pass without a PPU read.
    // (Looked at only where it matters, with the CPU cycle number of then.)
    void settle(uint64_t cycle) {
        if (inFrame_ && int64_t(cycle - lastRead_) >= 3) { inFrame_ = false; lastNt_ = 0xFFFF; ntMatch_ = 0; }
    }
    int splitY() const {
        int y = splitLine_ + splitScroll_;
        while (y >= 240) y -= 240;
        return y;
    }
    uint8_t ntRead(uint16_t addr, bool spriteFetch, int dot) {
        bool attr = (addr & 0x3FF) >= 0x3C0;
        if (inFrame_ && renderOn_ && !spriteFetch) {
            if (!attr) {
                // Which tile column is being fetched (0..33; 32/33 are prefetch for next line).
                int tile, line = nes_.ppuScanline();
                if (dot >= 321) { tile = (dot - 321) / 8; line = line + 1; if (line >= 262) line = 0; }
                else tile = (dot - 1) / 8 + 2;
                if (line == 261) line = 0;
                bool en = splitCtl_ & 0x80, right = splitCtl_ & 0x40;
                int cnt = splitCtl_ & 0x1F;
                int col = tile & 31;
                splitActive_ = en && exMode_ < 2 && (right ? col >= cnt : col < cnt) && tile < 34;
                splitLine_ = line;
                splitTile_ = col;
                if (splitActive_) {
                    int y = splitY();
                    return exram_[(y / 8) * 32 + col];
                }
                if (exMode_ == 1) exTile_ = exram_[addr & 0x3FF];
            } else {
                if (splitActive_) {
                    int y = splitY();
                    uint8_t at = exram_[0x3C0 + (y / 32) * 8 + splitTile_ / 4];
                    int shift = ((y / 16) & 1) * 4 + ((splitTile_ / 2) & 1) * 2;
                    uint8_t p = (at >> shift) & 3;
                    return uint8_t(p * 0x55);
                }
                if (exMode_ == 1) { uint8_t p = exTile_ >> 6; return uint8_t(p * 0x55); }
            }
        }
        int slot = (addr >> 10) & 3;
        switch ((ntMap_ >> (slot * 2)) & 3) {
        case 0: return nes_.ciram()[addr & 0x3FF];
        case 1: return nes_.ciram()[0x400 | (addr & 0x3FF)];
        case 2: return exMode_ < 2 ? exram_[addr & 0x3FF] : 0;
        default: return attr ? uint8_t(fillAttr_ * 0x55) : fillTile_;
        }
    }
    size_t chrOffset(uint16_t addr, bool setB) const {
        size_t bank, size;
        if (!setB) {
            switch (chrMode_) {
            case 0: bank = chrRegs_[7]; size = 8192; break;
            case 1: bank = chrRegs_[addr < 0x1000 ? 3 : 7]; size = 4096; break;
            case 2: bank = chrRegs_[((addr >> 11) * 2) + 1]; size = 2048; break;
            default: bank = chrRegs_[addr >> 10]; size = 1024; break;
            }
        } else {
            // $5128-$512B serve both pattern tables.
            switch (chrMode_) {
            case 0: bank = chrRegs_[11]; size = 8192; break;
            case 1: bank = chrRegs_[11]; size = 4096; break;
            case 2: bank = chrRegs_[8 + (((addr >> 11) & 1) * 2) + 1]; size = 2048; break;
            default: bank = chrRegs_[8 + ((addr >> 10) & 3)]; size = 1024; break;
            }
        }
        return bank * size + (addr & (size - 1));
    }
    uint8_t chrByte(uint16_t addr, bool setB) const {
        return cart_.chr[chrOffset(addr, setB) % cart_.chr.size()];
    }
    void mapWindow(int w, uint8_t reg, bool forceRom, int sizeShift /*0=8K,1=16K,2=32K*/, int part) {
        bool rom = forceRom || (reg & 0x80);
        int bank = reg & 0x7F;
        bank = (bank & ~((1 << sizeShift) - 1)) + part;
        uint16_t cpu = uint16_t(0x6000 + w * 0x2000);
        isRam_[w] = !rom;
        if (rom) { mapPrg8(cpu, bank); rdRam_[w] = nullptr; }
        else {
            if (prgRam_.empty()) { unmapPrg(cpu); rdRam_[w] = nullptr; }
            else { mapPrgRam8(cpu, bank & 7, true, false); rdRam_[w] = rd_[w]; }
        }
    }
    void updatePrg() {
        // $6000: always RAM.
        isRam_[0] = true;
        if (prgRam_.empty()) { unmapPrg(0x6000); rdRam_[0] = nullptr; }
        else { mapPrgRam8(0x6000, ramBank_, true, false); rdRam_[0] = rd_[0]; }
        switch (prgMode_) {
        case 0: for (int i = 0; i < 4; i++) mapWindow(1 + i, prgRegs_[3], true, 2, i); break;
        case 1:
            mapWindow(1, prgRegs_[1], false, 1, 0); mapWindow(2, prgRegs_[1], false, 1, 1);
            mapWindow(3, prgRegs_[3], true, 1, 0); mapWindow(4, prgRegs_[3], true, 1, 1);
            break;
        case 2:
            mapWindow(1, prgRegs_[1], false, 1, 0); mapWindow(2, prgRegs_[1], false, 1, 1);
            mapWindow(3, prgRegs_[2], false, 0, 0); mapWindow(4, prgRegs_[3], true, 0, 0);
            break;
        case 3:
            mapWindow(1, prgRegs_[0], false, 0, 0); mapWindow(2, prgRegs_[1], false, 0, 0);
            mapWindow(3, prgRegs_[2], false, 0, 0); mapWindow(4, prgRegs_[3], true, 0, 0);
            break;
        }
    }
    void writeAudio(uint16_t a, uint8_t v) {
        switch (a) {
        case 0x5000: case 0x5002: case 0x5003: p_[0].write(a - 0x5000, v); break;
        case 0x5004: case 0x5006: case 0x5007: p_[1].write(a - 0x5004, v); break;
        case 0x5010: pcmCtl_ = v; break;
        case 0x5011: if (!(pcmCtl_ & 1) && v) pcm_ = v; break;
        case 0x5015:
            p_[0].enabled = v & 1; p_[1].enabled = v & 2;
            if (!p_[0].enabled) p_[0].length = 0;
            if (!p_[1].enabled) p_[1].length = 0;
            break;
        }
    }

    uint8_t prgMode_ = 3, chrMode_ = 0, ramProt_[2] = {}, exMode_ = 0, ntMap_ = 0, fillTile_ = 0, fillAttr_ = 0;
    uint8_t ramBank_ = 0, prgRegs_[4] = {}, chrHi_ = 0;
    uint16_t chrRegs_[12] = {};
    bool lastSetB_ = false, largeSprites_ = false, renderOn_ = false;
    uint8_t splitCtl_ = 0, splitScroll_ = 0, splitBank_ = 0;
    bool splitActive_ = false; int splitLine_ = 0, splitTile_ = 0;
    uint8_t irqCompare_ = 0; bool irqEnabled_ = false, irqPending_ = false, inFrame_ = false;
    int scanline_ = 0;
    uint16_t lastNt_ = 0xFFFF; int ntMatch_ = 0; uint64_t lastRead_ = 0;
    uint8_t exTile_ = 0;
    uint8_t mulA_ = 0xFF, mulB_ = 0xFF;
    uint8_t exram_[1024] = {};
    bool isRam_[5] = {};
    uint8_t* rdRam_[5] = {};
    Mmc5Pulse p_[2];
    uint8_t pcm_ = 0, pcmCtl_ = 0; bool pcmIrq_ = false;
    int quarter_ = 0; bool half_ = false;
};

} // namespace

std::unique_ptr<Mapper> makeMmc5(Nes& nes, common::Cart& cart) { return std::make_unique<Mmc5>(nes, cart); }

} // namespace fast
