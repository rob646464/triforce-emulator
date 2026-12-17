// RP2A03G APU (pulse x2, triangle, noise, DMC, frame counter). Internal to
// the 2A03; driven by Cpu2A03 once per CPU cycle.
//
// Cycle conventions: tick() is called at the end of every CPU cycle, after
// that cycle's bus access. `cycle_` counts CPU cycles since power on; the APU
// clock phase is (cycle_ & 1): phase 1 cycles are the ones on which the
// APU's own clock (apu_clk1 in the netlist) is high — see apu.cpp.
#pragma once
#include <cstdint>

namespace fast {

class Apu {
public:
    void powerOn();
    void reset();
    // 2A07 (PAL): its own noise and DMC rates and frame counter steps.
    void setPal(bool pal);

    // Register access ($4000-$4017 index 0x00-0x17) during the current cycle.
    void write(uint8_t reg, uint8_t v);
    uint8_t read4015();          // value driven on the internal bus (bit 5 undriven)
    uint8_t peek4015() const;    // same without side effects

    void tick() {                // end of CPU cycle
        // Between frame-counter steps and with no delayed action pending only
        // the channel timers run; everything else goes through tickFull().
        if (pending_ || frameCnt_ + 1 >= nextStep_) tickFull(); else tickTimers();
    }
    bool irq() const { return frameIrq_ || dmcIrq_; }
    float output() const {       // 0..~1 nonlinear mix
        if (levelDirty_) { level_ = mix(); levelDirty_ = false; }
        return level_;
    }

    // ---- DMC DMA interface (the DMA unit lives in the CPU core)
    // DMA request from the DMC: set when the sample buffer is empty and bytes
    // remain. `dmcDmaReq()` is polled by the DMA unit every cycle.
    bool dmcDmaReq() const { return dmcDmaReq_; }
    bool dmcDmaIsLoad() const { return dmcDmaLoad_; }
    uint16_t dmcAddress() const { return dmcAddr_; }
    void dmcDmaDone(uint8_t v);  // get cycle completed: fill the sample buffer
    void dmcDmaCancel() { dmcDmaReq_ = false; pending_ = true; }

    uint64_t cycle() const { return cycle_; }
    bool getCycle() const;       // true if the NEXT cycle is an APU "get" cycle

    // debug/test access
    struct Debug { uint8_t len[4]; bool frameIrq, dmcIrq; uint16_t dmcBytes; uint8_t dmcOut; uint8_t out[4]; uint16_t dmcAddr; bool dmcLoadPending; };
    Debug debug() const;

private:
    struct Steps { int q1, h1, q3, irq4, end4, end5; };
    static const Steps kNtscSteps, kPalSteps;
    const Steps* st_ = &kNtscSteps;
    bool pal_ = false;
    void tickFull();
    void tickTimers();
    float mix() const;
    void touched() { pending_ = levelDirty_ = true; }   // register access: use tickFull()
    bool pending_ = true;        // delayed actions outstanding
    int nextStep_ = 0;           // next frameCnt_ value at which something may happen
    mutable bool levelDirty_ = true;   // a channel output may have changed since mix()
    mutable float level_ = 0;

    void quarterFrame();
    void halfFrame();
    void clockDmc();

    uint64_t cycle_ = 0;

    // ---- frame counter
    int frameCnt_ = 0;           // CPU cycles since the last frame counter reset
    bool mode5_ = false, irqInhibit_ = false;
    bool frameIrq_ = false;
    int f4017Delay_ = 0;         // pending $4017 write: cycles until the reset
    uint8_t f4017Val_ = 0;
    bool frameIrqReadClear_ = false; // $4015 read this cycle
    int frameIrqSet_ = 0;        // ticks left setting the frame IRQ flag
    int frameIrqReadWin_ = 0;    // $4015 bit 6 forced (step 4 phase)
    bool frameStatusLatch_ = false;
    bool frameIrqVisible() const { return frameIrq_ || frameIrqReadWin_; }

    // ---- length counter helpers
    struct Len {
        uint8_t count = 0;
        bool halt = false, haltNext = false;
        bool enabled = false;
        bool reloadPending = false; uint8_t reloadVal = 0;
    };

    struct Envelope {
        bool start = false, loop = false, constant = false;
        uint8_t period = 0, divider = 0, decay = 0;
        void clock();
        uint8_t volume() const { return constant ? period : decay; }
    };

    struct Pulse {
        Len len; Envelope env;
        uint8_t duty = 0, seq = 0;
        uint16_t period = 0, timer = 0;
        bool sweepEn = false, sweepNeg = false, sweepReload = false;
        uint8_t sweepPeriod = 0, sweepShift = 0, sweepDiv = 0;
        int ones = 0;            // 1 for pulse 1 (one's complement negate)
        uint16_t target() const;
        bool muted() const;
        uint8_t out() const;
    } sq_[2];

    struct Triangle {
        Len len;
        bool control = false, linReload = false;
        uint8_t linPeriod = 0, linCount = 0;
        uint16_t period = 0, timer = 0;
        uint8_t seq = 0;
        uint8_t out() const;
    } tri_;

    struct Noise {
        Len len; Envelope env;
        bool mode = false;
        uint16_t period = 4, timer = 0;
        uint16_t lfsr = 1;
        uint8_t out() const;
    } noi_;

    // ---- DMC
    bool dmcIrqEn_ = false, dmcLoop_ = false;
    uint16_t dmcPeriod_ = 428, dmcTimer_ = 0;
    uint8_t dmcOut_ = 0;
    uint16_t dmcStartAddr_ = 0xC000, dmcStartLen_ = 1;
    uint16_t dmcAddr_ = 0xC000, dmcBytes_ = 0;
    uint8_t dmcShift_ = 0, dmcBits_ = 8;
    bool dmcSilence_ = true;
    uint8_t dmcBuf_ = 0; bool dmcBufFull_ = false;
    bool dmcIrq_ = false;
    bool dmcDmaReq_ = false, dmcDmaLoad_ = false;
    int dmcEnableDelay_ = 0, dmcDisableDelay_ = 0;
    void dmcStart();
    void dmcAdvance();
    int dmcUpdateDelay_ = 0;
    int dmcAddrLoad_ = 0;
    bool dmcAddrReloadPending_ = false;
    int dmcEndGrace_ = 0;        // ticks the DMA unit still sees an ended sample

    void lenWrite(Len& l, uint8_t idx);
    void lenTick(Len& l);
    bool halfClockNow_ = false;
};

} // namespace fast
