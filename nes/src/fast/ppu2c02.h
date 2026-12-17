// RP2C02G picture processing unit, dot accurate (and sub-dot where register
// access timing requires it). Talks to VRAM only through Nes::ppuBus*.
//
// TIMING CONTRACT (measured on the 2C02 + 2A03 netlists, see tests/probe_ppu_*):
//   * masterTick() = one master clock = one rising + one falling clk0 edge.
//     The 2C02 only changes state on rising edges; its dot clock phases
//     (pclk0 / pclk1) each last two master clocks.
//   * A CPU cycle is 12 master clocks starting right after M2 falls. M2 (and
//     so /CE for $2000-$3FFF) rises on the rising clk0 edge of the 5th master
//     clock of the cycle and falls at the end of the 12th.
//   * read()/write() must be called after exactly kAccessTick master clocks of
//     the cycle have been ticked (Nes::cpuRead/cpuWrite kAccessPoint). The PPU
//     then simulates the whole /CE-low window itself (running ahead up to the
//     end of the CPU cycle) and silently absorbs the following masterTick()
//     calls up to the end of the cycle. kAccessTick must be <= 5.
//   * During write cycles the 2A03 first drives the previous bus value and the
//     new data only from the middle of the 6th master clock; the PPU samples
//     Nes::openBus() on every masterTick() to know that previous value.
#pragma once
#include <cstdint>
#include <vector>

namespace fast {

class Nes;

class Ppu2C02 {
public:
    static constexpr int kAccessTick = 5;

    // On the NES board both chips start together, but the 2A03 needs one
    // master clock cycle more than Cpu2A03's reset sequence models before its
    // first bus cycle boundary (plus 2 master clocks of divider phase): the
    // PPU therefore runs kPowerOnLead master clocks inside powerOn(), so that
    // fast alignment 0 matches the transistor-level board at alignment 0
    // (measured: TL PPU at V0 H22 when the $FFFC read ends, fast was at H18).
    static constexpr int kPowerOnLead = 14;
    void setPowerOnLead(int masterClocks) { lead_ = masterClocks; }   // tests: 0 = raw netlist power-on state

    // NES boards drive the 2C02 /RES pin from the reset circuit, so after power-on
    // or Reset the PPU ignores $2000/$2001/$2005/$2006 until its first pre-render
    // line (~29658 CPU cycles). The Famicom ties /RES to +5 V: no warm-up, and the
    // Reset button leaves the PPU running. Takes effect at the next powerOn().
    void setResetWired(bool wired) { resetWired_ = wired; }
    bool resetWired() const { return resetWired_; }
    // 0 = 2C02 (NTSC), 1 = 2C07 (PAL), 2 = UA6538 (Dendy). At the next powerOn().
    void setRegion(int r) { region_ = r; }

    explicit Ppu2C02(Nes& nes);
    ~Ppu2C02();
    void powerOn();
    void reset();
    // Advance by one master clock (1/4 dot). Implementations may do all work
    // on one of the four phases; register access happens between calls.
    void masterTick();
    // n > 0 master clocks with a constant Nes::openBus(); same result as n
    // masterTick() calls, much faster.
    void advance(int n);
    // CPU register interface ($2000-$2007 mirrored). `addr` is the full CPU
    // address. read() returns the value the PPU drives onto the CPU data bus
    // (PPU-internal open-bus latch for undriven bits).
    uint8_t read(uint16_t addr);
    void write(uint16_t addr, uint8_t v);
    bool nmiLine() const;             // true == /INT pulled low
    // /INT pin over the last 64 master clocks: bit k = pulled low k ticks
    // before the latest one (bit 0 = now). For the board's /NMI net delay.
    uint64_t nmiHistory() const;
    // Master clocks from now during which, if no register is accessed, /INT
    // stays as it has been and no frame ends (0: do not rely on anything).
    int steadyAhead() const;
    uint64_t tickNumber() const;      // ticks simulated, counting the one in progress
    // Output
    const uint16_t* frame() const;    // 256x240, 6-bit color | emphasis << 6
    uint64_t frames() const;
    int scanline() const;             // 0..261 (261 = pre-render; PAL/Dendy 0..311)
    int dot() const;                  // 0..340

    // ---- options / state access (lockstep, tests, savestates)
    // OAM: 0..255 primary, 256..287 secondary. Palette: 0..31 (mirrors honoured).
    uint8_t oam(int i) const;
    void setOam(int i, uint8_t v);
    void setOamAddr(uint8_t a);       // OAMADDR ($2003) register
    uint8_t palette(int i) const;
    void setPalette(int i, uint8_t v);
    // PPU I/O open-bus latch decay (~600 ms on hardware; the netlist never
    // decays). On by default.
    void setIoDecay(bool on);
    void setBusPrev(uint8_t v);       // (tests: the CPU bus value left by the last cycle)
    struct Debug {
        uint16_t v, t; uint8_t x; bool w;
        uint8_t oamAddr, oam2Addr, oamBus;
        bool vbl, spr0, ovf, resetFlag;
        uint8_t ioLatch, readBuf, ctrl, mask;
        int phase;                    // 0..3, 0 = master clock where the dot counter advanced
        uint64_t ticks;               // master clocks simulated since powerOn (includes run-ahead)
        bool busRewrite;              // inside a ppuBusWrite() that repeats the current /WR pulse
        bool hiAddrOnly;              // inside a ppuBusAddress() for a PA8-13 change without ALE
        uint8_t palPtr;               // palette pointer latch (pixel pipeline)
        uint16_t bgLo, bgHi;          // background pattern shifters
    };
    Debug debug() const;

    struct Impl;
private:
    Impl* d_;
    int lead_ = kPowerOnLead;
    bool resetWired_ = true;
    int region_ = 0;
};

} // namespace fast
