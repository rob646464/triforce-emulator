// Further cartridge boards for the fast core (everything not in mappers.cpp,
// mappers_audio.cpp, mmc5.cpp or fds.cpp). Reference: nesdev wiki mapper
// pages; where the wiki is vague, behaviour follows Mesen/FCEUX.
//
// Licensed boards: Konami VRC1/VRC2/VRC3/VRC4 (75, 22, 73, 21/23/25),
// Bandai FCG/LZ93D50 (16, 153, 157, 159) with 24C0x EEPROMs, Jaleco SS88006
// (18) and discrete Jaleco boards (72, 86, 87, 92, 140), Namco 175/340 (210),
// Taito TC0190/TC0690 (33, 48), X1-005 (80, 207), X1-017 (82), Irem G-101
// (32), H3001 (65), TAM-S1 (97), 78, Sunsoft-1/2/3/4 (184, 89, 93, 67, 68),
// Bandai 70/152, 94, 96 (Oeka Kids), 77, 180, 185, 188.
// Unlicensed boards: 15, 28, 30, 31, 36, 79/113/146, 111, 132/172/173,
// 133, 137/138/139/141, 148, 150/243, 177, 225/255, 228, 232, 234.
#include <algorithm>
#include <cstring>
#include <cstdlib>

#include "mappers.h"
#include "mappers_api.h"

namespace fast {

using common::Mirroring;

namespace {

const Mirroring kMirrVHAB[4] = {Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleA, Mirroring::SingleB};

// ======================================================================
// I2C serial EEPROMs on Bandai boards: 24C02 (256 bytes, standard device
// address byte, MSB first) and X24C01 (128 bytes, no device byte, the
// 7-bit word address and the data are sent LSB first).
// ======================================================================
struct I2cEeprom {
    std::vector<uint8_t> mem;
    bool c01 = false;
    enum Mode { Idle, Dev, Addr, Write, Read, ReadAck, AckOut } mode = Idle, next = Idle;
    uint8_t shift = 0, addr = 0;
    int bitn = 0;
    bool scl = true, sda = true, out = true;

    void init(int size, bool x24c01) { mem.assign(size_t(size), 0xFF); c01 = x24c01; }
    int bit(int n) const {
        uint8_t b = mem[addr % mem.size()];
        return c01 ? (b >> n) & 1 : (b >> (7 - n)) & 1;
    }
    void set(bool nscl, bool nsda) {
        if (scl && nscl && sda && !nsda) { mode = c01 ? Addr : Dev; bitn = 0; shift = 0; out = true; }
        else if (scl && nscl && !sda && nsda) { mode = Idle; out = true; }
        else if (!scl && nscl) rise(nsda);
        else if (scl && !nscl) fall();
        scl = nscl; sda = nsda;
    }
    void rise(bool d) {
        switch (mode) {
        case Dev: case Addr: case Write:
            if (c01) shift = uint8_t(shift | (d << bitn)); else shift = uint8_t((shift << 1) | d);
            if (++bitn < 8) return;
            if (mode == Dev) {
                if ((shift & 0xF0) != 0xA0) { mode = Idle; return; }
                next = (shift & 1) ? Read : Addr;
            } else if (mode == Addr) {
                if (c01) { addr = shift & 0x7F; next = (shift & 0x80) ? Read : Write; }
                else { addr = shift; next = Write; }
            } else {
                mem[addr % mem.size()] = shift;
                addr = c01 ? uint8_t((addr & 0x7C) | ((addr + 1) & 3)) : uint8_t((addr & 0xF8) | ((addr + 1) & 7));
                next = Write;
            }
            mode = AckOut; bitn = 0; shift = 0;
            return;
        case Read:
            if (++bitn == 8) mode = ReadAck;
            return;
        case ReadAck:
            if (!d) { addr = uint8_t(addr + 1); if (c01) addr &= 0x7F; bitn = 0; mode = Read; }
            else mode = Idle;
            return;
        default: return;
        }
    }
    void fall() {
        switch (mode) {
        case AckOut:
            // first falling edge: drive the ACK; the next one releases it
            if (out) { out = false; return; }
            out = true;
            mode = next; bitn = 0; shift = 0;
            if (mode == Read) out = bit(0);
            return;
        case Read: out = bitn < 8 ? bit(bitn) : true; return;
        case ReadAck: out = true; return;
        default: return;
        }
    }
};

// ======================================================================
// 21, 22, 23, 25: Konami VRC2 / VRC4. Address lines differ per board; for
// iNES 1.0 images both possible pairs are ORed together (as Mesen/FCEUX).
// ======================================================================
class Vrc24 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Vrc24(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        vrc2a_ = c.mapper == 22;
        if (c.mapper == 22 || (c.mapper == 23 && c.submapper == 3) || (c.mapper == 25 && c.submapper == 3)) vrc2_ = true;
        if (!vrc2_ && c.prgRamSize) prgRam_.assign(8192, 0);
        if (vrc2_ && c.battery) prgRam_.assign(8192, 0);
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) { prg_[0] = 0; prg_[1] = 1; swap_ = false; ramEn_ = false; for (auto& r : chrR_) r = 0; irq_ = VrcIrq{}; latch6000_ = 0; }
        update();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x6000 && a < 0x7000 && prgRam_.empty() && vrc2_) { v = uint8_t((v & 0xFE) | latch6000_); return true; }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) {
            if (a >= 0x6000 && a < 0x7000 && prgRam_.empty() && vrc2_) latch6000_ = v & 1;
            BankedMapper::cpuWrite(a, v);
            return;
        }
        int r = reg(a);
        switch (a & 0xF000) {
        case 0x8000: prg_[0] = v & 0x1F; break;
        case 0xA000: prg_[1] = v & 0x1F; break;
        case 0x9000:
            if (vrc2_) { mirr_ = (v & 1) ? Mirroring::Horizontal : Mirroring::Vertical; break; }
            if (r == 0) mirr_ = kMirrVHAB[v & 3];
            else if (r == 2) { swap_ = v & 2; ramEn_ = v & 1; }
            break;
        case 0xF000:
            if (vrc2_) return;
            if (r == 0) irq_.latch = uint8_t((irq_.latch & 0xF0) | (v & 0x0F));
            else if (r == 1) irq_.latch = uint8_t((irq_.latch & 0x0F) | (v << 4));
            else if (r == 2) irq_.writeControl(v);
            else irq_.ack();
            return;
        default: {   // $B000-$E003: CHR
            int idx = ((a >> 12) - 0xB) * 2 + (r >> 1);
            if (r & 1) chrR_[idx] = uint16_t((chrR_[idx] & 0x0F) | ((v & 0x1F) << 4));
            else chrR_[idx] = uint16_t((chrR_[idx] & 0x1F0) | (v & 0x0F));
            break;
        }
        }
        update();
    }
    void cpuCycle() override { if (!vrc2_) irq_.clock(); }
    bool irq() const override { return irq_.pending; }

private:
    int reg(uint16_t a) const {
        int lo, hi;
        int sub = cart_.submapper;
        // NES 2.0 submappers name the exact address lines.
        if (cart_.mapper == 21 && sub == 1) return ((a >> 1) & 1) | (((a >> 2) & 1) << 1);          // VRC4a
        if (cart_.mapper == 21 && sub == 2) return ((a >> 6) & 1) | (((a >> 7) & 1) << 1);          // VRC4c
        if (cart_.mapper == 23 && (sub == 1 || sub == 3)) return (a & 1) | (((a >> 1) & 1) << 1);   // VRC4f / VRC2b
        if (cart_.mapper == 23 && sub == 2) return ((a >> 2) & 1) | (((a >> 3) & 1) << 1);          // VRC4e
        if (cart_.mapper == 25 && (sub == 1 || sub == 3)) return ((a >> 1) & 1) | ((a & 1) << 1);   // VRC4b / VRC2c
        if (cart_.mapper == 25 && sub == 2) return ((a >> 3) & 1) | (((a >> 2) & 1) << 1);          // VRC4d
        switch (cart_.mapper) {
        case 21: lo = ((a >> 1) | (a >> 6)) & 1; hi = ((a >> 2) | (a >> 7)) & 1; break;
        case 22: lo = (a >> 1) & 1; hi = a & 1; break;
        case 23: lo = (a | (a >> 2)) & 1; hi = ((a >> 1) | (a >> 3)) & 1; break;
        default: lo = ((a >> 1) | (a >> 3)) & 1; hi = (a | (a >> 2)) & 1; break;   // 25
        }
        return lo | (hi << 1);
    }
    void update() {
        if (swap_) { mapPrg8(0x8000, -2); mapPrg8(0xC000, prg_[0]); }
        else { mapPrg8(0x8000, prg_[0]); mapPrg8(0xC000, -2); }
        mapPrg8(0xA000, prg_[1]);
        mapPrg8(0xE000, -1);
        for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), vrc2a_ ? chrR_[i] >> 1 : chrR_[i]);
        if (!prgRam_.empty()) {
            bool en = vrc2_ || ramEn_ || true;   // VRC4 games rely on $6000 RAM even with $9002.0 clear
            mapPrgRam8(0x6000, 0, en, en);
        }
    }
    bool vrc2_ = false, vrc2a_ = false, swap_ = false, ramEn_ = false;
    uint8_t prg_[2] = {0, 1}, latch6000_ = 0;
    uint16_t chrR_[8] = {};
    VrcIrq irq_;
};

// ======================================================================
// 75: Konami VRC1
// ======================================================================
class Vrc1 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Vrc1(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); reset(true); }
    void reset(bool hard) override { if (hard) { p_[0] = p_[1] = p_[2] = 0; c_[0] = c_[1] = 0; hi_ = 0; } update(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        switch (a & 0xF000) {
        case 0x8000: p_[0] = v & 0x0F; break;
        case 0x9000:
            hi_ = v;
            if (cart_.mirroring != Mirroring::FourScreen) mirr_ = (v & 1) ? Mirroring::Horizontal : Mirroring::Vertical;
            break;
        case 0xA000: p_[1] = v & 0x0F; break;
        case 0xC000: p_[2] = v & 0x0F; break;
        case 0xE000: c_[0] = v & 0x0F; break;
        case 0xF000: c_[1] = v & 0x0F; break;
        default: return;
        }
        update();
    }
private:
    void update() {
        mapPrg8(0x8000, p_[0]); mapPrg8(0xA000, p_[1]); mapPrg8(0xC000, p_[2]); mapPrg8(0xE000, -1);
        mapChr4(0x0000, c_[0] | ((hi_ & 2) << 3));
        mapChr4(0x1000, c_[1] | ((hi_ & 4) << 2));
    }
    uint8_t p_[3] = {}, c_[2] = {}, hi_ = 0;
};

// ======================================================================
// 73: Konami VRC3
// ======================================================================
class Vrc3 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Vrc3(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        prgRam_.assign(8192, 0); mapPrgRam8(0x6000, 0, true, true);
        reset(true);
    }
    void reset(bool hard) override { if (hard) { bank_ = 0; latch_ = counter_ = 0; ctl_ = 0; pending_ = false; } update(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        int sh = ((a >> 12) - 8) * 4;
        switch (a & 0xF000) {
        case 0x8000: case 0x9000: case 0xA000: case 0xB000:
            latch_ = uint16_t((latch_ & ~(0xF << sh)) | ((v & 0xF) << sh)); break;
        case 0xC000:
            ctl_ = v & 7; pending_ = false;
            if (ctl_ & 2) counter_ = latch_;
            break;
        case 0xD000: pending_ = false; ctl_ = uint8_t((ctl_ & ~2) | ((ctl_ & 1) << 1)); break;
        case 0xF000: bank_ = v & 7; update(); break;
        }
    }
    void cpuCycle() override {
        if (!(ctl_ & 2)) return;
        if (ctl_ & 4) {
            uint8_t lo = uint8_t(counter_ + 1);
            if (lo == 0) { pending_ = true; lo = uint8_t(latch_); }
            counter_ = uint16_t((counter_ & 0xFF00) | lo);
        } else {
            if (++counter_ == 0) { pending_ = true; counter_ = latch_; }
        }
    }
    bool irq() const override { return pending_; }
private:
    void update() { mapPrg16(0x8000, bank_); mapPrg16(0xC000, -1); }
    uint8_t bank_ = 0, ctl_ = 0; uint16_t latch_ = 0, counter_ = 0; bool pending_ = false;
};

// ======================================================================
// 16, 153, 157, 159: Bandai FCG-1/2 and LZ93D50
// ======================================================================
class Bandai : public BankedMapper, public CartExtensions {
public:
    Bandai(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        int m = c.mapper;
        fcg_ = m == 16 && c.submapper == 4;
        lz_ = !(m == 16 && c.submapper == 4);
        anyAddr_ = m == 16 && c.submapper == 0;     // iNES 1.0: both decodes
        prgRam_.clear();
        if (m == 153) { prgRam_.assign(8192, 0); }
        if (m == 159) eeprom_.init(128, true);
        else if (m == 157 || (m == 16 && (c.submapper == 5 || c.submapper == 0))) eeprom_.init(256, false);
        // Datach: the 24C02 is in the base unit; a data pack may add an
        // X24C01 (Battle Rush) on its own clock line (register 0 bit 3)
        // sharing SDA with the 24C02. NES 2.0 declares it as 128 bytes of
        // PRG-NVRAM; iNES 1.0 images get it too (as NintendulatorNRS).
        if (m == 157 && (!c.nes2 || c.prgNvramSize)) ext_.init(128, true);
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) { for (int i = 0; i < 8; i++) chrR_[i] = cart_.mapper == 153 ? uint8_t(i) : 0; prg_ = 0; counter_ = latch_ = 0; enabled_ = pending_ = false; ramEn_ = false; outer_ = 0; }
        barcode_.clear(); barPos_ = 0; barOut_ = 0; barCycles_ = 0;
        update();
    }
    std::vector<uint8_t>* saveRam() override {
        if (!ext_.mem.empty()) return &ext_.mem;       // Datach: the data pack's EEPROM
        if (!eeprom_.mem.empty()) return &eeprom_.mem;
        return BankedMapper::saveRam();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x6000 && a < 0x8000) {
            if (cart_.mapper == 153) { if (ramEn_) v = prgRam_[a & 0x1FFF]; return true; }
            if (cart_.mapper == 157) {
                bool sda = eeprom_.out && (ext_.mem.empty() || ext_.out);
                v = uint8_t((v & ~0x18) | (sda ? 0x10 : 0) | barOut_);
                return true;
            }
            if (!eeprom_.mem.empty()) { v = uint8_t((v & 0xEF) | (eeprom_.out ? 0x10 : 0)); return true; }
            return false;
        }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x6000 && a < 0x8000) {
            if (cart_.mapper == 153 && ramEn_) { prgRam_[a & 0x1FFF] = v; }
            if (fcg_ || anyAddr_) reg(a & 0x0F, v);
            return;
        }
        if (a >= 0x8000 && (lz_ || anyAddr_)) reg(a & 0x0F, v);
    }
    void cpuCycle() override {
        if (enabled_) {
            if (counter_ == 0) pending_ = true;
            counter_--;
        }
        // Datach barcode reader: one bar module per 1000 CPU cycles.
        if (cart_.mapper == 157 && ++barCycles_ >= 1000) {
            barCycles_ = 0;
            if (barPos_ < barcode_.size()) barOut_ = uint8_t((barcode_[barPos_++] ^ 1) << 3);
            else barOut_ = 0;
        }
    }
    bool irq() const override { return pending_; }
    // 153 (Famicom Jump II): PRG A18 comes from bit 0 of the CHR register
    // that PPU A10-A11 select (the board wires the CHR outputs to PRG).
    void ppuAddress(uint16_t addr) override {
        if (cart_.mapper != 153) return;
        ppuAddr_ = addr;
        if ((chrR_[(addr >> 10) & 3] & 1) != outer_) update();
    }

    bool hasBarcodeReader() const override { return cart_.mapper == 157; }
    bool barcodeBusy() const override { return barPos_ < barcode_.size(); }
    bool scanBarcode(const std::string& digits, std::string* err) override {
        if (cart_.mapper != 157) { if (err) *err = "no barcode reader"; return false; }
        std::vector<uint8_t> m;
        if (!eanModules(digits, m, err)) return false;
        barcode_ = std::move(m); barPos_ = 0; barOut_ = 8; barCycles_ = 0;
        return true;
    }

private:
    void reg(int r, uint8_t v) {
        if (r < 8) chrR_[r] = v;
        else if (r == 8) prg_ = v;
        else if (r == 9) mirr_ = kMirrVHAB[v & 3];
        else if (r == 0xA) {
            enabled_ = v & 1; pending_ = false;
            if (lz_ && !fcg_) counter_ = latch_;
        } else if (r == 0xB) {
            if (fcg_) counter_ = uint16_t((counter_ & 0xFF00) | v); else latch_ = uint16_t((latch_ & 0xFF00) | v);
            if (anyAddr_) counter_ = uint16_t((counter_ & 0xFF00) | v);
        } else if (r == 0xC) {
            if (fcg_) counter_ = uint16_t((counter_ & 0x00FF) | (v << 8)); else latch_ = uint16_t((latch_ & 0x00FF) | (v << 8));
            if (anyAddr_) counter_ = uint16_t((counter_ & 0x00FF) | (v << 8));
        } else if (r == 0xD) {
            if (cart_.mapper == 153) ramEn_ = v & 0x20;
            else if (cart_.mapper == 157) {
                // bit 7 set: the 24C02 sees both lines high (deselected)
                if (v & 0x80) eeprom_.set(true, true); else eeprom_.set(v & 0x20, v & 0x40);
                extSda_ = v & 0x40;
                if (!ext_.mem.empty()) ext_.set(extScl_, extSda_);
            } else if (!eeprom_.mem.empty()) {
                eeprom_.set(v & 0x20, v & 0x40);
            }
        }
        if (cart_.mapper == 157 && r == 0) {
            extScl_ = v & 0x08;
            if (!ext_.mem.empty()) ext_.set(extScl_, extSda_);
        }
        update();
    }
    void update() {
        if (cart_.mapper == 153) {
            outer_ = chrR_[(ppuAddr_ >> 10) & 3] & 1;
            int outer = outer_ << 4;
            mapPrg16(0x8000, outer | (prg_ & 0x0F));
            mapPrg16(0xC000, outer | 0x0F);
            mapChr8(0);
            return;
        }
        mapPrg16(0x8000, prg_ & 0x0F);
        mapPrg16(0xC000, -1);
        if (cart_.chrRam) mapChr8(0);
        else for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), chrR_[i]);
    }
    bool fcg_ = false, lz_ = true, anyAddr_ = false, ramEn_ = false;
    uint8_t chrR_[8] = {}, prg_ = 0, outer_ = 0;
    uint16_t ppuAddr_ = 0;     // last PPU address (153)
    uint16_t counter_ = 0, latch_ = 0;
    bool enabled_ = false, pending_ = false;
    I2cEeprom eeprom_, ext_;
    bool extScl_ = true, extSda_ = true;
    std::vector<uint8_t> barcode_;
    size_t barPos_ = 0;
    uint8_t barOut_ = 0;
    int barCycles_ = 0;
};

// ======================================================================
// 18: Jaleco SS88006
// ======================================================================
class Ss88006 : public BankedMapper {
public:
    Ss88006(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.assign(8192, 0); reset(true); }
    void reset(bool hard) override {
        if (hard) { for (auto& p : prg_) p = 0; for (auto& r : chrR_) r = 0; reload_ = counter_ = 0; ctl_ = 0; pending_ = false; ram_ = 0; }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        int r = a & 3;
        uint8_t n = v & 0x0F;
        switch (a & 0xF003) {
        case 0x8000: case 0x8001: case 0x8002: case 0x8003: case 0x9000: case 0x9001: {
            int i = ((a & 0x1000) ? 2 : 0) + (r >> 1);
            if (r & 1) prg_[i] = uint8_t((prg_[i] & 0x0F) | ((v & 3) << 4)); else prg_[i] = uint8_t((prg_[i] & 0x30) | n);
            break;
        }
        case 0x9002: ram_ = v & 3; break;
        case 0xE000: case 0xE001: case 0xE002: case 0xE003:
            reload_ = uint16_t((reload_ & ~(0xF << (r * 4))) | (n << (r * 4))); return;
        case 0xF000: counter_ = reload_; pending_ = false; return;
        case 0xF001: ctl_ = v & 0x0F; pending_ = false; return;
        case 0xF002: mirr_ = kMirrVHAB[(v & 3) ^ 1]; break;
        default:
            if (a >= 0xA000 && a < 0xE000) {
                int i = ((a >> 12) - 0xA) * 2 + (r >> 1);
                if (r & 1) chrR_[i] = uint8_t((chrR_[i] & 0x0F) | (n << 4)); else chrR_[i] = uint8_t((chrR_[i] & 0xF0) | n);
            }
            break;
        }
        update();
    }
    void cpuCycle() override {
        if (!(ctl_ & 1)) return;
        uint16_t mask = (ctl_ & 8) ? 0x000F : (ctl_ & 4) ? 0x00FF : (ctl_ & 2) ? 0x0FFF : 0xFFFF;
        uint16_t low = counter_ & mask;
        if (low == 0) pending_ = true;
        counter_ = uint16_t((counter_ & ~mask) | ((low - 1) & mask));
    }
    bool irq() const override { return pending_; }
private:
    void update() {
        mapPrg8(0x8000, prg_[0]); mapPrg8(0xA000, prg_[1]); mapPrg8(0xC000, prg_[2]); mapPrg8(0xE000, -1);
        for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), chrR_[i]);
        mapPrgRam8(0x6000, 0, ram_ & 1, (ram_ & 3) == 3);
    }
    uint8_t prg_[3] = {}, chrR_[8] = {}, ctl_ = 0, ram_ = 0;
    uint16_t reload_ = 0, counter_ = 0;
    bool pending_ = false;
};

// ======================================================================
// 210: Namco 175 (sub 1) / 340 (sub 2)
// ======================================================================
class Namco175 : public BankedMapper {
public:
    Namco175(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        mirrCtl_ = c.submapper == 2;
        if (c.submapper != 2 && c.prgRamSize) prgRam_.assign(8192, 0); else prgRam_.clear();
        reset(true);
    }
    void reset(bool hard) override { if (hard) { for (auto& r : chrR_) r = 0; prg_[0] = 0; prg_[1] = 1; prg_[2] = 2; ramEn_ = false; } update(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { if (ramEn_) BankedMapper::cpuWrite(a, v); return; }
        if (a < 0xC000) chrR_[(a - 0x8000) >> 11] = v;
        else if (a < 0xC800) ramEn_ = v & 1;
        else if (a >= 0xE000 && a < 0xE800) {
            prg_[0] = v & 0x3F;
            if (cart_.submapper == 0 && (v & 0xC0)) mirrCtl_ = true;
            if (mirrCtl_) {
                static const Mirroring m[4] = {Mirroring::SingleA, Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleB};
                mirr_ = m[v >> 6];
            }
        } else if (a >= 0xE800 && a < 0xF000) prg_[1] = v & 0x3F;
        else if (a >= 0xF000 && a < 0xF800) prg_[2] = v & 0x3F;
        update();
    }
private:
    void update() {
        mapPrg8(0x8000, prg_[0]); mapPrg8(0xA000, prg_[1]); mapPrg8(0xC000, prg_[2]); mapPrg8(0xE000, -1);
        for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), chrR_[i]);
        if (!prgRam_.empty()) mapPrgRam8(0x6000, 0, ramEn_, ramEn_);
    }
    bool mirrCtl_ = false, ramEn_ = false;
    uint8_t chrR_[8] = {}, prg_[3] = {};
};

// ======================================================================
// 33: Taito TC0190   48: Taito TC0690 (adds an MMC3-like IRQ)
// ======================================================================
class Taito33 : public BankedMapper {
public:
    Taito33(Nes& n, common::Cart& c, bool tc0690) : BankedMapper(n, c), irqChip_(tc0690) { prgRam_.clear(); reset(true); }
    void reset(bool hard) override {
        if (hard) { prg_[0] = 0; prg_[1] = 1; for (auto& r : chrR_) r = 0; latch_ = counter_ = 0; reload_ = enabled_ = pending_ = false; delay_ = 0; }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) return;
        switch (a & 0xE003) {
        case 0x8000:
            prg_[0] = v & 0x3F;
            if (!irqChip_) mirr_ = (v & 0x40) ? Mirroring::Horizontal : Mirroring::Vertical;
            break;
        case 0x8001: prg_[1] = v & 0x3F; break;
        case 0x8002: chrR_[0] = v; break;
        case 0x8003: chrR_[1] = v; break;
        case 0xA000: case 0xA001: case 0xA002: case 0xA003: chrR_[2 + (a & 3)] = v; break;
        case 0xC000: if (irqChip_) latch_ = uint8_t(v ^ 0xFF); return;
        case 0xC001: if (irqChip_) { counter_ = 0; reload_ = true; } return;
        case 0xC002: if (irqChip_) enabled_ = true; return;
        case 0xC003: if (irqChip_) { enabled_ = false; pending_ = false; } return;
        case 0xE000: if (irqChip_) mirr_ = (v & 0x40) ? Mirroring::Horizontal : Mirroring::Vertical; break;
        default: return;
        }
        update();
    }
    void cpuCycle() override {
        if (!a12_ && m2Low_ < 255) m2Low_++;
        if (delay_ && --delay_ == 0) pending_ = true;
    }
    void ppuAddress(uint16_t addr) override {
        if (!irqChip_) return;
        bool a12 = addr & 0x1000;
        if (a12 && !a12_ && m2Low_ >= 3) {
            if (counter_ == 0 || reload_) { counter_ = latch_; reload_ = false; } else counter_--;
            if (counter_ == 0 && enabled_) delay_ = 6;
        }
        if (!a12 && a12_) m2Low_ = 0;
        a12_ = a12;
    }
    bool irq() const override { return pending_; }
private:
    void update() {
        mapPrg8(0x8000, prg_[0]); mapPrg8(0xA000, prg_[1]); mapPrg8(0xC000, -2); mapPrg8(0xE000, -1);
        mapChr2(0x0000, chrR_[0]); mapChr2(0x0800, chrR_[1]);
        for (int i = 0; i < 4; i++) mapChr1(uint16_t(0x1000 + i * 0x400), chrR_[2 + i]);
    }
    bool irqChip_;
    uint8_t prg_[2] = {}, chrR_[6] = {}, latch_ = 0, counter_ = 0, m2Low_ = 0;
    bool reload_ = false, enabled_ = false, pending_ = false, a12_ = false;
    int delay_ = 0;
};

// ======================================================================
// 80: Taito X1-005   207: X1-005 with CHR-controlled nametables
// ======================================================================
class TaitoX1005 : public BankedMapper {
public:
    TaitoX1005(Nes& n, common::Cart& c, bool ntCtl) : BankedMapper(n, c), ntCtl_(ntCtl) { prgRam_.clear(); ram_.assign(128, 0); reset(true); }
    void reset(bool hard) override { if (hard) { for (auto& r : chrR_) r = 0; prg_[0] = 0; prg_[1] = 1; prg_[2] = 2; ramEn_ = 0; } update(); }
    std::vector<uint8_t>* saveRam() override { return cart_.battery ? &ram_ : nullptr; }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x7F00 && a < 0x8000) { if (ramEn_ == 0xA3) v = ram_[a & 0x7F]; return ramEn_ == 0xA3; }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x7F00 && a < 0x8000) { if (ramEn_ == 0xA3) ram_[a & 0x7F] = v; return; }
        if (a < 0x7EF0 || a > 0x7EFF) return;
        switch (a) {
        case 0x7EF0: chrR_[0] = v; break;
        case 0x7EF1: chrR_[1] = v; break;
        case 0x7EF2: case 0x7EF3: case 0x7EF4: case 0x7EF5: chrR_[2 + (a - 0x7EF2)] = v; break;
        case 0x7EF6: case 0x7EF7: if (!ntCtl_) mirr_ = (v & 1) ? Mirroring::Vertical : Mirroring::Horizontal; break;
        case 0x7EF8: case 0x7EF9: ramEn_ = v; break;
        case 0x7EFA: case 0x7EFB: prg_[0] = v; break;
        case 0x7EFC: case 0x7EFD: prg_[1] = v; break;
        case 0x7EFE: case 0x7EFF: prg_[2] = v; break;
        }
        update();
    }
    uint8_t ppuRead(uint16_t addr) override {
        if (addr >= 0x2000 && ntCtl_) return nt(addr);
        return BankedMapper::ppuRead(addr);
    }
    void ppuWrite(uint16_t addr, uint8_t v) override {
        if (addr >= 0x2000 && ntCtl_) { nt(addr) = v; return; }
        BankedMapper::ppuWrite(addr, v);
    }
private:
    uint8_t& nt(uint16_t addr) { return nes_.ciram()[((chrR_[(addr >> 11) & 1] >> 7) << 10) | (addr & 0x3FF)]; }
    void update() {
        mapPrg8(0x8000, prg_[0]); mapPrg8(0xA000, prg_[1]); mapPrg8(0xC000, prg_[2]); mapPrg8(0xE000, -1);
        mapChr2(0x0000, (chrR_[0] & 0x7F) >> 1); mapChr2(0x0800, (chrR_[1] & 0x7F) >> 1);
        for (int i = 0; i < 4; i++) mapChr1(uint16_t(0x1000 + i * 0x400), chrR_[2 + i]);
    }
    bool ntCtl_;
    std::vector<uint8_t> ram_;
    uint8_t chrR_[6] = {}, prg_[3] = {}, ramEn_ = 0;
};

// ======================================================================
// 82: Taito X1-017
// ======================================================================
class TaitoX1017 : public BankedMapper {
public:
    TaitoX1017(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.assign(8192, 0); reset(true); }
    void reset(bool hard) override { if (hard) { for (auto& r : chrR_) r = 0; prg_[0] = 0; prg_[1] = 1; prg_[2] = 2; ctl_ = 0; } update(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x6000 && a < 0x7400) { BankedMapper::cpuWrite(a, v); return; }
        if (a < 0x7EF0 || a > 0x7EFF) return;
        if (a <= 0x7EF5) chrR_[a - 0x7EF0] = v;
        else if (a == 0x7EF6) { ctl_ = v; mirr_ = (v & 1) ? Mirroring::Vertical : Mirroring::Horizontal; }
        else if (a >= 0x7EFA && a <= 0x7EFC) prg_[a - 0x7EFA] = uint8_t(v >> 2);
        update();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x7400 && a < 0x8000) return false;
        return BankedMapper::cpuRead(a, v);
    }
private:
    void update() {
        mapPrg8(0x8000, prg_[0]); mapPrg8(0xA000, prg_[1]); mapPrg8(0xC000, prg_[2]); mapPrg8(0xE000, -1);
        uint16_t inv = (ctl_ & 2) ? 0x1000 : 0;
        mapChr2(0x0000 ^ inv, chrR_[0] >> 1); mapChr2(0x0800 ^ inv, chrR_[1] >> 1);
        for (int i = 0; i < 4; i++) mapChr1(uint16_t((0x1000 + i * 0x400) ^ inv), chrR_[2 + i]);
        mapPrgRam8(0x6000, 0, true, true);
    }
    uint8_t chrR_[6] = {}, prg_[3] = {}, ctl_ = 0;
};

// ======================================================================
// 32: Irem G-101
// ======================================================================
class IremG101 : public BankedMapper {
public:
    IremG101(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        if (c.submapper == 1) mirr_ = Mirroring::SingleA;
        reset(true);
    }
    void reset(bool hard) override { if (hard) { prg_[0] = 0; prg_[1] = 1; mode_ = 0; for (auto& r : chrR_) r = 0; } update(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        switch (a & 0xF000) {
        case 0x8000: prg_[0] = v & 0x1F; break;
        case 0x9000:
            if (cart_.submapper == 1) return;
            mode_ = v & 2; mirr_ = (v & 1) ? Mirroring::Horizontal : Mirroring::Vertical; break;
        case 0xA000: prg_[1] = v & 0x1F; break;
        case 0xB000: chrR_[a & 7] = v; break;
        default: return;
        }
        update();
    }
private:
    void update() {
        if (mode_) { mapPrg8(0x8000, -2); mapPrg8(0xC000, prg_[0]); } else { mapPrg8(0x8000, prg_[0]); mapPrg8(0xC000, -2); }
        mapPrg8(0xA000, prg_[1]); mapPrg8(0xE000, -1);
        for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), chrR_[i]);
    }
    uint8_t prg_[2] = {}, mode_ = 0, chrR_[8] = {};
};

// ======================================================================
// 65: Irem H3001
// ======================================================================
class IremH3001 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    IremH3001(Nes& n, common::Cart& c) : BankedMapper(n, c) { reset(true); }
    void reset(bool hard) override {
        if (hard) { prg_[0] = 0; prg_[1] = 1; prg_[2] = 0xFE; for (auto& r : chrR_) r = 0; latch_ = counter_ = 0; enabled_ = pending_ = false; }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        switch (a) {
        case 0x8000: prg_[0] = v; break;
        case 0x9001: mirr_ = (v & 0x80) ? Mirroring::Horizontal : Mirroring::Vertical; break;
        case 0x9003: enabled_ = v & 0x80; pending_ = false; return;
        case 0x9004: counter_ = latch_; pending_ = false; return;
        case 0x9005: latch_ = uint16_t((latch_ & 0x00FF) | (v << 8)); return;
        case 0x9006: latch_ = uint16_t((latch_ & 0xFF00) | v); return;
        case 0xA000: prg_[1] = v; break;
        case 0xC000: prg_[2] = v; break;
        default:
            if (a >= 0xB000 && a <= 0xB007) chrR_[a & 7] = v; else return;
        }
        update();
    }
    void cpuCycle() override {
        if (enabled_ && counter_) { if (--counter_ == 0) { pending_ = true; } }
    }
    bool irq() const override { return pending_; }
private:
    void update() {
        mapPrg8(0x8000, prg_[0]); mapPrg8(0xA000, prg_[1]); mapPrg8(0xC000, prg_[2]); mapPrg8(0xE000, -1);
        for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), chrR_[i]);
    }
    uint8_t prg_[3] = {}, chrR_[8] = {};
    uint16_t latch_ = 0, counter_ = 0;
    bool enabled_ = false, pending_ = false;
};

// ======================================================================
// 67: Sunsoft-3
// ======================================================================
class Sunsoft3 : public BankedMapper {
public:
    bool ppuFree() const override { return true; }
    Sunsoft3(Nes& n, common::Cart& c) : BankedMapper(n, c) { reset(true); }
    void reset(bool hard) override {
        if (hard) { prg_ = 0; for (auto& r : chrR_) r = 0; counter_ = 0; toggle_ = false; enabled_ = pending_ = false; }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        switch (a & 0xF800) {
        case 0x8000: pending_ = false; return;
        case 0x8800: chrR_[0] = v; break;
        case 0x9800: chrR_[1] = v; break;
        case 0xA800: chrR_[2] = v; break;
        case 0xB800: chrR_[3] = v; break;
        case 0xC800:
            if (!toggle_) counter_ = uint16_t((counter_ & 0x00FF) | (v << 8)); else counter_ = uint16_t((counter_ & 0xFF00) | v);
            toggle_ = !toggle_; return;
        case 0xD800: enabled_ = v & 0x10; toggle_ = false; return;
        case 0xE800: mirr_ = kMirrVHAB[v & 3]; return;
        case 0xF800: prg_ = v; break;
        default: return;
        }
        update();
    }
    void cpuCycle() override {
        if (!enabled_) return;
        if (counter_-- == 0) { pending_ = true; enabled_ = false; counter_ = 0xFFFF; }
    }
    bool irq() const override { return pending_; }
private:
    void update() {
        mapPrg16(0x8000, prg_); mapPrg16(0xC000, -1);
        for (int i = 0; i < 4; i++) mapChr2(uint16_t(i * 0x800), chrR_[i]);
    }
    uint8_t prg_ = 0, chrR_[4] = {};
    uint16_t counter_ = 0;
    bool toggle_ = false, enabled_ = false, pending_ = false;
};

// ======================================================================
// Simple latch boards. One class with a per-mapper write handler.
// ======================================================================
class Latch : public BankedMapper {
public:
    Latch(Nes& n, common::Cart& c) : BankedMapper(n, c), m_(c.mapper) {
        if (m_ == 30 || m_ == 111) setupChrRam();
        if (m_ != 30 && !(m_ == 0)) prgRam_.clear();
        if (m_ == 77) { extra_.assign(8192, 0); }
        if (m_ == 240 || m_ == 29 || m_ == 246) { prgRam_.assign(8192, 0); mapPrgRam8(0x6000, 0, true, true); }
        // Boards whose header declares PRG-RAM (NES 2.0) or a battery get 8 KiB at $6000 unless the
        // mapper decodes registers there.
        static const int kRegs6000[] = {38, 41, 46, 86, 87, 111, 140, 184, 188};
        bool regs6000 = std::find(std::begin(kRegs6000), std::end(kRegs6000), m_) != std::end(kRegs6000);
        bool nes20 = (c.header[7] & 0x0C) == 0x08;
        if (prgRam_.empty() && !regs6000 && (c.battery || (nes20 && c.prgRamSize))) { prgRam_.assign(8192, 0); mapPrgRam8(0x6000, 0, true, true); ram6000_ = true; }
        if (m_ == 29 && cart_.chrRam && cart_.chr.size() < 32768) cart_.chr.resize(32768, 0);
        if (m_ == 78) hv78_ = c.submapper == 3 || (c.submapper == 0 && c.mirroring == Mirroring::FourScreen);
        reset(true);
    }
    void reset(bool hard) override {
        if (!hard) return;
        mapPrg32(0); mapChr8(0);
        latchA_ = latchB_ = 0;
        switch (m_) {
        case 2: break;
        case 30: case 70: case 152: case 78: case 89: case 93: case 94: case 72: case 188:
            mapPrg16(0x8000, 0); mapPrg16(0xC000, -1); break;
        case 92: mapPrg16(0x8000, 0); mapPrg16(0xC000, 0); break;
        case 29: mapPrg16(0x8000, 0); mapPrg16(0xC000, -1); break;
        case 246: for (int i = 0; i < 4; i++) b246_[i] = uint8_t(i == 3 ? 0xFF : i); update246(); break;
        case 97: mapPrg16(0x8000, -1); mapPrg16(0xC000, 0); break;
        case 180: mapPrg16(0x8000, 0); mapPrg16(0xC000, 0); break;
        case 232: write232(0x8000, 0); break;
        case 228: write228(0x8000, 0); break;
        case 225: case 255: write225(0x8000, 0); break;
        case 15: write15(0x8000, 0); break;
        case 96: latchA_ = 0; update96(); break;
        case 185: chrOn_ = true; break;
        case 77: write77(0); break;
        }
        if (m_ == 30) write30(0);
        if (m_ == 111) write111(0);
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (m_ == 188 && a >= 0x6000 && a < 0x8000) { v = 3; return true; }
        if (m_ == 234 && a >= 0xFF80) {
            BankedMapper::cpuRead(a, v);
            write234(a, v);
            return true;
        }
        if ((m_ == 225 || m_ == 255 || m_ == 228) && a >= 0x5800 && a < 0x6000 && m_ != 228) { v = uint8_t((v & 0xF0) | (nib_[a & 3] & 0x0F)); return true; }
        if (m_ == 228 && a >= 0x4020 && a < 0x6000) { v = uint8_t((v & 0xF0) | (nib_[a & 3] & 0x0F)); return true; }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (ram6000_ && a >= 0x6000 && a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        switch (m_) {
        case 30:
            if (a < 0x8000) return;
            if (conflicts30() ) v = busConflict(a, v);
            if (regAt30(a)) write30(v);
            return;
        case 70: case 152:
            if (a < 0x8000) return;
            v = busConflict(a, v);
            mapPrg16(0x8000, (v >> 4) & (m_ == 152 ? 7 : 0x0F)); mapChr8(v & 0x0F);
            if (m_ == 152) mirr_ = (v & 0x80) ? Mirroring::SingleB : Mirroring::SingleA;
            return;
        case 72: case 92:
            if (a < 0x8000) return;
            v = busConflict(a, v);
            if (v & 0x80) { if (m_ == 72) mapPrg16(0x8000, v & 0x0F); else mapPrg16(0xC000, v & 0x0F); }
            if (v & 0x40) mapChr8(v & 0x0F);
            return;
        case 78:
            if (a < 0x8000) return;
            v = busConflict(a, v);
            mapPrg16(0x8000, v & 7); mapChr8(v >> 4);
            if (hv78_) mirr_ = (v & 8) ? Mirroring::Vertical : Mirroring::Horizontal;
            else mirr_ = (v & 8) ? Mirroring::SingleB : Mirroring::SingleA;
            return;
        case 89:
            if (a < 0x8000) return;
            v = busConflict(a, v);
            mapPrg16(0x8000, (v >> 4) & 7); mapChr8((v & 7) | ((v >> 4) & 8));
            mirr_ = (v & 8) ? Mirroring::SingleB : Mirroring::SingleA;
            return;
        case 93:
            if (a < 0x8000) return;
            v = busConflict(a, v);
            mapPrg16(0x8000, (v >> 4) & 7);
            return;
        case 94:
            if (a < 0x8000) return;
            v = busConflict(a, v);
            mapPrg16(0x8000, (v >> 2) & 7);
            return;
        case 97:
            if (a < 0x8000 || a >= 0xC000) return;
            mapPrg16(0xC000, v & 0x0F);
            mirr_ = (v & 0x80) ? Mirroring::Vertical : Mirroring::Horizontal;
            return;
        case 180:
            if (a < 0x8000) return;
            v = busConflict(a, v);
            mapPrg16(0xC000, v & 7);
            return;
        case 185:
            if (a < 0x8000) return;
            v = busConflict(a, v);
            if (cart_.submapper) chrOn_ = (v & 3) == (cart_.submapper & 3);
            else chrOn_ = (v & 0x0F) != 0 && v != 0x13;
            return;
        case 188:
            if (a < 0x8000) return;
            if (v) mapPrg16(0x8000, (v & 0x10) ? (v & 7) : ((v | 8) & 0x0F));
            else mapPrg16(0x8000, cart_.prg.size() >= 0x20000 ? 7 : 0);
            return;
        case 86:
            if (a >= 0x6000 && a < 0x7000) { mapPrg32((v >> 4) & 3); mapChr8((v & 3) | ((v >> 4) & 4)); }
            return;
        case 87:
            if (a >= 0x6000 && a < 0x8000) mapChr8(((v & 1) << 1) | ((v >> 1) & 1));
            return;
        case 140:
            if (a >= 0x6000 && a < 0x8000) { mapPrg32((v >> 4) & 3); mapChr8(v & 0x0F); }
            return;
        case 184:
            if (a >= 0x6000 && a < 0x8000) { mapChr4(0x0000, v & 7); mapChr4(0x1000, (v >> 4) & 7); }
            return;
        case 79: case 146:
            if (a >= 0x4020 && a < 0x6000 && (a & 0x4100) == 0x4100) { mapPrg32((v >> 3) & 1); mapChr8(v & 7); }
            return;
        case 113:
            if (a >= 0x4020 && a < 0x6000 && (a & 0x4100) == 0x4100) {
                mapPrg32((v >> 3) & 7); mapChr8((v & 7) | ((v >> 3) & 8));
                mirr_ = (v & 0x80) ? Mirroring::Vertical : Mirroring::Horizontal;
            }
            return;
        case 133:
            if (a >= 0x4020 && a < 0x6000 && (a & 0x4100) == 0x4100) { mapPrg32((v >> 2) & 1); mapChr8(v & 3); }
            return;
        case 149:   // Sachen SA-0036: CHR A13 = D7
            if (a < 0x8000) return;
            v = busConflict(a, v);
            mapChr8((v >> 7) & 1);
            return;
        case 148:
            if (a < 0x8000) return;
            v = busConflict(a, v);
            mapPrg32((v >> 3) & 1); mapChr8(v & 7);
            return;
        case 111:
            if ((a >= 0x5000 && a < 0x6000) || (a >= 0x7000 && a < 0x8000)) write111(v);
            return;
        case 38:
            if (a >= 0x7000 && a < 0x8000) { mapPrg32(v & 3); mapChr8((v >> 2) & 3); }
            return;
        case 144:
            if (a < 0x8001) return;
            v = uint8_t(v & (romAt(a) | 1));
            mapPrg32(v & 3); mapChr8(v >> 4);
            return;
        case 240:
            if (a >= 0x4020 && a < 0x6000) { mapPrg32(v >> 4); mapChr8(v & 0x0F); return; }
            BankedMapper::cpuWrite(a, v);
            return;
        case 241:
            if (a >= 0x8000) mapPrg32(v);
            return;
        case 46:
            if (a >= 0x6000 && a < 0x8000) latchA_ = v;
            else if (a >= 0x8000) latchB_ = v;
            else return;
            mapPrg32(((latchA_ & 0x0F) << 1) | (latchB_ & 1));
            mapChr8(((latchA_ >> 4) << 3) | ((latchB_ >> 4) & 7));
            return;
        case 41:
            if (a >= 0x6000 && a < 0x6800) {
                latchA_ = uint8_t(a & 0x3F);
                mapPrg32(latchA_ & 7);
                mirr_ = (latchA_ & 0x20) ? Mirroring::Horizontal : Mirroring::Vertical;
            } else if (a >= 0x8000 && (latchA_ & 4)) latchB_ = busConflict(a, v) & 3;
            else return;
            mapChr8(((latchA_ >> 1) & 0x0C) | latchB_);
            return;
        case 29:
            if (a >= 0x8000) { mapPrg16(0x8000, (v >> 2) & 7); mapChr8(v & 3); return; }
            BankedMapper::cpuWrite(a, v);
            return;
        case 145:
            if (a >= 0x4100 && a < 0x6000 && (a & 0x4100) == 0x4100) mapChr8(v >> 7);
            return;
        case 244:
            if (a >= 0x8065 && a <= 0x80A4) mapPrg32((a - 0x8065) & 3);
            else if (a >= 0x80A5 && a <= 0x80E4) mapChr8((a - 0x80A5) & 7);
            return;
        case 246:
            if (a >= 0x6000 && a < 0x6008) { b246_[a & 7] = v; update246(); return; }
            if (a >= 0x6800 && a < 0x7000) BankedMapper::cpuWrite(a, v);
            return;
        case 177:
            if (a < 0x8000) return;
            mapPrg32(v & 0x1F); mirr_ = (v & 0x20) ? Mirroring::Horizontal : Mirroring::Vertical;
            return;
        case 232:
            if (a >= 0x8000) write232(a, v);
            return;
        case 228:
            if (a >= 0x4020 && a < 0x6000) { nib_[a & 3] = v & 0x0F; return; }
            if (a >= 0x8000) write228(a, v);
            return;
        case 225: case 255:
            if (a >= 0x5800 && a < 0x6000) { nib_[a & 3] = v & 0x0F; return; }
            if (a >= 0x8000) write225(a, v);
            return;
        case 15:
            if (a >= 0x8000) write15(a, v);
            return;
        case 234:
            if (a >= 0xFF80) write234(a, busConflict(a, v));
            return;
        case 96:
            if (a < 0x8000) return;
            v = busConflict(a, v);
            mapPrg32(v & 3); latchB_ = v & 4; update96();
            return;
        case 77:
            if (a >= 0x8000) write77(busConflict(a, v));
            return;
        }
    }
    void ppuAddress(uint16_t addr) override {
        if (m_ == 96 && (addr & 0x3000) == 0x2000 && (addr & 0x3FF) < 0x3C0) {
            uint8_t l = (addr >> 8) & 3;
            if (l != latchA_) { latchA_ = l; update96(); }
        }
    }
    uint8_t ppuRead(uint16_t addr) override {
        if (m_ == 185 && addr < 0x2000 && !chrOn_) return 0xFF;
        if (addr >= 0x2000) {
            if (m_ == 111) return cart_.chr[0x4000 + ntBank_ * 0x2000 + (addr & 0xFFF)];
            if (m_ == 30 && fourScreen30_) return cart_.chr[0x6000 + (addr & 0xFFF)];
            if (m_ == 77) { uint16_t a = addr & 0xFFF; return a < 0x800 ? nes_.ciram()[a] : extra_[a - 0x800]; }
        } else if (m_ == 77 && addr >= 0x800) return extra_[addr];
        return BankedMapper::ppuRead(addr);
    }
    void ppuWrite(uint16_t addr, uint8_t v) override {
        if (addr >= 0x2000) {
            if (m_ == 111) { cart_.chr[0x4000 + ntBank_ * 0x2000 + (addr & 0xFFF)] = v; return; }
            if (m_ == 30 && fourScreen30_) { cart_.chr[0x6000 + (addr & 0xFFF)] = v; return; }
            if (m_ == 77) { uint16_t a = addr & 0xFFF; if (a < 0x800) nes_.ciram()[a] = v; else extra_[a - 0x800] = v; return; }
        } else if (m_ == 77) { if (addr >= 0x800) extra_[addr] = v; return; }
        else if (m_ == 15 && chrProtect_) return;
        BankedMapper::ppuWrite(addr, v);
    }

private:
    void setupChrRam() {
        size_t need = m_ == 30 ? 32768 : 32768;
        if (cart_.chrRam && cart_.chr.size() < need) cart_.chr.resize(need, 0);
        chrWritable_ = cart_.chrRam;
        if (m_ == 30) {
            const uint8_t h6 = cart_.header[6];
            fourScreen30_ = (h6 & 0x09) == 0x09;
            oneScreen30_ = (h6 & 0x09) == 0x08;
            if (!oneScreen30_ && !fourScreen30_) mirr_ = (h6 & 1) ? Mirroring::Vertical : Mirroring::Horizontal;
        }
    }
    bool conflicts30() const {
        int s = cart_.submapper;
        if (s == 0) return !cart_.battery;
        return s == 2;
    }
    bool regAt30(uint16_t a) const {
        int s = cart_.submapper;
        if ((s == 0 && !cart_.battery) || s == 2) return true;
        return a >= 0xC000;
    }
    void write30(uint8_t v) {
        // Boards with more than 512 KiB of PRG and a single 8 KiB CHR-RAM bank
        // (Polygondwanaland 2nd Ed., 2 MiB) use the CHR bank bits as PRG A19/A20.
        bool bigPrg = cart_.prg.size() > 512 * 1024 && cart_.chrRam && cart_.nes2 && cart_.chrRamSize + cart_.chrNvramSize <= 8192;
        mapPrg16(0x8000, v & (bigPrg ? 0x7F : 0x1F)); mapPrg16(0xC000, -1);
        if (cart_.chrRam && !bigPrg) mapChr8((v >> 5) & 3);
        if (cart_.submapper == 3) mirr_ = (v & 0x80) ? Mirroring::Vertical : Mirroring::Horizontal;
        else if (oneScreen30_) mirr_ = (v & 0x80) ? Mirroring::SingleB : Mirroring::SingleA;
    }
    void write111(uint8_t v) {
        mapPrg32(v & 0x0F);
        mapChr8((v >> 4) & 1);
        ntBank_ = (v >> 5) & 1;
    }
    void write232(uint16_t a, uint8_t v) {
        if (a < 0xC000) {
            outer_ = (v >> 3) & 3;
            if (cart_.submapper == 1) outer_ = uint8_t(((outer_ & 1) << 1) | (outer_ >> 1));
        } else inner_ = v & 3;
        mapPrg16(0x8000, outer_ * 4 + inner_);
        mapPrg16(0xC000, outer_ * 4 + 3);
    }
    void write228(uint16_t a, uint8_t v) {
        int chip = (a >> 11) & 3;
        if (chip == 3) chip = 2;
        int page = ((a >> 6) & 0x1F) | (chip << 5);
        if (a & 0x20) { mapPrg16(0x8000, page); mapPrg16(0xC000, page); }
        else { mapPrg16(0x8000, page & ~1); mapPrg16(0xC000, (page & ~1) + 1); }
        mapChr8(((a & 0x0F) << 2) | (v & 3));
        mirr_ = (a & 0x2000) ? Mirroring::Horizontal : Mirroring::Vertical;
    }
    void write225(uint16_t a, uint8_t) {
        int hi = (a >> 8) & 0x40;
        int page = ((a >> 6) & 0x3F) | hi;
        if (a & 0x1000) { mapPrg16(0x8000, page); mapPrg16(0xC000, page); }
        else { mapPrg16(0x8000, page & ~1); mapPrg16(0xC000, page | 1); }
        mapChr8((a & 0x3F) | hi);
        mirr_ = (a & 0x2000) ? Mirroring::Horizontal : Mirroring::Vertical;
    }
    void write15(uint16_t a, uint8_t v) {
        int bank = v & 0x3F, p = v >> 7;
        mirr_ = (v & 0x40) ? Mirroring::Horizontal : Mirroring::Vertical;
        switch (a & 3) {
        case 0: mapPrg16(0x8000, bank & ~1); mapPrg16(0xC000, bank | 1); chrProtect_ = true; break;
        case 1: mapPrg16(0x8000, bank); mapPrg16(0xC000, bank | 7); chrProtect_ = false; break;
        case 2: for (int i = 0; i < 4; i++) mapPrg8(uint16_t(0x8000 + i * 0x2000), bank * 2 + p); chrProtect_ = false; break;
        case 3: mapPrg16(0x8000, bank); mapPrg16(0xC000, bank); chrProtect_ = true; break;
        }
        if (cart_.chrRam) chrProtect_ = false;   // most images do not rely on the protection
    }
    void write234(uint16_t a, uint8_t v) {
        if (a >= 0xFF80 && a <= 0xFF9F) { if (!(latchA_ & 0x3F)) latchA_ = v; }
        else if (a >= 0xFFE8 && a <= 0xFFF7) latchB_ = v;
        else return;
        mirr_ = (latchA_ & 0x80) ? Mirroring::Horizontal : Mirroring::Vertical;
        if (latchA_ & 0x40) { mapPrg32((latchA_ & 0x0E) | (latchB_ & 1)); mapChr8(((latchA_ << 2) & 0x38) | ((latchB_ >> 4) & 7)); }
        else { mapPrg32(latchA_ & 0x0F); mapChr8(((latchA_ << 2) & 0x3C) | ((latchB_ >> 4) & 3)); }
    }
    void update96() {
        mapChr4(0x0000, latchB_ | latchA_);
        mapChr4(0x1000, latchB_ | 3);
    }
    void update246() {
        for (int i = 0; i < 4; i++) mapPrg8(uint16_t(0x8000 + i * 0x2000), b246_[i]);
        for (int i = 0; i < 4; i++) mapChr2(uint16_t(i * 0x800), b246_[4 + i]);
    }
    void write77(uint8_t v) { mapPrg32(v & 0x0F); mapChr2(0x0000, v >> 4); }

    bool ram6000_ = false;
    int m_;
    bool hv78_ = false, chrOn_ = true, chrProtect_ = false;
    bool fourScreen30_ = false, oneScreen30_ = false;
    int ntBank_ = 0;
    uint8_t outer_ = 0, inner_ = 0, latchA_ = 0, latchB_ = 0, nib_[4] = {}, b246_[8] = {};
    std::vector<uint8_t> extra_;
};

// ======================================================================
// 28: Action 53
// ======================================================================
class Action53 : public BankedMapper {
public:
    Action53(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        if (cart_.chrRam && cart_.chr.size() < 32768) cart_.chr.resize(32768, 0);
        prgRam_.clear();
        reset(true);
    }
    void reset(bool hard) override { if (hard) { sel_ = 0; chr_ = 0; inner_ = 0; mode_ = 0; outer_ = 0xFF; } update(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x5000 && a < 0x6000) { sel_ = v & 0x81; return; }
        if (a < 0x8000) return;
        switch (sel_) {
        case 0x00: chr_ = v & 3; if (!(mode_ & 2)) mode_ = uint8_t((mode_ & ~1) | ((v >> 4) & 1)); break;
        case 0x01: inner_ = v & 0x0F; if (!(mode_ & 2)) mode_ = uint8_t((mode_ & ~1) | ((v >> 4) & 1)); break;
        case 0x80: mode_ = v & 0x3F; break;
        case 0x81: outer_ = v; break;
        }
        update();
    }
private:
    void update() {
        int size = (mode_ >> 4) & 3, pm = (mode_ >> 2) & 3;
        int o = outer_ << 1;                          // A22..A15 -> 16 KiB units
        int maskBits = size;                           // inner bits used in 32K units
        auto bank32 = [&](int lowA14) {
            int m = (1 << maskBits) - 1;
            int b = ((outer_ & ~m) | (inner_ & m));
            return (b << 1) | lowA14;
        };
        int b8, bc;
        if (pm < 2) { b8 = bank32(0); bc = bank32(1); }
        else {
            int m = (2 << size) - 1;                  // inner bits in 16K units: 1,2,3,4
            int sw = (o & ~m) | (inner_ & m);
            if (pm == 2) { b8 = o; bc = sw; } else { b8 = sw; bc = o | 1; }
        }
        mapPrg16(0x8000, b8); mapPrg16(0xC000, bc);
        mapChr8(chr_);
        mirr_ = kMirrVHAB[(mode_ & 3) == 2 ? 0 : (mode_ & 3) == 3 ? 1 : (mode_ & 3) == 0 ? 2 : 3];
    }
    uint8_t sel_ = 0, chr_ = 0, inner_ = 0, mode_ = 0, outer_ = 0xFF;
};

// ======================================================================
// 31: NSF-style 4 KiB PRG banking
// ======================================================================
class Mapper31 : public BankedMapper {
public:
    Mapper31(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); reset(true); }
    void reset(bool hard) override { if (hard) for (int i = 0; i < 8; i++) b_[i] = uint8_t(i == 7 ? 0xFF : i); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a < 0x8000) return false;
        size_t n = std::max<size_t>(1, cart_.prg.size() / 4096);
        v = cart_.prg[(b_[(a >> 12) & 7] % n) * 4096 + (a & 0xFFF)];
        return true;
    }
    void cpuWrite(uint16_t a, uint8_t v) override { if (a >= 0x5000 && a < 0x6000) b_[a & 7] = v; }
private:
    uint8_t b_[8] = {};
};

// ======================================================================
// 137, 138, 139, 141: Sachen 8259 D/B/C/A    150, 243: Sachen 74LS374N
// ======================================================================
class Sachen : public BankedMapper {
public:
    Sachen(Nes& n, common::Cart& c) : BankedMapper(n, c), m_(c.mapper) { prgRam_.clear(); reset(true); }
    void reset(bool hard) override { if (hard) { for (auto& r : r_) r = 0; sel_ = 0; } update(); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if ((m_ == 150 || m_ == 243) && a >= 0x4100 && a < 0x6000 && (a & 0xC101) == 0x4101) {
            v = uint8_t((v & 0xF8) | (r_[sel_] & 7));
            return true;
        }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x4100 || a >= 0x8000) return;
        if ((a & 0xC101) == 0x4100) sel_ = v & 7;
        else if ((a & 0xC101) == 0x4101) { r_[sel_] = v & 7; update(); }
    }
private:
    void update() {
        if (m_ == 150 || m_ == 243) {
            mapPrg32(r_[5] & 7);
            int chr = m_ == 150 ? ((r_[2] & 1) << 3) | ((r_[4] & 1) << 2) | (r_[6] & 3)
                                : (r_[2] & 1) | ((r_[4] & 1) << 1) | ((r_[6] & 3) << 2);
            mapChr8(chr);
            switch ((r_[7] >> 1) & 3) {
            case 0: mirr_ = Mirroring::FourScreen; l0111_ = true; break;
            case 1: mirr_ = Mirroring::Horizontal; l0111_ = false; break;
            case 2: mirr_ = Mirroring::Vertical; l0111_ = false; break;
            case 3: mirr_ = Mirroring::SingleB; l0111_ = false; break;
            }
            return;
        }
        mapPrg32(r_[5] & 7);
        bool simple = r_[7] & 1;
        if (m_ == 137) {
            if (!cart_.chrRam) {
                mapChr1(0x0000, r_[0] & 7);
                mapChr1(0x0400, (r_[1] & 7) | ((r_[4] & 1) << 4));
                mapChr1(0x0800, (r_[2] & 7) | ((r_[4] & 2) << 3));
                mapChr1(0x0C00, (r_[3] & 7) | ((r_[4] & 4) << 2) | ((r_[6] & 1) << 3));
                for (int i = 0; i < 4; i++) mapChr1(uint16_t(0x1000 + i * 0x400), -4 + i);
            }
        } else if (!cart_.chrRam) {
            int shift = m_ == 138 ? 0 : m_ == 141 ? 1 : 2;
            for (int i = 0; i < 4; i++) {
                int b = ((r_[4] & 7) << 3) | (r_[simple ? 0 : i] & 7);
                b = (b << shift) | (i & ((1 << shift) - 1));
                mapChr2(uint16_t(i * 0x800), b);
            }
        }
        l0111_ = false;
        if (simple && m_ != 137) mirr_ = Mirroring::Vertical;
        else switch ((r_[7] >> 1) & 3) {
            case 0: mirr_ = Mirroring::Vertical; break;
            case 1: mirr_ = Mirroring::Horizontal; break;
            case 2: mirr_ = Mirroring::FourScreen; l0111_ = true; break;
            case 3: mirr_ = Mirroring::SingleA; break;
        }
    }
    uint8_t ppuRead(uint16_t addr) override {
        if (addr >= 0x2000 && l0111_) return nes_.ciram()[(((addr & 0xC00) ? 1 : 0) << 10) | (addr & 0x3FF)];
        return BankedMapper::ppuRead(addr);
    }
    void ppuWrite(uint16_t addr, uint8_t v) override {
        if (addr >= 0x2000 && l0111_) { nes_.ciram()[(((addr & 0xC00) ? 1 : 0) << 10) | (addr & 0x3FF)] = v; return; }
        BankedMapper::ppuWrite(addr, v);
    }
    int m_;
    uint8_t r_[8] = {}, sel_ = 0;
    bool l0111_ = false;
};

// ======================================================================
// 132, 172, 173: TXC 22211 family   36: TXC 01-22000-400
// ======================================================================
class Txc : public BankedMapper {
public:
    Txc(Nes& n, common::Cart& c) : BankedMapper(n, c), m_(c.mapper) { prgRam_.clear(); reset(true); }
    void reset(bool hard) override { if (hard) { for (auto& r : reg_) r = 0; cmd_ = 0; acc_ = 0; inv_ = inc_ = false; stage_ = 0; s173_ = false; } update(); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x4100 && a < 0x6000) {
            if (m_ == 36) { if ((a & 0xE100) == 0x4100) { v = uint8_t((v & 0xCF) | ((acc_ & 3) << 4)); return true; } return false; }
            // 173 (TXC 05-00002-010) decodes its read with mask $E100: RRR | (S ^ V) << 3.
            if (m_ == 173 && (a & 0xE100) == 0x4100) { v = uint8_t((v & 0xF0) | (acc_ & 7) | ((s173_ ^ inv_) ? 8 : 0)); return true; }
            if ((a & 0xE103) == 0x4100) {
                if (m_ == 173) return false;
                else v = uint8_t((v & 0xC0) | ((reg_[1] ^ reg_[2]) & 0x3F) | (m_ == 132 ? 0x40 : 0));
                return true;
            }
            return false;
        }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x4100 && a < 0x6000) {
            if (m_ == 36) {
                if ((a & 0xE200) == 0x4200) { mapChr8(v & 0x0F); return; }
                switch (a & 0xE103) {
                case 0x4100: acc_ = inc_ ? uint8_t(acc_ + 1) : uint8_t(stage_ ^ (inv_ ? 3 : 0)); break;
                case 0x4101: inv_ = v & 1; break;
                case 0x4102: stage_ = (v >> 4) & 3; break;
                case 0x4103: inc_ = v & 1; break;
                }
                return;
            }
            if (m_ == 173) {
                switch (a & 0xE103) {
                case 0x4100: acc_ = inc_ ? uint8_t((acc_ + 1) & 7) : uint8_t(inv_ ? (~stage_ & 7) : stage_); break;
                case 0x4101: inv_ = v & 1; break;
                case 0x4102: stage_ = v & 7; s173_ = (v >> 3) & 1; break;
                case 0x4103: inc_ = v & 1; break;
                }
                update();
                return;
            }
            reg_[a & 3] = v;
            return;
        }
        if (a < 0x8000) return;
        if (m_ == 36) { mapPrg32(acc_ & 3); return; }
        if (m_ == 173) { out_ = acc_; update(); return; }
        cmd_ = v;
        update();
    }
private:
    void update() {
        if (m_ == 36) return;
        if (m_ == 173) { mapPrg32(0); mapChr8((out_ & 1) | (inv_ ? 0 : 2)); return; }
        mapPrg32((reg_[2] >> 2) & 1);
        if (m_ == 172) {
            mapChr8((((cmd_ ^ reg_[2]) >> 3) & 2) | (((cmd_ ^ reg_[2]) >> 5) & 1));
            mirr_ = (cmd_ & 0x80) ? Mirroring::Vertical : Mirroring::Horizontal;
        } else mapChr8(reg_[2] & 3);
    }
public:
    // Xiao Ma Li (ET.02): an 8 KiB EPROM whose /PGM pin takes CHR A14 (= ~Invert),
    // so setting Invert disables CHR-ROM (open bus, approximated by the address).
    uint8_t ppuRead(uint16_t a) override {
        if (m_ == 173 && a < 0x2000 && inv_ && cart_.chr.size() <= 8192 && !cart_.chrRam) return uint8_t(a);
        return BankedMapper::ppuRead(a);
    }
private:
    int m_;
    bool s173_ = false;
    uint8_t reg_[4] = {}, cmd_ = 0, acc_ = 0, stage_ = 0, out_ = 0;
    bool inv_ = false, inc_ = false;
};

// ======================================================================
// 112: NTDEC / Asder   156: Daou   168: Racermate   143: Sachen TCA01
// ======================================================================
class Ntdec112 : public BankedMapper {
public:
    // PRG-RAM at $6000 when the header declares it (Fighting Hero III runs
    // code copied there); iNES 1.0 images get 8 KiB as other emulators do.
    Ntdec112(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        prgRam_.clear();
        if (!c.nes2 || c.prgRamSize || c.prgNvramSize) { prgRam_.assign(8192, 0); mapPrgRam8(0x6000, 0, true, true); }
        reset(true);
    }
    void reset(bool hard) override { if (hard) { for (auto& r : r_) r = 0; sel_ = 0; outer_ = 0; } update(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        switch (a & 0xE001) {
        case 0x8000: sel_ = v & 7; return;
        case 0xA000: r_[sel_] = v; break;
        case 0xC000: outer_ = v; break;
        case 0xE000: mirr_ = (v & 1) ? Mirroring::Horizontal : Mirroring::Vertical; return;
        default: return;
        }
        update();
    }
private:
    void update() {
        mapPrg8(0x8000, r_[0]); mapPrg8(0xA000, r_[1]); mapPrg8(0xC000, -2); mapPrg8(0xE000, -1);
        mapChr2(0x0000, r_[2] >> 1); mapChr2(0x0800, r_[3] >> 1);
        for (int i = 0; i < 4; i++) mapChr1(uint16_t(0x1000 + i * 0x400), r_[4 + i] | (((outer_ >> (4 + i)) & 1) << 8));
    }
    uint8_t r_[8] = {}, sel_ = 0, outer_ = 0;
};

class Daou156 : public BankedMapper {
public:
    Daou156(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        prgRam_.assign(8192, 0); mapPrgRam8(0x6000, 0, true, true);
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) { for (auto& r : chrR_) r = 0; prg_ = 0; mirr_ = Mirroring::SingleA; }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        if (a >= 0xC000 && a <= 0xC00F) {
            int r = a & 0x0F;
            int bank = (r & 3) + ((r & 8) ? 4 : 0);
            if (r & 4) chrR_[bank] = uint16_t((chrR_[bank] & 0x00FF) | (v << 8));
            else chrR_[bank] = uint16_t((chrR_[bank] & 0xFF00) | v);
        } else if (a == 0xC010) prg_ = v;
        else if (a == 0xC014) mirr_ = (v & 1) ? Mirroring::Horizontal : Mirroring::Vertical;
        update();
    }
private:
    void update() {
        mapPrg16(0x8000, prg_); mapPrg16(0xC000, -1);
        for (int i = 0; i < 8; i++) mapChr1(uint16_t(i * 0x400), chrR_[i]);
    }
    uint16_t chrR_[8] = {}; uint8_t prg_ = 0;
};

class Racermate : public BankedMapper {
public:
    Racermate(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        if (cart_.chr.size() < 65536) cart_.chr.assign(65536, 0);
        chrWritable_ = true; prgRam_.clear();
        reset(true);
    }
    void reset(bool hard) override { if (hard) write(0); }
    void cpuWrite(uint16_t a, uint8_t v) override { if (a >= 0x8000 && a < 0xC000) write(v); }
private:
    void write(uint8_t v) {
        mapPrg16(0x8000, v >> 6); mapPrg16(0xC000, -1);
        mapChr4(0x0000, 0); mapChr4(0x1000, v & 0x0F);
    }
};

class Sachen143 : public BankedMapper {
public:
    Sachen143(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); mapPrg32(0); mapChr8(0); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x4100 && a < 0x6000 && (a & 0x4100) == 0x4100) { v = uint8_t((v & 0xC0) | (~a & 0x3F)); return true; }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t, uint8_t) override {}
};

// ======================================================================
// 105: NES-EVENT (Nintendo World Championships 1990): MMC1 + 30-bit timer
// ======================================================================
class NesEvent : public BankedMapper {
public:
    NesEvent(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.assign(8192, 0); reset(true); }
    void reset(bool hard) override {
        if (hard) { shift_ = count_ = 0; ctrl_ = 0x0C; chr0_ = 0x10; prg_ = 0; init_ = 0; counter_ = 0; pending_ = false; lastWrite_ = ~0ull - 1; }
        update();
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) { BankedMapper::cpuWrite(a, v); return; }
        bool consecutive = cycle_ == lastWrite_ + 1;
        lastWrite_ = cycle_;
        if (consecutive) return;
        if (v & 0x80) { shift_ = count_ = 0; ctrl_ |= 0x0C; update(); return; }
        shift_ |= (v & 1) << count_;
        if (++count_ < 5) return;
        switch ((a >> 13) & 3) {
        case 0: ctrl_ = shift_; break;
        case 1:
            chr0_ = shift_;
            if (init_ == 0 && (chr0_ & 0x10)) init_ = 1;
            else if (init_ == 1 && !(chr0_ & 0x10)) init_ = 2;
            break;
        case 2: break;
        case 3: prg_ = shift_; break;
        }
        shift_ = count_ = 0;
        update();
    }
    void cpuCycle() override {
        cycle_++;
        if (chr0_ & 0x10) { counter_ = 0; pending_ = false; }
        else if (++counter_ == (0x20000000u | (uint32_t(dip) << 25))) pending_ = true;
    }
    bool irq() const override { return pending_; }
    int dip = 4;   // timer DIP switches (default ~5 minutes)
private:
    void update() {
        mirr_ = kMirrVHAB[(ctrl_ & 3) == 0 ? 2 : (ctrl_ & 3) == 1 ? 3 : (ctrl_ & 3) == 2 ? 0 : 1];
        if (init_ < 2) mapPrg32(0);
        else if (!(chr0_ & 0x08)) mapPrg32((chr0_ >> 1) & 3);
        else {
            int b = prg_ & 7;
            switch ((ctrl_ >> 2) & 3) {
            case 0: case 1: mapPrg32(4 + (b >> 1)); break;
            case 2: mapPrg16(0x8000, 8); mapPrg16(0xC000, 8 + b); break;
            case 3: mapPrg16(0x8000, 8 + b); mapPrg16(0xC000, 15); break;
            }
        }
        mapChr8(0);
        bool ram = !(prg_ & 0x10);
        mapPrgRam8(0x6000, 0, ram, ram);
    }
    uint8_t shift_ = 0, count_ = 0, ctrl_ = 0x0C, chr0_ = 0x10, prg_ = 0, init_ = 0;
    uint32_t counter_ = 0; bool pending_ = false;
    uint64_t cycle_ = 0, lastWrite_ = ~0ull - 1;
};

} // namespace

// Mapper 147 (Sachen TC-U01): one register at (A & $103) == $102, $4100-$FFFF.
class Sachen147 : public BankedMapper {
public:
    Sachen147(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); reset(true); }
    void reset(bool hard) override { if (hard) r_ = 0; update(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x4100 && (a & 0x103) == 0x102) { r_ = v; update(); }
    }
private:
    void update() { mapPrg32(((r_ >> 2) & 1) | ((r_ >> 6) & 2)); mapChr8((r_ >> 3) & 0x0F); }
    uint8_t r_ = 0;
};

// Mapper 193 (NTDEC TC-112): registers at $6000-$7FFF.
class Ntdec193 : public BankedMapper {
public:
    Ntdec193(Nes& n, common::Cart& c) : BankedMapper(n, c) { prgRam_.clear(); reset(true); }
    void reset(bool hard) override { if (hard) { for (auto& r : r_) r = 0; } update(); }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x6000 && a < 0x8000) { r_[a & 3] = v; update(); }
    }
private:
    void update() {
        mapChr2(0x0000, r_[0] >> 1); mapChr2(0x0800, (r_[0] >> 1) + 1);
        mapChr2(0x1000, r_[1] >> 1); mapChr2(0x1800, r_[2] >> 1);
        mapPrg8(0x8000, r_[3]); mapPrg8(0xA000, -3); mapPrg8(0xC000, -2); mapPrg8(0xE000, -1);
    }
    uint8_t r_[4] = {};
};

std::unique_ptr<Mapper> makeExtraMapper(Nes& nes, common::Cart& c) {
    switch (c.mapper) {
    case 21: case 22: case 23: case 25: return std::make_unique<Vrc24>(nes, c);
    case 75: return std::make_unique<Vrc1>(nes, c);
    case 147: return std::make_unique<Sachen147>(nes, c);
    case 193: return std::make_unique<Ntdec193>(nes, c);
    case 73: return std::make_unique<Vrc3>(nes, c);
    case 16: case 153: case 157: case 159: return std::make_unique<Bandai>(nes, c);
    case 18: return std::make_unique<Ss88006>(nes, c);
    case 210: return std::make_unique<Namco175>(nes, c);
    case 33: return std::make_unique<Taito33>(nes, c, false);
    case 48: return std::make_unique<Taito33>(nes, c, true);
    case 80: return std::make_unique<TaitoX1005>(nes, c, false);
    case 207: return std::make_unique<TaitoX1005>(nes, c, true);
    case 82: return std::make_unique<TaitoX1017>(nes, c);
    case 32: return std::make_unique<IremG101>(nes, c);
    case 65: return std::make_unique<IremH3001>(nes, c);
    case 67: return std::make_unique<Sunsoft3>(nes, c);
    case 28: return std::make_unique<Action53>(nes, c);
    case 31: return std::make_unique<Mapper31>(nes, c);
    case 137: case 138: case 139: case 141: case 150: case 243: return std::make_unique<Sachen>(nes, c);
    case 36: case 132: case 172: case 173: return std::make_unique<Txc>(nes, c);
    case 112: return std::make_unique<Ntdec112>(nes, c);
    case 156: return std::make_unique<Daou156>(nes, c);
    case 168: return std::make_unique<Racermate>(nes, c);
    case 143: return std::make_unique<Sachen143>(nes, c);
    case 105: return std::make_unique<NesEvent>(nes, c);
    case 15: case 30: case 70: case 72: case 77: case 78: case 79: case 86: case 87: case 89: case 92: case 93:
    case 94: case 96: case 97: case 111: case 113: case 133: case 140: case 146: case 148: case 149: case 152:
    case 177: case 180: case 184: case 185: case 188: case 225: case 228: case 232: case 234: case 255:
    case 29: case 38: case 41: case 46: case 144: case 145: case 240: case 241: case 244: case 246:
        return std::make_unique<Latch>(nes, c);
    default:
        if (auto m = makeMoreMapper(nes, c)) return m;
        return makeMoreMapper2(nes, c);
    }
}

} // namespace fast
