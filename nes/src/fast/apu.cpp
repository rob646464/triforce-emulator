// RP2A03G APU. See apu.h. Timing calibrated against the Visual2A03 netlist
// (tests/probe_apu*.cpp, tests/lockstep_2a03.cpp).
#include "apu.h"

#include <initializer_list>

namespace fast {

namespace {
const uint8_t kLenTable[32] = {10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14,
                               12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30};
const uint8_t kDuty[4][8] = {{0, 1, 0, 0, 0, 0, 0, 0}, {0, 1, 1, 0, 0, 0, 0, 0},
                             {0, 1, 1, 1, 1, 0, 0, 0}, {1, 0, 0, 1, 1, 1, 1, 1}};
const uint8_t kTri[32] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0,
                          0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
// Periods in CPU cycles (NTSC).
const uint16_t kNoise[16] = {4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068};
const uint16_t kDmc[16] = {428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54};

// Frame counter (netlist, tests/probe_watch.cpp on frm_* nodes). R is the
// cycle whose tick resets the frame LFSR ($4017 write on a put cycle W: R =
// W+1; on a get cycle: R = W+2). Clock EFFECTS (length/envelope state
// changed at the end of that cycle's tick) happen at R+k:
// (Apu::kNtscSteps: q1 7458, h1 14914, q3 22372, irq4 29829, end4 29830; 5-step end 37282)
// 2A07 (PAL; nesdev "APU Noise", "APU DMC"). No netlist exists: the steps
// below keep the offsets measured on the 2A03 (nesdev's values + 1).
const uint16_t kNoisePal[16] = {4, 8, 14, 30, 60, 88, 118, 148, 188, 236, 354, 472, 708, 944, 1890, 3778};
const uint16_t kDmcPal[16] = {398, 354, 316, 298, 276, 236, 210, 198, 176, 148, 132, 118, 98, 78, 66, 50};
constexpr uint64_t kPowerOnPhase = 1;
// Netlist power-on state: the DMC timer LFSR first expires 1016 cycles after
// the $FFFC reset vector fetch (tests/probe_watch.cpp, pcm_load_t).
constexpr uint16_t kDmcTimerPowerOn = 510;
} // namespace

const Apu::Steps Apu::kNtscSteps = {7458, 14914, 22372, 29829, 29830, 37282};
const Apu::Steps Apu::kPalSteps = {8314, 16628, 24940, 33253, 33254, 41566};

void Apu::setPal(bool pal) {
    pal_ = pal;
    st_ = pal ? &kPalSteps : &kNtscSteps;
    noi_.period = (pal ? kNoisePal : kNoise)[0];
    dmcPeriod_ = (pal ? kDmcPal : kDmc)[0];
    touched();
}

// ------------------------------------------------------------ helpers
void Apu::Envelope::clock() {
    if (start) { start = false; decay = 15; divider = period; return; }
    if (divider) { divider--; return; }
    divider = period;
    if (decay) decay--;
    else if (loop) decay = 15;
}

uint16_t Apu::Pulse::target() const {
    uint16_t delta = period >> sweepShift;
    if (sweepNeg) return uint16_t(period - delta - ones);
    return uint16_t(period + delta);
}
bool Apu::Pulse::muted() const { return period < 8 || (!sweepNeg && target() > 0x7FF); }
uint8_t Apu::Pulse::out() const {
    if (!len.count || muted() || !kDuty[duty][seq]) return 0;
    return env.volume();
}
uint8_t Apu::Triangle::out() const { return kTri[seq]; }
uint8_t Apu::Noise::out() const {
    if (!len.count || (lfsr & 1)) return 0;
    return env.volume();
}

void Apu::lenWrite(Len& l, uint8_t idx) {
    if (!l.enabled) return;
    l.reloadPending = true;
    l.reloadVal = kLenTable[idx];
}

// ------------------------------------------------------------ power/reset
void Apu::powerOn() {
    *this = Apu();
    noi_.lfsr = 1;
    noi_.period = kNoise[0];
    dmcPeriod_ = kDmc[0];
    dmcTimer_ = kDmcTimerPowerOn;
    dmcAddr_ = 0x8000;           // netlist power-on: current address register 0
    sq_[0].ones = 1;
    dmcBits_ = 8;
    dmcSilence_ = true;
    frameCnt_ = 0;   // the power-on frame reset happens on the tick before cycle 0
    // APU clock phase at power on, relative to the CPU reset sequence
    // (netlist: the first opcode fetch after reset is an APU get cycle when
    // the reset sequence starts on cycle_ = 1). See tests/probe_reset.cpp.
    cycle_ = kPowerOnPhase;
}

void Apu::reset() {
    touched();
    // Reset: channels disabled ($4015 = 0), frame IRQ cleared, frame counter
    // restarted with the previous mode (as if $4017 was rewritten), DMC
    // output level preserved except bit 0 (cleared by the reset logic).
    for (auto* l : {&sq_[0].len, &sq_[1].len, &tri_.len, &noi_.len}) { l->enabled = false; l->count = 0; l->reloadPending = false; }
    dmcBytes_ = 0;
    dmcIrq_ = false;
    frameIrq_ = false;
    dmcDmaReq_ = false;
    dmcOut_ &= 1;
    f4017Val_ = uint8_t((mode5_ ? 0x80 : 0) | (irqInhibit_ ? 0x40 : 0));
    f4017Delay_ = 0;
    frameCnt_ = 0;
}

// ------------------------------------------------------------ registers
void Apu::write(uint8_t reg, uint8_t v) {
    touched();
    switch (reg) {
    case 0x00: case 0x04: {
        Pulse& p = sq_[reg >> 2];
        p.duty = v >> 6;
        p.len.haltNext = v & 0x20;
        p.env.loop = v & 0x20;
        p.env.constant = v & 0x10;
        p.env.period = v & 0x0F;
        break;
    }
    case 0x01: case 0x05: {
        Pulse& p = sq_[reg >> 2];
        p.sweepEn = v & 0x80;
        p.sweepPeriod = (v >> 4) & 7;
        p.sweepNeg = v & 0x08;
        p.sweepShift = v & 7;
        p.sweepReload = true;
        break;
    }
    case 0x02: case 0x06: {
        Pulse& p = sq_[reg >> 2];
        p.period = uint16_t((p.period & 0x700) | v);
        break;
    }
    case 0x03: case 0x07: {
        Pulse& p = sq_[reg >> 2];
        p.period = uint16_t((p.period & 0xFF) | ((v & 7) << 8));
        lenWrite(p.len, v >> 3);
        p.seq = 0;
        p.env.start = true;
        break;
    }
    case 0x08:
        tri_.control = v & 0x80;
        tri_.len.haltNext = v & 0x80;
        tri_.linPeriod = v & 0x7F;
        break;
    case 0x0A: tri_.period = uint16_t((tri_.period & 0x700) | v); break;
    case 0x0B:
        tri_.period = uint16_t((tri_.period & 0xFF) | ((v & 7) << 8));
        lenWrite(tri_.len, v >> 3);
        tri_.linReload = true;
        break;
    case 0x0C:
        noi_.len.haltNext = v & 0x20;
        noi_.env.loop = v & 0x20;
        noi_.env.constant = v & 0x10;
        noi_.env.period = v & 0x0F;
        break;
    case 0x0E:
        noi_.mode = v & 0x80;
        noi_.period = (pal_ ? kNoisePal : kNoise)[v & 0x0F];
        break;
    case 0x0F:
        lenWrite(noi_.len, v >> 3);
        noi_.env.start = true;
        break;
    case 0x10:
        dmcIrqEn_ = v & 0x80;
        dmcLoop_ = v & 0x40;
        dmcPeriod_ = (pal_ ? kDmcPal : kDmc)[v & 0x0F];
        if (!dmcIrqEn_) dmcIrq_ = false;
        break;
    case 0x11: dmcOut_ = v & 0x7F; break;
    case 0x12: dmcStartAddr_ = uint16_t(0xC000 | (v << 6)); break;
    case 0x13: dmcStartLen_ = uint16_t((v << 4) | 1); break;
    case 0x15: {
        Len* ls[4] = {&sq_[0].len, &sq_[1].len, &tri_.len, &noi_.len};
        for (int i = 0; i < 4; i++) {
            ls[i]->enabled = (v >> i) & 1;
            if (!ls[i]->enabled) { ls[i]->count = 0; ls[i]->reloadPending = false; }
        }
        dmcIrq_ = false;
        if (v & 0x10) {
            if (!dmcBytes_) {
                // Sample restart: the active flag/length now, the address
                // register loads on the next tick (netlist pcm_init_addr_and_ctr).
                dmcBytes_ = 1;          // active; counter loads with the address
                dmcAddrLoad_ = getCycle() ? 3 : 2;   // on the next APU clock edge
                // Load DMA: requested after the $4015 write settles (3 or 4
                // CPU cycles depending on the APU phase).
                // The DMA unit sees the enable only then: a buffer that empties
                // meanwhile requests its DMA when the delay expires
                // (netlist; AccuracyCoin DMC tests L/M/N).
                dmcEnableDelay_ = getCycle() ? 4 : 3;
            }
            dmcDisableDelay_ = 0;
        } else {
            dmcEnableDelay_ = 0;
            // The active flag ($4015 bit 4, netlist pcm_en) clears during the
            // write; a pending DMA request is only dropped a little later.
            dmcBytes_ = 0;
            dmcAddrLoad_ = 0;
            dmcDisableDelay_ = getCycle() ? 4 : 3;   // AccuracyCoin Explicit DMA Abort key
        }
        break;
    }
    case 0x17:
        f4017Val_ = v;
        f4017Delay_ = getCycle() ? 3 : 2;
        irqInhibit_ = v & 0x40;
        break;
    default: break;
    }
}

uint8_t Apu::peek4015() const {
    uint8_t v = 0;
    if (sq_[0].len.count) v |= 0x01;
    if (sq_[1].len.count) v |= 0x02;
    if (tri_.len.count) v |= 0x04;
    if (noi_.len.count) v |= 0x08;
    if (dmcBytes_) v |= 0x10;
    // Bit 6 goes through a latch that is transparent during get cycles and
    // holds during put cycles (netlist: a put-cycle read right after a
    // clearing get-cycle read still returns 1; tests/probe_trace DEC $4015,X).
    if (getCycle() ? frameIrqVisible() : frameStatusLatch_) v |= 0x40;
    if (dmcIrq_) v |= 0x80;
    return v;
}

uint8_t Apu::read4015() {
    uint8_t v = peek4015();
    frameIrqReadClear_ = true;
    pending_ = true;
    return v;
}

bool Apu::getCycle() const { return (cycle_ & 1) == 0; }

void Apu::dmcStart() {
    dmcAddr_ = dmcStartAddr_;
    dmcBytes_ = dmcStartLen_;
}

void Apu::dmcDmaDone(uint8_t v) {
    pending_ = true;
    dmcDmaReq_ = false;
    dmcBuf_ = v;
    dmcBufFull_ = true;
    // Bytes-remaining / end of sample / IRQ: visible to the very next CPU
    // cycle, as on hardware (AccuracyCoin "Delta Modulation Channel" I and
    // "Interrupt Flag Latency" 8). The bare netlist simulation is 2 cycles
    // late here because of a pcm_loadbuf / apu_clk1 race, which the TL board
    // corrects (Board::dmcGuardAfter). The address register (internal only) is updated on the
    // netlist's schedule, 2 cycles later.
    dmcAddrReloadPending_ = false;
    if (dmcBytes_ > 1) dmcBytes_--;
    else if (dmcBytes_ == 1) {
        dmcAddrReloadPending_ = true;      // netlist pcm_init_addr_and_ctr
        if (dmcLoop_) dmcBytes_ = dmcStartLen_;
        else {
            dmcBytes_ = 0;
            if (dmcIrqEn_) dmcIrq_ = true;
            // Implicit abort: the DMA unit still sees the sample as active on
            // the next APU edge (G+2), so an output-cycle start there still
            // raises a reload request, which is withdrawn one cycle later: a
            // 1-cycle DMA if the CPU was halted, none if that cycle was a
            // write (AccuracyCoin "Implicit DMA Abort" answer keys).
            dmcEndGrace_ = 3;
        }
    }
    dmcUpdateDelay_ = 2;   // called after the get cycle's own tick
}

void Apu::dmcAdvance() {
    if (dmcAddrReloadPending_) dmcAddr_ = dmcStartAddr_;
    else dmcAddr_ = uint16_t(dmcAddr_ == 0xFFFF ? 0x8000 : dmcAddr_ + 1);
    dmcAddrReloadPending_ = false;
}

void Apu::clockDmc() {
    if (!dmcSilence_) {
        if (dmcShift_ & 1) { if (dmcOut_ <= 125) dmcOut_ += 2; }
        else { if (dmcOut_ >= 2) dmcOut_ -= 2; }
    }
    dmcShift_ >>= 1;
    if (--dmcBits_ == 0) {
        dmcBits_ = 8;
        if (dmcBufFull_) {
            dmcSilence_ = false;
            dmcShift_ = dmcBuf_;
            dmcBufFull_ = false;
            // A disable only stops reload requests once its delay expires.
            if ((dmcBytes_ || dmcDisableDelay_ || dmcEndGrace_) && !dmcEnableDelay_) { dmcDmaReq_ = true; dmcDmaLoad_ = false; }
        } else {
            dmcSilence_ = true;
        }
    }
}

void Apu::quarterFrame() {
    sq_[0].env.clock();
    sq_[1].env.clock();
    noi_.env.clock();
    if (tri_.linReload) tri_.linCount = tri_.linPeriod;
    else if (tri_.linCount) tri_.linCount--;
    if (!tri_.control) tri_.linReload = false;
}

void Apu::halfFrame() {
    for (Len* l : {&sq_[0].len, &sq_[1].len, &tri_.len, &noi_.len})
        if (l->count && !l->halt) l->count--;
    for (Pulse& p : sq_) {
        if (!p.sweepDiv && p.sweepEn && p.sweepShift && !p.muted()) p.period = p.target();
        if (!p.sweepDiv || p.sweepReload) { p.sweepDiv = p.sweepPeriod; p.sweepReload = false; }
        else p.sweepDiv--;
    }
}

// ------------------------------------------------------------ per cycle
void Apu::tickFull() {
    levelDirty_ = true;
    const bool apuEdge = (cycle_ & 1) == 0;   // APU clock tick at the end of get cycles
    if (apuEdge) frameStatusLatch_ = frameIrqVisible();

    // ---- frame counter
    bool q = false, h = false;
    frameCnt_++;
    if (frameCnt_ == st_->q1 || frameCnt_ == st_->q3) q = true;
    else if (frameCnt_ == st_->h1) q = h = true;
    else if (!mode5_ && frameCnt_ == st_->irq4) {
        // Step 4 IRQ: the flag is set on 3 consecutive ticks (a $4015 read
        // cannot clear it meanwhile); reads see bit 6 during the 2 cycles of
        // the step-4 phase even when the IRQ is inhibited.
        frameIrqSet_ = 3;
        frameIrqReadWin_ = 3;
    } else if (frameCnt_ == (mode5_ ? st_->end5 : st_->end4)) {
        q = h = true;
        frameCnt_ = 0;
    }
    if (f4017Delay_ && --f4017Delay_ == 0) {
        mode5_ = f4017Val_ & 0x80;
        frameCnt_ = 0;
        if (mode5_) q = h = true;
    }
    if (frameIrqReadWin_) frameIrqReadWin_--;
    if (frameIrqReadClear_) { frameIrq_ = false; frameIrqReadClear_ = false; }
    if (frameIrqSet_) { frameIrqSet_--; if (!irqInhibit_) frameIrq_ = true; }
    if (irqInhibit_) frameIrq_ = false;
    if (q) quarterFrame();
    if (h) halfFrame();

    // ---- length counter reload / halt latch (after the frame clock)
    for (Len* l : {&sq_[0].len, &sq_[1].len, &tri_.len, &noi_.len}) {
        if (l->reloadPending) {
            if (!(h && l->count)) l->count = l->reloadVal;
            l->reloadPending = false;
        }
        l->halt = l->haltNext;
    }

    // ---- channel timers
    if (apuEdge) {
        for (Pulse& p : sq_) {
            if (p.timer == 0) { p.timer = p.period; p.seq = (p.seq + 7) & 7; }
            else p.timer--;
        }
        if (noi_.timer == 0) {
            noi_.timer = uint16_t(noi_.period / 2 - 1);
            uint16_t fb = (noi_.lfsr ^ (noi_.lfsr >> (noi_.mode ? 6 : 1))) & 1;
            noi_.lfsr = uint16_t((noi_.lfsr >> 1) | (fb << 14));
        } else noi_.timer--;
        if (dmcTimer_ == 0) { dmcTimer_ = uint16_t(dmcPeriod_ / 2 - 1); clockDmc(); }
        else dmcTimer_--;
    }
    if (tri_.timer == 0) {
        tri_.timer = tri_.period;
        if (tri_.len.count && tri_.linCount) tri_.seq = (tri_.seq + 1) & 31;
    } else tri_.timer--;

    if (dmcEndGrace_ && --dmcEndGrace_ == 0 && !dmcBytes_ && !dmcDisableDelay_ && !dmcEnableDelay_)
        dmcDmaReq_ = false;   // implicit abort
    if (dmcAddrLoad_ && --dmcAddrLoad_ == 0) { dmcAddr_ = dmcStartAddr_; if (dmcBytes_) dmcBytes_ = dmcStartLen_; }
    if (dmcUpdateDelay_ && --dmcUpdateDelay_ == 0) dmcAdvance();

    // ---- DMC enable/disable delays
    if (dmcEnableDelay_ && --dmcEnableDelay_ == 0) {
        if (!dmcBufFull_ && dmcBytes_) { dmcDmaReq_ = true; dmcDmaLoad_ = true; }
    }
    if (dmcDisableDelay_ && --dmcDisableDelay_ == 0) {
        dmcDmaReq_ = false;
    }

    cycle_++;

    pending_ = f4017Delay_ || frameIrqReadWin_ || frameIrqReadClear_ || frameIrqSet_ || dmcEndGrace_ || dmcAddrLoad_ ||
               dmcUpdateDelay_ || dmcEnableDelay_ || dmcDisableDelay_;
    for (const Len* l : {&sq_[0].len, &sq_[1].len, &tri_.len, &noi_.len}) pending_ |= l->reloadPending || l->halt != l->haltNext;
    nextStep_ = st_->end5;
    for (int s : {st_->end4, st_->irq4, st_->q3, st_->h1, st_->q1}) if (s > frameCnt_) nextStep_ = s;
}

// tickFull() with nothing pending and no frame-counter step.
void Apu::tickTimers() {
    frameCnt_++;
    if ((cycle_ & 1) == 0) {
        frameStatusLatch_ = frameIrqVisible();
        for (Pulse& p : sq_) {
            if (p.timer == 0) { p.timer = p.period; p.seq = (p.seq + 7) & 7; levelDirty_ = true; }
            else p.timer--;
        }
        if (noi_.timer == 0) {
            noi_.timer = uint16_t(noi_.period / 2 - 1);
            uint16_t fb = (noi_.lfsr ^ (noi_.lfsr >> (noi_.mode ? 6 : 1))) & 1;
            noi_.lfsr = uint16_t((noi_.lfsr >> 1) | (fb << 14));
            levelDirty_ = true;
        } else noi_.timer--;
        if (dmcTimer_ == 0) { dmcTimer_ = uint16_t(dmcPeriod_ / 2 - 1); clockDmc(); levelDirty_ = true; }
        else dmcTimer_--;
    }
    if (tri_.timer == 0) {
        tri_.timer = tri_.period;
        if (tri_.len.count && tri_.linCount) { tri_.seq = (tri_.seq + 1) & 31; levelDirty_ = true; }
    } else tri_.timer--;
    cycle_++;
}

float Apu::mix() const {
    // Standard nonlinear DAC approximation (NESdev wiki "APU Mixer").
    float p = float(sq_[0].out() + sq_[1].out());
    float pulse = p ? 95.88f / (8128.0f / p + 100.0f) : 0.0f;
    float t = tri_.out() / 8227.0f + noi_.out() / 12241.0f + dmcOut_ / 22638.0f;
    float tnd = t > 0 ? 159.79f / (1.0f / t + 100.0f) : 0.0f;
    return pulse + tnd;
}

Apu::Debug Apu::debug() const {
    Debug d{};
    d.len[0] = sq_[0].len.count; d.len[1] = sq_[1].len.count; d.len[2] = tri_.len.count; d.len[3] = noi_.len.count;
    d.frameIrq = frameIrq_; d.dmcIrq = dmcIrq_; d.dmcBytes = dmcBytes_; d.dmcOut = dmcOut_; d.dmcAddr = dmcAddr_; d.dmcLoadPending = dmcAddrLoad_ != 0;
    d.out[0] = sq_[0].out(); d.out[1] = sq_[1].out(); d.out[2] = tri_.out(); d.out[3] = noi_.out();
    return d;
}

} // namespace fast
