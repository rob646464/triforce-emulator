// Fast, cycle-accurate NES core. Designed to be checked cycle-by-cycle against
// the transistor-level board in src/tlnes (see tools/lockstep), so every
// externally visible event (CPU bus cycles, PPU pixels) must match it.
//
// TIMING MODEL (NTSC, all in master clocks of 21.477272 MHz):
//   * One CPU cycle = 12 master clocks. One PPU dot = 4 master clocks.
//   * Nes::masterClock_ counts master clocks since power on.
//   * Every CPU bus cycle (including dummy reads/writes and DMA cycles) is
//     exactly one call to Nes::cpuRead() or Nes::cpuWrite(). Those functions
//     advance the PPU to the point inside the cycle where the access happens,
//     perform the access, then advance to the end of the cycle, clock the APU
//     and mapper, and update interrupt lines.
//   * ppuAlignment_ (0..3) is the master-clock phase of the PPU dot counter
//     relative to the CPU cycle, chosen at power on (the "alignment lottery").
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../common/cart.h"
#include "../common/trace.h"

namespace fast {

class Nes;
class Cpu2A03;
class Ppu2C02;
class Mapper;
class InputDevice;

// ---------------------------------------------------------------- mappers
class Mapper {
public:
    explicit Mapper(Nes& nes, common::Cart& cart) : nes_(nes), cart_(cart) {}
    virtual ~Mapper() = default;
    virtual void reset(bool hard) { (void)hard; }
    // CPU access to $4020-$FFFF. Return true and set v if the cart drives the
    // data bus (v holds the current open-bus value on entry). Bits the cart
    // does not drive must be left as they are in v.
    virtual bool cpuRead(uint16_t addr, uint8_t& v) = 0;
    // Called for EVERY CPU write (all addresses; carts may decode $4020+ or
    // even snoop lower writes). Must ignore addresses it does not decode.
    virtual void cpuWrite(uint16_t addr, uint8_t v) = 0;
    // Once per CPU cycle, after the access (for IRQ counters, FDS drive...).
    virtual void cpuCycle() {}
    // PPU bus: whole $0000-$3FFF range as seen on the cartridge connector.
    // Nametables live in Nes::ciram() unless the mapper supplies its own.
    virtual uint8_t ppuRead(uint16_t addr) = 0;
    virtual void ppuWrite(uint16_t addr, uint8_t v) = 0;
    // Every time the PPU puts a new address on its bus (ALE), for A12-clocked
    // IRQ counters (MMC3) and similar snooping.
    virtual void ppuAddress(uint16_t addr) { (void)addr; }
    virtual bool irq() const { return false; }
    // True if nothing the CPU can see of this cart (reads, /IRQ, audio, what
    // cpuCycle() does) depends on what the PPU does, and nothing it does for
    // the PPU depends on the CPU cycle: the PPU may then lag behind the CPU
    // and catch up later with the same result (Nes::syncPpu).
    virtual bool ppuFree() const { return false; }
    // The same for a limited time: master clocks from now during which it holds.
    virtual int ppuLag() const { return ppuFree() ? 1 << 28 : 0; }
    // Expansion audio, added to the 2A03 mix. Scale: 1.0 == full-scale 2A03 output.
    virtual float audio() { return 0.0f; }
    // Battery-backed save RAM (empty if none).
    virtual std::vector<uint8_t>* saveRam() { return nullptr; }

protected:
    // Helper: map a nametable address through the cart's CIRAM wiring.
    uint8_t& ciramAt(uint16_t addr, common::Mirroring m);
    Nes& nes_;
    common::Cart& cart_;
};

std::unique_ptr<Mapper> createMapper(Nes& nes, common::Cart& cart, std::string* err);

// ---------------------------------------------------------------- input
class InputDevice {
public:
    virtual ~InputDevice() = default;
    // OUT0 (strobe) level, updated whenever $4016 bit 0 latch changes.
    virtual void setStrobe(bool high) = 0;
    // Rising edge of the port's /OE line (end of a $4016/$4017 read run).
    virtual void clock() = 0;
    // Bits D0-D4 as driven onto the data bus while /OE is low (1 = high).
    virtual uint8_t read() = 0;
    // OUT0-OUT2 ($4016 write bits 0-2 as latched on the pins), called whenever
    // any of them changes (expansion-port devices use OUT1/OUT2).
    virtual void setOut(uint8_t out) { (void)out; }
};

// ---------------------------------------------------------------- system
class Nes {
public:
    Nes();
    ~Nes();
    bool load(const std::string& path, std::string* err);
    bool loadCart(const common::Cart& cart, std::string* err);
    // FDS needs the RP2C33 BIOS (8 KiB disksys.rom).
    void setFdsBios(std::vector<uint8_t> bios) { fdsBios_ = std::move(bios); }
    const std::vector<uint8_t>& fdsBios() const { return fdsBios_; }

    // Console model. Famicom: the PPU's /RES pin is tied high (no power-on
    // warm-up, Reset doesn't reset the PPU). Applied at the next powerOn().
    enum class Console { Nes, Famicom };
    void setConsole(Console c) { console_ = c; }
    // Television system. Pal: 2A07 + 2C07 (26.601712 MHz; CPU 1/16, dot 1/5,
    // 312 lines of which 70 vertical blanking). Dendy: the Famicom clones of
    // the PAL countries (CPU 1/15, dot 1/5, 312 lines, vblank 51 lines after
    // the picture). Auto: from the cartridge image's NES 2.0 header. Applied at
    // the next powerOn().
    // There is no netlist of these chips: everything not documented (nesdev
    // "Cycle reference chart", "PAL video") behaves as in the NTSC chips. One
    // tick of masterClock() stays a quarter of a dot, so a PAL CPU cycle is 12
    // or 13 of them (12.8 on average).
    enum class Region { Auto, Ntsc, Pal, Dendy };
    void setRegion(Region r) { regionSet_ = r; }
    Region region() const { return region_; }
    double frameRate() const { return region_ == Region::Ntsc ? 21477272.0 / ((341.0 * 262.0 - 0.5) * 4.0) : 26601712.0 / (341.0 * 312.0 * 5.0); }
    Console console() const { return console_; }
    // Famicom for FDS images and Japanese/Asian No-Intro dumps, NES otherwise.
    static Console consoleForFile(const std::string& fileName, bool fds);

    // Power-on contents of memories/registers that are undefined on hardware
    // (applied at the next powerOn(); deterministic either way).
    //   Typical (default): what real consoles tend to show - CPU RAM blocks
    //     FF FF FF FF 00 00 00 00 ..., OAMADDR $00, palette as read from a
    //     real 2C02. See Nes::powerOn for the games that depend on it.
    //   Netlist: exactly the transistor-level board's state (RAM $00,
    //     OAMADDR 5, palette $3F x16 / $00 x16) - for lockstep comparisons.
    enum class PowerOnState { Typical, Netlist };
    void setPowerOnState(PowerOnState s) { powerOnState_ = s; }

    void powerOn(int alignment = 0);
    void reset();                    // reset button
    void runFrame();                 // until the PPU finishes a frame
    void runCpuCycles(uint64_t n);

    void setInput(int port, std::unique_ptr<InputDevice> dev);
    InputDevice* input(int port) { return ports_[port & 1].get(); }

    // -------- bus interface used by the CPU core (one call == one CPU cycle)
    uint8_t cpuRead(uint16_t addr);
    void cpuWrite(uint16_t addr, uint8_t v);
    // The 2A03 tells the board the state of its controller pins for the
    // current cycle BEFORE calling cpuRead/cpuWrite. oe[n] true == /OE low.
    void setJoyPins(bool oe1, bool oe2, uint8_t out);
    // The 2A03 tells the board whether the 6502's own address (not the DMA
    // address) is in $4000-$401F for the current cycle: its internal
    // registers respond only then, indexed by the external address bits 0-4.
    void setRegSpace(bool active) { regSpace_ = active; }

    // -------- bus interface used by the PPU core
    uint8_t ppuBusRead(uint16_t addr);
    void ppuBusWrite(uint16_t addr, uint8_t v);
    void ppuBusAddress(uint16_t addr);

    // -------- state access
    uint8_t* ram() { return ram_.data(); }
    uint8_t* ciram() { return ciram_.data(); }
    uint8_t openBus() const { return openBus_; }
    void setOpenBus(uint8_t v) { openBus_ = v; }
    uint64_t masterClock() const { return masterClock_; }
    uint64_t cpuCycles() const { return cpuCycles_; }
    // For Mapper::ppuAddress() etc.: the CPU cycle (as counted by cpuCycles())
    // that the PPU is in, also while it is catching up.
    int64_t ppuCycle() const;
    int64_t testPpuCycle = -1;       // >= 0: what ppuCycle() returns (cart tests without a running PPU)
    uint64_t frames() const;
    const uint16_t* frame() const;        // 256x240, 6-bit color | emphasis << 6
    int ppuScanline() const;
    int ppuDot() const;
    bool irqLine() const;                 // combined /IRQ (APU, mapper)
    Cpu2A03& cpu() { return *cpu_; }
    Ppu2C02& ppu() { return *ppu_; }
    Mapper* mapper() { return mapper_.get(); }
    common::Cart& cart() { return cart_; }

    // -------- audio: mono float samples at audioRate (default 48000)
    void setAudioRate(int hz) { audioRate_ = hz; }
    std::vector<float>& audioBuffer() { return audio_; }
    void pushAudioSample(float s);        // called once per CPU cycle with the mixed level

    // -------- hooks
    std::function<void(const common::CpuCycleTrace&)> onCpuCycle;
    bool lazyPpu = true;             // let the PPU run in bursts (same results; off for tests)

private:
    Console console_ = Console::Nes;
    Region regionSet_ = Region::Auto, region_ = Region::Ntsc;
    bool palClock_ = false; int palPhase_ = 0;   // 2A07: 64 ticks per 5 cycles
    double cpuHz_ = 21477272.0 / 12.0;
    uint64_t cycleStart() {
        if (palClock_ && (palPhase_ += 4) >= 5) { palPhase_ -= 5; masterClock_++; }
        return masterClock_;
    }
    PowerOnState powerOnState_ = PowerOnState::Typical;
    friend class Cpu2A03;
    void advancePpuTo(uint64_t master);
    void syncPpu() { advancePpuTo(masterClock_); }
    int64_t ppuTickBase_ = 0;        // PPU tick count at master clock 0
    uint64_t ppuLagUntil_ = 0;       // master clock up to which the CPU cannot notice
    void endCycle(uint16_t addr, uint8_t data, bool read);
    bool nmiSample_ = false;

    std::unique_ptr<Cpu2A03> cpu_;
    std::unique_ptr<Ppu2C02> ppu_;
    std::unique_ptr<Mapper> mapper_;
    std::unique_ptr<InputDevice> ports_[2];
    common::Cart cart_;
    std::vector<uint8_t> fdsBios_;
    std::array<uint8_t, 2048> ram_{};
    std::array<uint8_t, 4096> ciram_{};   // 2 KiB on the board; 4 KiB for four-screen carts
    uint8_t openBus_ = 0;
    uint64_t masterClock_ = 0, ppuMaster_ = 0, cpuCycles_ = 0;
    int ppuAlignment_ = 0;
    bool oe_[2] = {false, false};
    bool regSpace_ = false;
    uint8_t out_ = 0;

    int audioRate_ = 48000;
    double audioPhase_ = 0, audioAcc_ = 0; int audioN_ = 0;
    float hpPrev_ = 0, hpOut_ = 0, lp_ = 0;
    std::vector<float> audio_;
};

} // namespace fast
