// Optional cartridge features the frontend can drive. Every mapper that has
// one of them also derives from CartExtensions; query it with
//
//   if (auto* x = dynamic_cast<fast::CartExtensions*>(nes.mapper())) { ... }
//
// All calls are safe at any time (between frames or from the emulation
// thread); none of them resets the console.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../common/cart.h"

namespace fast {

class CartExtensions {
public:
    virtual ~CartExtensions() = default;

    // ---- Lock-on / sub-cartridge slot ---------------------------------
    // Game Genie, Pro Action Replay: the game plugged into the device.
    // Nantettatte!! Baseball (mapper 68 submapper 1): the Ko-Game sub-cassette.
    // Karaoke Studio (mapper 188): the Senyou song cassette.
    // Datach Joint ROM System (157): the data pack is the main image (the
    //   No-Intro dumps already include the Datach base unit), so no slot.
    // `cart` is copied; pass nullptr to remove the cartridge. A lock-on image
    // may be a full .nes image (header used) or a raw ROM (sub-cassettes).
    virtual bool hasLockOnSlot() const { return false; }
    virtual std::string lockOnSlotName() const { return {}; }
    virtual bool setLockOnCart(const common::Cart* cart, std::string* err) {
        (void)cart; if (err) *err = "this cartridge has no slot"; return false;
    }
    virtual bool lockOnInserted() const { return false; }

    // ---- Barcode reader (Datach) --------------------------------------
    // `digits`: 13 or 12 (EAN-13), 8 or 7 (EAN-8) decimal digits. The check
    // digit is always recomputed (a 13th/8th digit given is replaced, as the
    // Datach games only accept valid codes). The bit stream starts
    // immediately; the game must be at its "swipe the card" prompt.
    // The frontend's shared "Scan barcode" entry should call this when the
    // mapper has a reader and no Barcode Battler is attached.
    virtual bool hasBarcodeReader() const { return false; }
    virtual bool scanBarcode(const std::string& digits, std::string* err) {
        (void)digits; if (err) *err = "no barcode reader"; return false;
    }
    virtual bool barcodeBusy() const { return false; }

    // ---- Microphone on the cartridge (Karaoke Studio, Korean karaoke) --
    // level: 0 = silence .. 1 = loud (the frontend can feed the peak of its
    // audio input once per frame, or a key as 0/1).
    virtual bool hasMicrophone() const { return false; }
    virtual void setMicrophone(float level) { (void)level; }

    // ---- DIP switches / timers -----------------------------------------
    // Nintendo World Championships 1990 (105) and Nintendo Campus Challenge
    // 1991 (555): 4 switches = timer length (time = (16 + value) * 2^25 / 1.79 MHz,
    // default 4 ~ 6.25 min). timerSeconds() < 0 if not running.
    virtual int dipSwitchCount() const { return 0; }
    virtual int dipSwitches() const { return 0; }
    virtual void setDipSwitches(int value) { (void)value; }
    virtual double timerSeconds() const { return -1; }
};

// Computes an EAN-13 (12/13 digits) or EAN-8 (7/8 digits) bar pattern:
// one entry per module, 1 = black bar, with 32 quiet-zone modules on both
// sides. Returns false for invalid input.
bool eanModules(const std::string& digits, std::vector<uint8_t>& modules, std::string* err);

} // namespace fast
