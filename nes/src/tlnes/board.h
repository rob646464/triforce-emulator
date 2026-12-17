// Transistor-level NES: the RP2A03G and RP2C02G are simulated switch-by-switch
// from their die netlists; the board glue (74LS139 decoder, 74LS373 address
// latch, 6116 SRAMs, CD4021 controller shift registers, 74HC368 buffers, NROM
// cartridge) is modelled at the pin level, re-resolved every master-clock
// half period until the whole board is stable.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../switch/chip.h"
#include "../common/cart.h"
#include "../common/trace.h"

namespace tl {

using common::CpuCycleTrace;

class Board {
public:
    bool init(const std::string& dataDir, std::string* err);
    void insert(const common::Cart* cart) { cart_ = cart; }
    // alignment: number of extra master clocks the CPU divider runs before the
    // PPU's at power on (0..11) — the CPU/PPU clock alignment lottery.
    void powerOn(int alignment = 0);
    void setReset(bool asserted);

    void masterHalfStep();          // one half period of the 21.477 MHz clock
    void runCpuCycles(uint64_t n);  // convenience
    bool runFrame();                // until the PPU starts a new frame

    // Controllers: bit0=A,1=B,2=Select,3=Start,4=Up,5=Down,6=Left,7=Right
    void setPad(int port, uint8_t buttons) { pads_[port & 1] = buttons; }

    const uint8_t* ram() const { return ram_.data(); }
    const uint16_t* frame() const { return fb_.data(); } // 256x240, 6-bit color | emphasis<<6
    uint64_t cpuCycles() const { return cpuCycles_; }
    uint64_t frames() const { return frames_; }
    uint64_t masterHalfSteps() const { return halfSteps_; }

    std::function<void(const CpuCycleTrace&)> onCpuCycle;
    // Called with (x, y, pixel) when the PPU outputs a visible dot.
    std::function<void(int, int, uint16_t)> onPixel;

    sw::Chip cpu, ppu;

    bool saveState(const std::string& path) const;
    bool loadState(const std::string& path);
    uint64_t stateHash() const;

    // Switch-level artifact work-arounds for the 2C02 (same as the PPU
    // validation harness tests/ppu_net.h that the fast core was checked
    // against). On by default; counters for diagnostics.
    bool oamGuard = true, sprAddrGuard = true;
    uint64_t sprAddrFixes = 0;
    // PPU I/O open-bus latch decay (~600 ms on hardware; switch-level charge
    // never leaks, so the board discharges bits not refreshed for that long).
    bool ioDecay = true;
    // 2A03: DMC address register glitch when a DMC fetch follows an OAM DMA
    // put to $2004 (see Board::masterHalfStep). On by default.
    bool pcmAddrGuard = true;
    uint64_t pcmAddrFixes = 0;
    // 2A03: frame IRQ flag cleared by a transient on $4017 writes (see
    // Board::masterHalfStep). On by default.
    bool frameIrqGuard = true;
    uint64_t frameIrqFixes = 0;
    // 6502 core: latch hold time on ALU inputs and A/X/Y/S (see Board::masterHalfStep).
    bool aluHoldGuard = true;
    uint64_t aluHoldFixes = 0;
    // 2A03 DMC: three switch-level artifacts around a sample fetch (see
    // Board::dmcGuardAfter). On by default.
    bool dmcGuard = true;
    uint64_t dmcLoadFixes = 0, dmcAbortFixes = 0, dmcBusFixes = 0;
    uint64_t ioDecayHalfSteps = 21477272ull * 6 / 10 * 2;

private:
    void resolve();
    void step();                 // clock edge + board resolution
    void guardBefore();
    void guardAfter();
    void dmcGuardBefore();
    void dmcGuardAfter();
    // Unnamed 2A03 nodes (Visual2A03 ids) of the DMC's DMA logic.
    static constexpr sw::NodeId kDmcFetched = 13947;   // dynamic input of the "byte fetched" stage, loaded by apu_clk1
    static constexpr sw::NodeId kDmcEmptyDyn = 13845;  // dynamic copy of the "buffer full" latch, loaded by apu_clk1
    static constexpr sw::NodeId kDmcFull = 13874;      // "buffer full" latch
    static constexpr sw::NodeId kDmcReqSet = 14005;    // sets the DMA request latch (high: channel enabled, buffer empty)
    static constexpr sw::NodeId kDmcReq = 11466;       // DMA request latch
    sw::NodeId c_apuClk1_ = 0, c_pcmLoadbuf_ = 0, c_idb_[8] = {};
    bool dmcClk1Was_ = false, dmcLoadWas_ = false, dmcDynWas_ = false, dmcFullWas_ = false;
    uint8_t dmcIdbWas_ = 0;
    struct OamCell { sw::NodeId n0, n1; };
    std::vector<std::pair<sw::NodeId, std::vector<OamCell>>> oamRows_;  // row line -> cells
    std::vector<uint8_t> rowWas_, saved_, allSaved_;
    bool w2003Step_ = false;
    sw::NodeId saNodes_[8] = {}, saLoad_ = 0, saW2003_ = 0, saClr_ = 0;
    bool loadOamTable(const std::string& path);
    void ioLatchStep();
    sw::NodeId p_iodbInt_[8] = {};
    sw::NodeId c_pcmA_[15] = {}, c_pcmNA_[15] = {}, c_pcmInc_ = 0, c_pcmInit_ = 0;
    struct HoldLatch { sw::NodeId bits[8]; sw::NodeId sel[3]; int nSel; bool selBefore; uint8_t before; };
    HoldLatch holdLatches_[6] = {};
    sw::NodeId c_frameIrq_ = 0, c_nFrameIrq_ = 0, c_frmIntmode_ = 0, c_frameIrqAck_ = 0;
    uint64_t ioRefresh_[8] = {};
    // /INT history for the /INT -> /NMI net delay (board.cpp kNmiFrom): bit k =
    // /INT low at the end of the half period k+1 before the current one. Not in
    // savestates: loadState() refills it from the current /INT level.
    uint32_t intHist_ = 0;
    void setClockPins(bool high);
    std::vector<int8_t> cpuPull_, ppuPull_;   // last pull applied by the board per pin
    uint16_t cpuAddr() const;

    const common::Cart* cart_ = nullptr;
    std::array<uint8_t, 2048> ram_{}, ciram_{};
    std::vector<uint16_t> fb_ = std::vector<uint16_t>(256 * 240);
    uint8_t cpuBus_ = 0, ppuBus_ = 0, latch373_ = 0;
    uint8_t pads_[2] = {0, 0}, shift_[2] = {0, 0};
    bool lastJoy_[2] = {true, true};
    bool clk_ = false, lastM2_ = false, traceRead_ = true;
    uint16_t traceAddr_ = 0; uint8_t traceData_ = 0;
    int lastHpos_ = -1, lastVpos_ = -1;
    uint16_t pendingPixel_ = 0;
    uint64_t cpuCycles_ = 0, frames_ = 0, halfSteps_ = 0;

    // cached node ids
    sw::NodeId c_clk_, c_res_, c_rw_, c_m2_, c_nmi_, c_irq_, c_out0_, c_joy1_, c_joy2_;
    sw::NodeId c_ab_[16], c_db_[8];
    sw::NodeId p_clk_, p_res_, p_int_, p_ce_, p_rw_, p_ale_, p_rd_, p_wr_;
    sw::NodeId p_ioab_[3], p_iodb_[8], p_ab_[14], p_pal_[6], p_emph_[3], p_hpos_[9], p_vpos_[9];
};

} // namespace tl
