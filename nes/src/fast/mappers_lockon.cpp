// Lock-on and sub-cartridge hardware:
//   - Galoob Game Genie and Datel Pro Action Replay (pass-through devices,
//     recognised by the CRC-32 of their BIOS images; the game goes in the
//     slot with CartExtensions::setLockOnCart)
//   - Bandai Karaoke Studio (188): song cassette slot + microphone
//   - Sunsoft-4 Nantettatte!! Baseball (68 submapper 1): Ko-Game sub-cassette
//   - EAN-13/EAN-8 bar patterns for the Datach barcode reader (157, whose
//     mapper is the Bandai class in mappers_extra.cpp)
// Behaviour follows the nesdev wiki and NintendulatorNRS.
#include <algorithm>
#include <cstring>

#include "mappers.h"
#include "mappers_api.h"

namespace fast {

using common::Mirroring;

// ----------------------------------------------------------------------
// EAN barcodes (Datach). NintendulatorNRS layout: 32 white modules, guard
// 101, data, centre 01010, data, guard 101, 32 white modules. The check
// digit is always computed from the others (as the real printed cards
// carry correct check digits).
// ----------------------------------------------------------------------
bool eanModules(const std::string& digits, std::vector<uint8_t>& m, std::string* err) {
    static const uint8_t parity[10][6] = {{0, 0, 0, 0, 0, 0}, {0, 0, 1, 0, 1, 1}, {0, 0, 1, 1, 0, 1}, {0, 0, 1, 1, 1, 0},
                                          {0, 1, 0, 0, 1, 1}, {0, 1, 1, 0, 0, 1}, {0, 1, 1, 1, 0, 0}, {0, 1, 0, 1, 0, 1},
                                          {0, 1, 0, 1, 1, 0}, {0, 1, 1, 0, 1, 0}};
    // 7-module patterns, MSB = first module
    static const uint8_t leftOdd[10] = {0x0D, 0x19, 0x13, 0x3D, 0x23, 0x31, 0x2F, 0x3B, 0x37, 0x0B};
    static const uint8_t leftEven[10] = {0x27, 0x33, 0x1B, 0x21, 0x1D, 0x39, 0x05, 0x11, 0x09, 0x17};
    static const uint8_t right[10] = {0x72, 0x66, 0x6C, 0x42, 0x5C, 0x4E, 0x50, 0x44, 0x48, 0x74};
    std::vector<int> d;
    for (char c : digits) {
        if (c == ' ' || c == '-') continue;
        if (c < '0' || c > '9') { if (err) *err = "barcode must be decimal digits"; return false; }
        d.push_back(c - '0');
    }
    size_t n = d.size();
    if (n != 13 && n != 12 && n != 8 && n != 7) { if (err) *err = "barcode needs 7/8 (EAN-8) or 12/13 (EAN-13) digits"; return false; }
    m.clear();
    auto put7 = [&](uint8_t p) { for (int j = 6; j >= 0; j--) m.push_back((p >> j) & 1); };
    auto bits = [&](std::initializer_list<int> l) { for (int b : l) m.push_back(uint8_t(b)); };
    m.insert(m.end(), 32, 0);
    bits({1, 0, 1});
    if (n >= 12) {
        int sum = 0;
        for (int i = 0; i < 12; i++) sum += d[size_t(i)] * ((i & 1) ? 3 : 1);
        int check = (10 - sum % 10) % 10;
        for (int i = 0; i < 6; i++) put7(parity[d[0]][i] ? leftEven[d[size_t(i + 1)]] : leftOdd[d[size_t(i + 1)]]);
        bits({0, 1, 0, 1, 0});
        for (int i = 7; i < 12; i++) put7(right[d[size_t(i)]]);
        put7(right[check]);
    } else {
        int sum = 0;
        for (int i = 0; i < 7; i++) sum += (i & 1) ? d[size_t(i)] : d[size_t(i)] * 3;
        int check = (10 - sum % 10) % 10;
        for (int i = 0; i < 4; i++) put7(leftOdd[d[size_t(i)]]);
        bits({0, 1, 0, 1, 0});
        for (int i = 4; i < 7; i++) put7(right[d[size_t(i)]]);
        put7(right[check]);
    }
    bits({1, 0, 1});
    m.insert(m.end(), 32, 0);
    return true;
}

namespace {

// Strips a raw image of an optional iNES header.
std::vector<uint8_t> lockOnPrg(const common::Cart& c) { return c.prg; }

// ======================================================================
// 188: Bandai Karaoke Studio. 128 KiB internal ROM; the song cassette's
// ROM appears at $8000-$BFFF when D4 of the latch is clear (internal bank
// D0-D2 when set). $6000-$7FFF read: bits 0-1 = 1, bit 2 = microphone
// above threshold (the mic is on the main unit).
// No-Intro "Senyou Cassette" images contain base + cassette (256 KiB).
// ======================================================================
class Karaoke188 : public BankedMapper, public CartExtensions {
public:
    Karaoke188(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        prgRam_.clear();
        if (c.prg.size() > 0x20000) ext_.assign(c.prg.begin() + 0x20000, c.prg.end());
        if (cart_.chrRam) mapChr8(0);
        reset(true);
    }
    void reset(bool hard) override { if (hard) data_ = 0; sync(); }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x6000 && a < 0x8000) { v = uint8_t(3 | (mic_ > 0.333f ? 4 : 0)); return true; }
        if (a >= 0x8000 && a < 0xC000 && !(data_ & 0x10)) {
            if (ext_.empty()) return false;                 // no cassette: open bus
            v = ext_[((size_t(data_ & 0x0F) & 7) * 0x4000 + (a & 0x3FFF)) % ext_.size()];
            return true;
        }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override { if (a >= 0x8000) { data_ = v; sync(); } }

    bool hasLockOnSlot() const override { return true; }
    std::string lockOnSlotName() const override { return "Karaoke Studio Senyou Cassette"; }
    bool lockOnInserted() const override { return !ext_.empty(); }
    bool setLockOnCart(const common::Cart* c, std::string* err) override {
        if (!c) { ext_.clear(); return true; }
        std::vector<uint8_t> p = lockOnPrg(*c);
        // A full No-Intro combination image: take the part after the base unit.
        if (p.size() > 0x20000) p.erase(p.begin(), p.begin() + 0x20000);
        if (p.empty()) { if (err) *err = "empty cassette image"; return false; }
        ext_ = std::move(p);
        return true;
    }
    bool hasMicrophone() const override { return true; }
    void setMicrophone(float level) override { mic_ = level; }
private:
    void sync() {
        mapPrg16(0x8000, data_ & 7);                       // used when D4 = 1
        mapPrg16(0xC000, 7);
    }
    std::vector<uint8_t> ext_;
    uint8_t data_ = 0;
    float mic_ = 0;
};

// ======================================================================
// 68: Sunsoft-4. Submapper 1 (Nantettatte!! Baseball): PRG bit 3 clear
// selects the sub-cassette slot at $8000-$BFFF. The sub-cassette's ROM is
// only enabled for 107520 CPU cycles after a write to $6000-$7FFF while
// the PRG-RAM is disabled (its enable is a retriggerable monostable);
// otherwise $8000-$BFFF is open bus. $C000 is fixed to bank 7.
// No-Intro "+ Ko-Game Cassette" images: 128 KiB base + 16 KiB sub-cassette.
// ======================================================================
class Sunsoft4 : public BankedMapper, public CartExtensions {
public:
    Sunsoft4(Nes& n, common::Cart& c) : BankedMapper(n, c) {
        prgRam_.assign(8192, 0);
        sub_ = c.submapper == 1;
        if (sub_ && c.prg.size() > 0x20000) ext_.assign(c.prg.begin() + 0x20000, c.prg.end());
        reset(true);
    }
    void reset(bool hard) override {
        if (hard) { prg_ = 0; for (auto& r : chrR_) r = 0; ntR_[0] = ntR_[1] = 0x80; ctl_ = 0; timer_ = 0; }
        update();
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (sub_ && a >= 0x8000 && a < 0xC000 && !(prg_ & 8)) {
            if (!timer_ || ext_.empty()) return false;
            v = ext_[(a & 0x3FFF) % ext_.size()];
            return true;
        }
        return BankedMapper::cpuRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a < 0x8000) {
            if (a >= 0x6000 && sub_ && !(prg_ & 0x10)) { timer_ = 107520; return; }
            BankedMapper::cpuWrite(a, v);
            return;
        }
        switch (a & 0xF000) {
        case 0x8000: chrR_[0] = v; break;
        case 0x9000: chrR_[1] = v; break;
        case 0xA000: chrR_[2] = v; break;
        case 0xB000: chrR_[3] = v; break;
        case 0xC000: ntR_[0] = v | 0x80; break;
        case 0xD000: ntR_[1] = v | 0x80; break;
        case 0xE000: ctl_ = v; break;
        case 0xF000: prg_ = v; break;
        }
        update();
    }
    void cpuCycle() override { if (timer_) timer_--; }
    uint8_t ppuRead(uint16_t addr) override {
        if (addr >= 0x2000 && (ctl_ & 0x10)) {
            int page = &ciramAt(addr, mirr_) - nes_.ciram() >= 0x400 ? 1 : 0;
            return cart_.chr[(size_t(ntR_[page]) * 1024 + (addr & 0x3FF)) % cart_.chr.size()];
        }
        return BankedMapper::ppuRead(addr);
    }
    void ppuWrite(uint16_t addr, uint8_t v) override {
        if (addr >= 0x2000 && (ctl_ & 0x10)) return;
        BankedMapper::ppuWrite(addr, v);
    }

    bool hasLockOnSlot() const override { return sub_; }
    std::string lockOnSlotName() const override { return sub_ ? "Nantettatte!! Baseball Ko-Game Cassette" : ""; }
    bool lockOnInserted() const override { return !ext_.empty(); }
    bool setLockOnCart(const common::Cart* c, std::string* err) override {
        if (!sub_) { if (err) *err = "this cartridge has no slot"; return false; }
        if (!c) { ext_.clear(); return true; }
        std::vector<uint8_t> p = lockOnPrg(*c);
        if (p.size() > 0x20000) p.erase(p.begin(), p.begin() + 0x20000);   // combined image
        if (p.empty()) { if (err) *err = "empty sub-cassette image"; return false; }
        ext_ = std::move(p);
        return true;
    }
private:
    void update() {
        mirr_ = kVHAB[ctl_ & 3];
        if (sub_) {
            if (prg_ & 8) mapPrg16(0x8000, prg_ & 7);
            mapPrg16(0xC000, 7);
        } else { mapPrg16(0x8000, prg_ & 0x0F); mapPrg16(0xC000, -1); }
        for (int i = 0; i < 4; i++) mapChr2(uint16_t(i * 0x800), chrR_[i]);
        bool en = prg_ & 0x10;
        mapPrgRam8(0x6000, 0, en, en);
    }
    static constexpr Mirroring kVHAB[4] = {Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleA, Mirroring::SingleB};
    bool sub_ = false;
    std::vector<uint8_t> ext_;
    uint32_t timer_ = 0;
    uint8_t prg_ = 0, chrR_[4] = {}, ntR_[2] = {0x80, 0x81}, ctl_ = 0;
};

// ======================================================================
// Pass-through devices. The device's own ROM is the loaded image; the game
// in its slot gets a mapper of its own (created with createMapper on a
// private copy of the game's Cart).
// ======================================================================
class PassThrough : public Mapper, public CartExtensions {
public:
    PassThrough(Nes& n, common::Cart& c) : Mapper(n, c) {}
    bool hasLockOnSlot() const override { return true; }
    bool lockOnInserted() const override { return game_ != nullptr; }
    bool setLockOnCart(const common::Cart* c, std::string* err) override {
        game_.reset(); gameCart_.reset();
        if (!c) return true;
        gameCart_ = std::make_unique<common::Cart>(*c);
        game_ = createMapper(nes_, *gameCart_, err);
        if (!game_) { gameCart_.reset(); return false; }
        game_->reset(true);
        return true;
    }
    // The game's mapper is driven every cycle whatever the device's mode.
    void cpuCycle() override { if (game_) game_->cpuCycle(); }
    void ppuAddress(uint16_t addr) override { if (game_) game_->ppuAddress(addr); }
    bool irq() const override { return game_ && game_->irq(); }
    float audio() override { return game_ ? game_->audio() : 0.0f; }
    std::vector<uint8_t>* saveRam() override { return game_ ? game_->saveRam() : nullptr; }
    // CartExtensions of the game (e.g. a Datach behind a Game Genie) are
    // reachable through this.
    Mapper* game() { return game_.get(); }
protected:
    bool gameRead(uint16_t a, uint8_t& v) { return game_ && game_->cpuRead(a, v); }
    void gameWrite(uint16_t a, uint8_t v) { if (game_) game_->cpuWrite(a, v); }
    uint8_t gamePpuRead(uint16_t a) { return game_ ? game_->ppuRead(a) : uint8_t(a >= 0x2000 ? biosNt(a) : 0); }
    void gamePpuWrite(uint16_t a, uint8_t v) { if (game_) game_->ppuWrite(a, v); else if (a >= 0x2000) biosNt(a) = v; }
    // The devices' own nametable decode: CIRAM A10 = PPU A10 (vertical).
    uint8_t& biosNt(uint16_t a) { return nes_.ciram()[((a >> 10) & 1) * 0x400 + (a & 0x3FF)]; }
    std::unique_ptr<common::Cart> gameCart_;
    std::unique_ptr<Mapper> game_;
};

// Galoob Game Genie: 4 KiB BIOS mirrored at $8000-$FFFF; CHR is built from
// the PPU address (the dumped 8 KiB CHR is what that logic produces).
class GameGenie : public PassThrough {
public:
    GameGenie(Nes& n, common::Cart& c) : PassThrough(n, c) { reset(true); }
    std::string lockOnSlotName() const override { return "Game Genie: game cartridge"; }
    void reset(bool hard) override {
        if (game_) game_->reset(hard);
        if (hard) {
            gameMode_ = false;
            for (auto& k : codes_) k = Code{};
        }
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (!gameMode_) {
            if (a >= 0x8000) { v = cart_.prg[(a & 0x0FFF) % cart_.prg.size()]; return true; }
            return gameRead(a, v);
        }
        bool driven = gameRead(a, v);
        if (a < 0x8000) return driven;
        for (const Code& k : codes_) {
            if (!k.enable || k.addr != a) continue;
            if (k.compare && v != k.compareValue) continue;
            uint8_t r = k.replaceValue;
            // $C020-$FFFF: the device holds /ROMSEL high, so a board that
            // decodes $4020-$7FFF also drives the bus (wired AND).
            if (a >= 0xC020) { uint8_t lo = 0xFF; if (gameRead(uint16_t(a & 0x7FFF), lo)) r &= lo; }
            v = r;
            driven = true;
        }
        return driven;
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (gameMode_ || a < 0x8000) { gameWrite(a, v); return; }
        int r = a & 0x0FFF;
        if (r == 0) {
            // No game in the slot (not possible on hardware: the console's CIC
            // check goes through the game): stay in the menu.
            gameMode_ = (v & 1) && game_;
            for (int i = 0; i < 3; i++) { codes_[i].compare = v & (2 << i); codes_[i].enable = !(v & (0x10 << i)); }
            return;
        }
        if (r > 12) return;
        Code& k = codes_[(r - 1) >> 2];
        switch ((r - 1) & 3) {
        case 0: k.addr = uint16_t(0x8000 | ((v & 0x7F) << 8) | (k.addr & 0xFF)); break;
        case 1: k.addr = uint16_t((k.addr & 0xFF00) | v); break;
        case 2: k.compareValue = v; break;
        case 3: k.replaceValue = v; break;
        }
    }
    uint8_t ppuRead(uint16_t a) override {
        if (gameMode_) return gamePpuRead(a);
        if (a < 0x2000) {
            if (a & 4) return uint8_t(((a & 0x10) ? 0xF0 : 0) | ((a & 0x20) ? 0x0F : 0));
            return uint8_t(((a & 0x40) ? 0xF0 : 0) | ((a & 0x80) ? 0x0F : 0));
        }
        return biosNt(a);
    }
    void ppuWrite(uint16_t a, uint8_t v) override {
        if (gameMode_) { gamePpuWrite(a, v); return; }
        if (a >= 0x2000) biosNt(a) = v;
    }
private:
    struct Code { bool enable = false, compare = false; uint16_t addr = 0xFFFF; uint8_t compareValue = 0, replaceValue = 0; };
    Code codes_[3];
    bool gameMode_ = false;
};

// Datel Pro Action Replay: 32 KiB BIOS + 8 KiB CHR, 4 KiB RAM at $5000.
// Fetching the NMI vector ($FFFA) toggles between BIOS and game.
class ProActionReplay : public PassThrough {
public:
    ProActionReplay(Nes& n, common::Cart& c) : PassThrough(n, c) { reset(true); }
    std::string lockOnSlotName() const override { return "Pro Action Replay: game cartridge"; }
    void reset(bool hard) override {
        if (game_) game_->reset(hard);
        if (hard) std::memset(ram_, 0, sizeof ram_);
        gameMode_ = false;                     // reset shows the menu
    }
    bool cpuRead(uint16_t a, uint8_t& v) override {
        if (a >= 0x5000 && a < 0x6000) { v = ram_[a & 0xFFF]; return true; }
        if (a < 0x8000) return gameRead(a, v);
        if (!gameMode_) {
            if (a == 0xFFFA && game_) { gameMode_ = true; return gameRead(a, v); }
            v = cart_.prg[(a & 0x7FFF) % cart_.prg.size()];
            return true;
        }
        if (a == 0xFFFA) { gameMode_ = false; v = cart_.prg[(a & 0x7FFF) % cart_.prg.size()]; return true; }
        return gameRead(a, v);
    }
    void cpuWrite(uint16_t a, uint8_t v) override {
        if (a >= 0x5000 && a < 0x6000) { ram_[a & 0xFFF] = v; return; }
        gameWrite(a, v);
    }
    uint8_t ppuRead(uint16_t a) override {
        if (gameMode_) return gamePpuRead(a);
        if (a < 0x2000) return cart_.chr.empty() ? 0 : cart_.chr[a % cart_.chr.size()];
        return biosNt(a);
    }
    void ppuWrite(uint16_t a, uint8_t v) override {
        if (gameMode_) { gamePpuWrite(a, v); return; }
        if (a >= 0x2000 && a < 0x3F00) biosNt(a) = v;
    }
private:
    uint8_t ram_[4096] = {};
    bool gameMode_ = false;
};

} // namespace

std::unique_ptr<Mapper> makeLockOnMapper(Nes& nes, common::Cart& c) {
    if (c.mapper == 0 && !c.isFds) {
        switch (c.crc32) {
        case 0x2E4CCF46: return std::make_unique<GameGenie>(nes, c);                     // Game Genie (USA)
        case 0x178DBA78: case 0x0C5F3973: case 0x4D7D896C: return std::make_unique<ProActionReplay>(nes, c);
        }
        return nullptr;
    }
    if (c.mapper == 188) return std::make_unique<Karaoke188>(nes, c);
    if (c.mapper == 68) return std::make_unique<Sunsoft4>(nes, c);
    return nullptr;
}

} // namespace fast
