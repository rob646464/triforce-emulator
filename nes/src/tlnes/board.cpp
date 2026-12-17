#include "board.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

namespace tl {

using sw::NodeId;

// ---- /INT -> /NMI net delay -------------------------------------------------
// The 2C02's /INT is open drain, tied to the 2A03's /NMI and a pull-up resistor.
// The zero-delay switch simulation hands a change of /INT to the 2A03 in the
// same settle; on the board the net (PPU output driver, trace capacitance,
// 2A03 input pad) lags: ~2 master clocks on assertion, and one more on release
// because only the pull-up recharges the net (RC rise). Values and the
// hardware evidence behind them: see kNmiAssertDelay in src/fast/nes.cpp
// (same model, the two must agree for tools/lockstep).
// In master half periods: the 2A03's /NMI pin is low iff /INT was low at the
// end of any of the half periods 4..6 before the current one (history bits
// kNmiFrom..kNmiTo), i.e. assertion seen 2 master clocks late, release 3.
static constexpr int kNmiFrom = 2 * 2 - 1, kNmiTo = 2 * 3 - 1;
static constexpr uint32_t kNmiMask = ((2u << (kNmiTo - kNmiFrom)) - 1) << kNmiFrom;
bool Board::init(const std::string& dataDir, std::string* err) {
    if (!cpu.load(dataDir + "/2a03.net", err)) return false;
    if (!ppu.load(dataDir + "/2c02.net", err)) return false;
    c_clk_ = cpu.node("clk_in"); c_res_ = cpu.node("res"); c_rw_ = cpu.node("rw"); c_m2_ = cpu.node("phi2");
    c_nmi_ = cpu.node("nmi"); c_irq_ = cpu.node("irq"); c_out0_ = cpu.node("out0");
    c_joy1_ = cpu.node("joy1"); c_joy2_ = cpu.node("joy2");
    for (int i = 0; i < 16; i++) c_ab_[i] = cpu.node("ab" + std::to_string(i));
    for (int i = 0; i < 8; i++) c_db_[i] = cpu.node("db" + std::to_string(i));
    p_clk_ = ppu.node("clk0"); p_res_ = ppu.node("res"); p_int_ = ppu.node("int"); p_ce_ = ppu.node("io_ce");
    p_rw_ = ppu.node("io_rw"); p_ale_ = ppu.node("ale"); p_rd_ = ppu.node("rd"); p_wr_ = ppu.node("wr");
    for (int i = 0; i < 3; i++) p_ioab_[i] = ppu.node("io_ab" + std::to_string(i));
    for (int i = 0; i < 8; i++) p_iodb_[i] = ppu.node("io_db" + std::to_string(i));
    for (int i = 0; i < 14; i++) p_ab_[i] = ppu.node("ab" + std::to_string(i));
    for (int i = 0; i < 6; i++) p_pal_[i] = ppu.node("+++pal_d" + std::to_string(i) + "_out");
    for (int i = 0; i < 3; i++) p_emph_[i] = ppu.node("/emph" + std::to_string(i) + "_out");
    for (int i = 0; i < 9; i++) { p_hpos_[i] = ppu.node("hpos" + std::to_string(i)); p_vpos_[i] = ppu.node("vpos" + std::to_string(i)); }
    for (int i = 0; i < 8; i++) p_iodbInt_[i] = ppu.node("_io_db" + std::to_string(i));
    for (int i = 0; i < 15; i++) { c_pcmA_[i] = cpu.node("pcm_a" + std::to_string(i)); c_pcmNA_[i] = cpu.node("pcm_/a" + std::to_string(i)); }
    c_pcmInc_ = cpu.node("pcm_inc_addr_dec_ctr"); c_pcmInit_ = cpu.node("pcm_init_addr_and_ctr");
    {
        // {latch bit prefix, pass-gate selects that load it}
        struct { const char* bits; const char* sel[3]; } defs[6] = {
            {"alua", {"dpc11_SBADD", "dpc12_0ADD"}}, {"alub", {"dpc9_DBADD", "dpc8_nDBADD", "dpc10_ADLADD"}},
            {"a", {"dpc23_SBAC"}}, {"x", {"dpc3_SBX"}}, {"y", {"dpc1_SBY"}}, {"s", {"dpc6_SBS", "dpc7_SS"}}};
        for (int k = 0; k < 6; k++) {
            HoldLatch& h = holdLatches_[k];
            for (int i = 0; i < 8; i++) h.bits[i] = cpu.node(defs[k].bits + std::to_string(i));
            h.nSel = 0;
            for (const char* n : defs[k].sel) if (n) h.sel[h.nSel++] = cpu.node(n);
        }
    }
    c_frameIrq_ = cpu.node("frame_irq"); c_nFrameIrq_ = cpu.node("/frame_irq");
    c_frmIntmode_ = cpu.node("frm_intmode"); c_frameIrqAck_ = cpu.node("ack_frame_irq_r4015");
    c_apuClk1_ = cpu.node("apu_clk1"); c_pcmLoadbuf_ = cpu.node("pcm_loadbuf");
    for (int i = 0; i < 8; i++) c_idb_[i] = cpu.node("_db" + std::to_string(i));
    for (int i = 0; i < 8; i++) saNodes_[i] = ppu.node("spr_addr" + std::to_string(i));
    saLoad_ = ppu.node("spr_addr_load_next_value"); saW2003_ = ppu.node("write_2003_reg");
    saClr_ = ppu.node("++hpos_eq_256_to_319_and_rendering");
    if (!loadOamTable(dataDir + "/2c02_oam.txt")) {
        fprintf(stderr, "tl::Board: %s/2c02_oam.txt missing, OAM guard disabled\n", dataDir.c_str());
        oamGuard = false;
    }
    return true;
}

// OAM cell table: 288 bytes x 8 bits of (n0, n1) node pairs (Visual2C02 sprtable.js).
// Each cell is grouped under the row line that gates its pass transistors.
bool Board::loadOamTable(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    std::map<sw::NodeId, std::vector<OamCell>> m;
    std::string line;
    int read = 0;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        for (int b = 0; b < 8; b++) {
            long n0, n1;
            if (!(ss >> n0 >> n1)) return false;
            if (n0 < 0 || n1 < 0) continue;
            sw::NodeId row = ppu.firstPassGate(sw::NodeId(n0));
            if (row == UINT32_MAX) continue;
            m[row].push_back({sw::NodeId(n0), sw::NodeId(n1)});
        }
        read++;
    }
    if (read != 288) return false;
    oamRows_.assign(m.begin(), m.end());
    return true;
}

// ---- 2C02 switch-level artifact work-arounds ------------------------------
// These mirror tests/ppu_net.h, the harness the fast core's PPU was validated
// against; without them the board loses every OAM write.
//  * OAM row deselect: the bit-line equalize/precharge transistors turn on
//    (pclk0) before the selected row line has gone low in the zero-delay
//    simulation, shorting the row's 4T cells to both rails. Real silicon
//    deselects first, so cells of a row that goes from selected to deselected
//    in a step keep the value they had before the step.
//  * $2003 write: spr_addr follows the CPU data bit by bit, the row decoder
//    sweeps through intermediate rows and the bit lines get written into
//    them; rows selected neither before nor after such a step are restored.
//  * spr_addr hazard: the bit 4-7 incrementer glitches when the increment
//    mode changes at the start of pclk0, flipping a spr_addr bit; any
//    spr_addr change in a step where neither load_next, $2003 nor the
//    dot 256-319 clear is active is undone.
// PPU I/O latch decay. The 2C02 keeps the last value of its internal CPU data
// bus (_io_db0-7) as charge; on hardware a bit set to 1 decays to 0 after
// roughly 600 ms unless refreshed by a write or by a register read that drives
// it (fast core: Ppu2C02 ioSet/ioDecayStep, same constant). The switch-level
// simulation never leaks charge, so the board does it.
void Board::ioLatchStep() {
    if (ppuPull_[p_ce_] == 0) {                 // CPU access to the PPU in progress
        const bool cpuWrite = ppuPull_[p_rw_] == 0;
        for (int b = 0; b < 8; b++) {
            sw::NodeId n = p_iodbInt_[b];
            if (!ppu.isHigh(n)) continue;
            if (cpuWrite || ppu.drivenValue(n) >= 0) ioRefresh_[b] = halfSteps_;
        }
    }
    if ((halfSteps_ & 1023) != 0) return;
    for (int b = 0; b < 8; b++) {
        sw::NodeId n = p_iodbInt_[b];
        if (ppu.isHigh(n) && halfSteps_ - ioRefresh_[b] > ioDecayHalfSteps && ppu.drivenValue(n) < 0) {
            ppu.setLow(n);
            ppu.setFloat(n);   // _io_db nodes have no pull-up of their own
        }
    }
}

void Board::guardBefore() {
    if (!oamGuard || oamRows_.empty()) return;
    // CPU-side pins as last applied by the board ($2003 write in progress?)
    const bool ceLow = ppuPull_[p_ce_] == 0, wr = ppuPull_[p_rw_] == 0;
    const bool a3 = ppuPull_[p_ioab_[0]] == 1 && ppuPull_[p_ioab_[1]] == 1 && ppuPull_[p_ioab_[2]] == 0;
    w2003Step_ = ceLow && wr && a3;
    if (w2003Step_) {
        allSaved_.clear();
        for (auto& r : oamRows_) for (auto& cl : r.second) allSaved_.push_back(ppu.isHigh(cl.n1));
    }
    rowWas_.resize(oamRows_.size());
    saved_.clear();
    for (size_t r = 0; r < oamRows_.size(); r++) {
        rowWas_[r] = ppu.isHigh(oamRows_[r].first);
        if (rowWas_[r]) for (auto& cl : oamRows_[r].second) saved_.push_back(ppu.isHigh(cl.n1));
    }
}

void Board::guardAfter() {
    if (!oamGuard || oamRows_.empty()) return;
    auto setCell = [&](const OamCell& cl, bool v) { ppu.forceState(cl.n1, v); ppu.forceState(cl.n0, !v); };
    if (w2003Step_) {
        size_t ai = 0;
        for (size_t r = 0; r < oamRows_.size(); r++) {
            bool now = ppu.isHigh(oamRows_[r].first);
            for (auto& cl : oamRows_[r].second) {
                bool v = allSaved_[ai++];
                if (!rowWas_[r] && !now && ppu.isHigh(cl.n1) != v) setCell(cl, v);
            }
        }
    }
    size_t si = 0;
    for (size_t r = 0; r < oamRows_.size(); r++) {
        if (!rowWas_[r]) continue;
        bool now = ppu.isHigh(oamRows_[r].first);
        for (auto& cl : oamRows_[r].second) { bool v = saved_[si++]; if (!now) setCell(cl, v); }
    }
}

// ---- 2A03 DMC switch-level artifact work-arounds ---------------------------
// Three places where the zero-delay, capacitance-free simulation of the DMC's
// DMA logic ends up in a state the real chip does not. In each case the test
// keys of AccuracyCoin (recorded on consoles) give the hardware's answer.
//  * Fetch strobe vs apu_clk1: at the start of phi2 of the DMA get cycle
//    pcm_loadbuf goes high as soon as clk1out falls, while apu_clk1 (a long,
//    heavily loaded clock line) is still falling. The "byte fetched" latch is
//    set through the closing apu_clk1 pass gate, so the next stage sees it one
//    APU cycle earlier than in the simulation, where the gate closes first:
//    length counter / end of sample / IRQ are up to date in the CPU cycle
//    after the get, not two cycles later. (Delta Modulation Channel I,
//    Interrupt Flag Latency 8.)
//  * 1-cycle DMA: on the first apu_clk1 after the buffer ran empty, the
//    dynamic copy of the "buffer full" latch still holds the old charge and is
//    connected to the new value. Modelled as a disturbance that resets the
//    DMA request latch for a moment: with the channel enabled the request is
//    set again in the same CPU cycle's phi2 and nothing is visible, but if the
//    channel was disabled meanwhile the request is gone after one halted
//    cycle. (Explicit / Implicit DMA Abort; the disturbance itself is inferred
//    from the netlist and these keys, it has not been probed on a chip.)
//  * Internal data bus vs sample buffer: when the fetch happens while $4015 is
//    decoded (CPU halted on a $4015 read, sample address low bits $15), the
//    pad drivers are off and the undriven bits of _db are connected to the
//    tiny buffer cells. The bus has by far the larger capacitance and keeps
//    its value; the simulation has no area information for the 2A03 and lets
//    any high node win. (Internal Data Bus 2.)
void Board::dmcGuardBefore() {
    dmcClk1Was_ = cpu.isHigh(c_apuClk1_);
    dmcLoadWas_ = cpu.isHigh(c_pcmLoadbuf_);
    dmcDynWas_ = cpu.isHigh(kDmcEmptyDyn);
    dmcFullWas_ = cpu.isHigh(kDmcFull);
    dmcIdbWas_ = 0;
    if (!dmcLoadWas_) for (int i = 0; i < 8; i++) dmcIdbWas_ |= uint8_t(cpu.isHigh(c_idb_[i])) << i;
}

void Board::dmcGuardAfter() {
    const bool clk1 = cpu.isHigh(c_apuClk1_);
    if (!dmcLoadWas_ && cpu.isHigh(c_pcmLoadbuf_)) {
        if (dmcClk1Was_ && !clk1 && cpu.isHigh(kDmcFetched)) {
            cpu.setLow(kDmcFetched);
            cpu.setFloat(kDmcFetched);
            dmcLoadFixes++;
        }
        for (int i = 0; i < 8; i++) {
            const bool was = (dmcIdbWas_ >> i) & 1;
            if (cpu.isHigh(c_idb_[i]) == was || cpu.drivenValue(c_idb_[i]) >= 0) continue;
            was ? cpu.setHigh(c_idb_[i]) : cpu.setLow(c_idb_[i]);
            cpu.setFloat(c_idb_[i]);
            dmcBusFixes++;
        }
    }
    if (!dmcClk1Was_ && clk1 && dmcDynWas_ && !dmcFullWas_ && !cpu.isHigh(kDmcReqSet) && cpu.isHigh(kDmcReq)) {
        cpu.setLow(kDmcReq);
        cpu.setHigh(kDmcReq);   // back to its depletion pull-up; the latch now holds it low
        dmcAbortFixes++;
    }
}

void Board::powerOn(int alignment) {
    // --- 2A03, exactly as Visual2A03 initChip() ---
    cpu.powerOn();
    cpu.setLow(c_clk_);
    for (int i = 0; i < 6; i++) { cpu.setHigh(c_clk_); cpu.setLow(c_clk_); }
    cpu.setLow(c_res_);
    cpu.setLow(cpu.node("so"));
    cpu.setLow(cpu.node("dbg"));   // TST pin grounded on the NES board
    cpu.setHigh(c_irq_); cpu.setHigh(c_nmi_);
    intHist_ = 0;
    cpu.recalcAll();
    for (int i = 0; i < 12 * 8 + alignment; i++) { cpu.setHigh(c_clk_); cpu.setLow(c_clk_); }

    // --- 2C02, exactly as Visual2C02 initChip() ---
    ppu.powerOn();
    ppu.setLow(p_res_);
    ppu.setLow(p_clk_);
    ppu.setHigh(p_ce_);
    ppu.setHigh(p_int_);
    for (int i = 0; i < 4; i++) ppu.setLow(ppu.node("ext" + std::to_string(i))); // EXT0-3 grounded on NES-001
    ppu.recalcAll();
    for (int i = 0; i < 4; i++) { ppu.setHigh(p_clk_); ppu.setLow(p_clk_); }

    cpuPull_.assign(cpu.nodeCount(), -1);
    ppuPull_.assign(ppu.nodeCount(), -1);
    ram_.fill(0);
    ciram_.fill(0);
    cpuBus_ = ppuBus_ = latch373_ = 0;
    shift_[0] = shift_[1] = 0;
    lastJoy_[0] = lastJoy_[1] = true;
    clk_ = false;
    lastM2_ = cpu.isHigh(c_m2_);
    lastHpos_ = lastVpos_ = -1;
    cpuCycles_ = frames_ = halfSteps_ = 0;
    for (auto& r : ioRefresh_) r = 0;
    // Reset is released together on both chips (NES-001 ties PPU /RST to the reset line).
    setReset(false);
}

void Board::setReset(bool asserted) {
    if (asserted) { cpu.setLow(c_res_); ppu.setLow(p_res_); }
    else { cpu.setHigh(c_res_); ppu.setHigh(p_res_); }
}

void Board::setClockPins(bool high) {
    if (high) { cpu.pullHigh(c_clk_); ppu.pullHigh(p_clk_); }
    else { cpu.pullLow(c_clk_); ppu.pullLow(p_clk_); }
}

uint16_t Board::cpuAddr() const {
    uint16_t a = 0;
    for (int i = 0; i < 16; i++) a |= uint16_t(cpu.isHigh(c_ab_[i])) << i;
    return a;
}

// Resolve all board-level nets to a fixed point after a clock edge.
void Board::resolve() {
    for (int iter = 0; iter < 16; iter++) {
        bool changed = false;
        auto setPin = [&](sw::Chip& c, NodeId n, bool high) {
            std::vector<int8_t>& ap = (&c == &cpu) ? cpuPull_ : ppuPull_;
            int8_t want = high ? 1 : 0;
            if (ap[n] == want) return;
            ap[n] = want;
            changed = true;
            high ? c.pullHigh(n) : c.pullLow(n);
        };

        // ---------------- CPU side ----------------
        const uint16_t a = cpuAddr();
        const bool rw = cpu.isHigh(c_rw_);
        const bool m2 = cpu.isHigh(c_m2_);
        // 74LS139: /ROMSEL = !(M2 & A15); second half enabled by (M2 & !A15), selects on A13/A14.
        const bool romSel = m2 && (a & 0x8000);
        const bool lowSel = m2 && !(a & 0x8000);
        const bool ramCS = lowSel && ((a >> 13) & 3) == 0;
        const bool ppuCS = lowSel && ((a >> 13) & 3) == 1;

        // PPU CPU-interface pins
        // Data hold: when a PPU access ends, /CE follows M2 through one 74LS139
        // delay, well before the address has changed, a new device has been
        // selected and the data bus has moved. So let the PPU see /CE go high
        // while R/W, A0-A2 and the data pins still have their old values.
        // Otherwise an OAM DMA put to $2004 followed by a get from $4016 stores
        // the controller port's bits (AccuracyCoin APU Register Activation 6).
        const bool ceRises = ppuPull_[p_ce_] == 0 && !ppuCS;
        setPin(ppu, p_ce_, !ppuCS);
        if (ceRises) ppu.recalc();
        setPin(ppu, p_rw_, rw);
        for (int i = 0; i < 3; i++) setPin(ppu, p_ioab_[i], (a >> i) & 1);

        // Collect drivers of the CPU data bus (wired: a driven 0 wins).
        int drvAnd = 0xFF; bool driven = false; uint8_t drvMask = 0;
        auto drive = [&](uint8_t v, uint8_t mask) { drvAnd &= v | ~mask; drvMask |= mask; driven = true; };
        if (!rw) {
            uint8_t v = 0, m = 0;
            for (int i = 0; i < 8; i++) { int d = cpu.drivenValue(c_db_[i]); if (d >= 0) { m |= 1 << i; v |= d << i; } }
            if (m) drive(v, m);
        }
        if (ppuCS && rw) {
            uint8_t v = 0, m = 0;
            for (int i = 0; i < 8; i++) { int d = ppu.drivenValue(p_iodb_[i]); if (d >= 0) { m |= 1 << i; v |= d << i; } }
            if (m) drive(v, m);
        }
        if (ramCS && rw) drive(ram_[a & 0x7FF], 0xFF);
        if (romSel && rw && cart_ && !cart_->prg.empty()) drive(cart_->prg[a & (cart_->prg.size() - 1)], 0xFF);
        // Controllers via 74HC368 (inverting buffers; 4021 outputs active-low buttons).
        const bool joy1 = cpu.isHigh(c_joy1_), joy2 = cpu.isHigh(c_joy2_);
        // Undriven bits keep their charge (open bus).
        cpuBus_ = uint8_t((cpuBus_ & ~drvMask) | (drvAnd & drvMask));
        // The 74HC368 outputs win a bus conflict on D0-D4 (a DMC DMA reading
        // ROM while the 2A03 asserts /OE: AccuracyCoin "DMC DMA Bus
        // Conflicts" answer key = D5-D7 from the sample, D0-D4 from the port).
        if (!joy1) cpuBus_ = uint8_t((cpuBus_ & 0xE0) | (shift_[0] & 1));
        if (!joy2) cpuBus_ = uint8_t((cpuBus_ & 0xE0) | (shift_[1] & 1));
        (void)driven;

        for (int i = 0; i < 8; i++) setPin(cpu, c_db_[i], (cpuBus_ >> i) & 1);
        for (int i = 0; i < 8; i++) setPin(ppu, p_iodb_[i], (cpuBus_ >> i) & 1);

        // NMI: PPU /INT is open-drain with a pull-up on the board; the net
        // delays it (see kNmiFrom above).
        setPin(cpu, c_nmi_, (intHist_ & kNmiMask) == 0);
        setPin(cpu, c_irq_, true); // NROM: nothing pulls /IRQ

        // ---------------- PPU side ----------------
        const bool ale = ppu.isHigh(p_ale_), rd = ppu.isHigh(p_rd_), wr = ppu.isHigh(p_wr_);
        uint8_t pv = 0, pm = 0;
        for (int i = 0; i < 8; i++) { int d = ppu.drivenValue(p_ab_[i]); if (d >= 0) { pm |= 1 << i; pv |= d << i; } }
        int pAnd = 0xFF; uint8_t pMask = 0;
        if (pm) { pAnd &= pv | ~pm; pMask |= pm; }
        uint16_t hi = 0;
        for (int i = 8; i < 14; i++) hi |= uint16_t(ppu.isHigh(p_ab_[i])) << i;
        // 74LS373 is transparent while ALE is high.
        uint8_t lowAddr = ale ? uint8_t((ppuBus_ & ~pMask) | (pAnd & pMask)) : latch373_;
        uint16_t pa = hi | lowAddr;
        if (!rd && cart_) {
            uint8_t v;
            if (pa & 0x2000) {
                uint16_t ci = pa & 0x3FF;
                bool a10 = cart_->mirroring == common::Mirroring::Vertical ? (pa >> 10) & 1 : (pa >> 11) & 1;
                v = ciram_[ci | (a10 << 10)];
            } else {
                v = cart_->chr.empty() ? 0 : cart_->chr[pa & (cart_->chr.size() - 1)];
            }
            pAnd &= v; pMask = 0xFF;
        }
        ppuBus_ = uint8_t((ppuBus_ & ~pMask) | (pAnd & pMask));
        if (ale) latch373_ = ppuBus_;
        for (int i = 0; i < 8; i++) setPin(ppu, p_ab_[i], (ppuBus_ >> i) & 1);

        cpu.recalc();
        ppu.recalc();
        if (!changed) break;
    }

    // Memory writes (SRAM write while /CE and /WE are active; last value sticks).
    {
        const uint16_t a = cpuAddr();
        const bool rw = cpu.isHigh(c_rw_), m2 = cpu.isHigh(c_m2_);
        if (m2 && !rw && !(a & 0x8000) && ((a >> 13) & 3) == 0) ram_[a & 0x7FF] = cpuBus_;
        if (!ppu.isHigh(p_wr_) && cart_) {
            uint16_t hi = 0;
            for (int i = 8; i < 14; i++) hi |= uint16_t(ppu.isHigh(p_ab_[i])) << i;
            uint16_t pa = hi | latch373_;
            if (pa & 0x2000) {
                bool a10 = cart_->mirroring == common::Mirroring::Vertical ? (pa >> 10) & 1 : (pa >> 11) & 1;
                ciram_[(pa & 0x3FF) | (a10 << 10)] = ppuBus_;
            } else if (cart_->chrRam) {
                const_cast<common::Cart*>(cart_)->chr[pa & (cart_->chr.size() - 1)] = ppuBus_;
            }
        }
    }

    // Controllers: CD4021 parallel-loads while OUT0 (strobe) is high, shifts
    // on the rising edge of its CLK, which is the 2A03's /OE pin for the port.
    const bool strobe = cpu.isHigh(c_out0_);
    const bool joy[2] = {cpu.isHigh(c_joy1_), cpu.isHigh(c_joy2_)};
    for (int p = 0; p < 2; p++) {
        if (!lastJoy_[p] && joy[p]) shift_[p] = uint8_t((shift_[p] >> 1) | 0x80);
        if (strobe) shift_[p] = pads_[p];
        lastJoy_[p] = joy[p];
    }
}

void Board::step() {
    clk_ = !clk_;
    setClockPins(clk_);
    cpu.recalc();
    ppu.recalc();
    resolve();
}

void Board::masterHalfStep() {
    auto saRead = [&] { uint8_t v = 0; for (int i = 0; i < 8; i++) v |= uint8_t(ppu.isHigh(saNodes_[i])) << i; return v; };
    auto saLegit = [&] { return ppu.isHigh(saLoad_) || ppu.isHigh(saW2003_) || ppu.isHigh(saClr_); };
    const bool saOn = sprAddrGuard;
    const uint8_t saBefore = saOn ? saRead() : 0;
    const bool legitBefore = saOn && saLegit();
    // 2A03 DMC address glitch (switch-level artifact): when a DMC DMA fetch
    // directly follows an OAM DMA write cycle (W $2004), the address-bus
    // drivers switch from the sprite DMA counter to pcm_a in one zero-delay
    // settle; for an instant pcm_a's storage nodes are connected to an address
    // line the sprite counter still pulls low, and they discharge (C006 ->
    // C004 here; A14 in tests/probe_dmcoam.cpp). Real 2A03s fetch the right
    // address (AccuracyCoin "DMC DMA + OAM DMA" on hardware). pcm_a may only
    // change while pcm_init_addr_and_ctr or pcm_inc_addr_dec_ctr is active;
    // any other change is undone.
    auto pcmRead = [&] { uint16_t v = 0; for (int i = 0; i < 15; i++) v |= uint16_t(cpu.isHigh(c_pcmA_[i])) << i; return v; };
    auto pcmLegit = [&] { return cpu.isHigh(c_pcmInc_) || cpu.isHigh(c_pcmInit_); };
    const uint16_t pcmBefore = pcmAddrGuard ? pcmRead() : 0;
    const bool pcmLegitBefore = pcmAddrGuard && pcmLegit();
    // 2A03 frame IRQ flag glitch (switch-level artifact): on a $4017 write
    // the w4017 strobe and the CPU's new data reach the APU in the same
    // zero-delay settle; when w4017 wins, the inhibit latch (frm_intmode)
    // briefly copies bit 6 of the stale bus value (the $40 operand byte),
    // which asynchronously clears frame_irq, and then settles to the real
    // data. Hardware keeps the flag (blargg apu_test 3-irq_flag, AccuracyCoin
    // Frame Counter IRQ test 8). The flag may only be cleared by reset, the
    // inhibit bit, or the $4015-read acknowledge; any other clear is undone.
    auto irqLegitClear = [&] { return cpu.isHigh(c_frmIntmode_) || cpu.isHigh(c_frameIrqAck_) || !cpu.isHigh(c_res_); };
    const bool irqBefore = frameIrqGuard && cpu.isHigh(c_frameIrq_);
    const bool irqLegitBefore = frameIrqGuard && irqLegitClear();
    // 6502 latch hold time (switch-level artifact). The ALU input latches
    // (alua/alub) and the A/X/Y/S registers load from the internal buses
    // through pass transistors (SBADD/0ADD, DBADD/nDBADD/ADLADD, SBAC, SBX,
    // SBY, SBS) that close on a clock edge. The same edge turns off the bus
    // drivers (DL/DB, ACSB, SSB, XSB...). In the zero-delay settle a driver
    // can release before the pass gate closes, so the latch captures the
    // bus's next value; silicon keeps the value present at the edge. Seen on
    // ANC/ASR/ARR #imm (ALU latch, AccuracyCoin page 10) and LAE $BB (A and X
    // take the post-edge bus, page 9). When every select of a latch goes off
    // in a step, the latch gets its pre-edge value back.
    auto anyOn = [&](const HoldLatch& h) { for (int i = 0; i < h.nSel; i++) if (cpu.isHigh(h.sel[i])) return true; return false; };
    auto rd8 = [&](const sw::NodeId* n) { uint8_t v = 0; for (int i = 0; i < 8; i++) v |= uint8_t(cpu.isHigh(n[i])) << i; return v; };
    if (aluHoldGuard) for (HoldLatch& h : holdLatches_) { h.selBefore = anyOn(h); h.before = h.selBefore ? rd8(h.bits) : 0; }
    guardBefore();
    if (dmcGuard) dmcGuardBefore();
    step();
    guardAfter();
    if (dmcGuard) dmcGuardAfter();
    if (aluHoldGuard) for (HoldLatch& h : holdLatches_) {
        if (!h.selBefore || anyOn(h)) continue;
        uint8_t now = rd8(h.bits);
        if (now == h.before) continue;
        aluHoldFixes++;
        for (int i = 0; i < 8; i++) if (((now ^ h.before) >> i) & 1) {
            ((h.before >> i) & 1) ? cpu.setHigh(h.bits[i]) : cpu.setLow(h.bits[i]);
            cpu.setFloat(h.bits[i]);   // storage node: no pull-up; holds via charge/recirculation
        }
    }
    if (irqBefore && !irqLegitBefore && !cpu.isHigh(c_frameIrq_) && !irqLegitClear()) {
        frameIrqFixes++;
        // frame_irq / /frame_irq are cross-coupled pull-up inverters.
        cpu.setLow(c_nFrameIrq_);
        cpu.setHigh(c_nFrameIrq_);   // back to its pull-up; frame_irq now holds it low
    }
    if (pcmAddrGuard && !pcmLegitBefore && !pcmLegit()) {
        uint16_t now = pcmRead();
        if (now != pcmBefore) {
            pcmAddrFixes++;
            // Each bit is a dynamic latch: pcm_a -> pcm_/a (inverter) -> pcm_+a
            // (inverter) -> back to pcm_a through apu_clk1. Rewrite the storage
            // node and the first inverter together (pulling pcm_a alone cannot
            // win against pcm_/a's pull-down when it already flipped).
            for (int i = 0; i < 15; i++) if (((now ^ pcmBefore) >> i) & 1) {
                if ((pcmBefore >> i) & 1) {
                    cpu.setLow(c_pcmNA_[i]);
                    cpu.setHigh(c_pcmA_[i]);
                } else {
                    cpu.setLow(c_pcmA_[i]);
                }
                cpu.setFloat(c_pcmA_[i]);   // pcm_a nodes have no pull-up of their own
                cpu.setHigh(c_pcmNA_[i]);   // pcm_/a: back to its depletion pull-up
            }
        }
    }
    if (saOn && !legitBefore && !saLegit()) {
        uint8_t now = saRead();
        if (now != saBefore) {
            sprAddrFixes++;
            for (int i = 0; i < 8; i++) if (((now ^ saBefore) >> i) & 1) {
                ((saBefore >> i) & 1) ? ppu.setHigh(saNodes_[i]) : ppu.setLow(saNodes_[i]);
                ppu.setFloat(saNodes_[i]);
            }
        }
    }
    if (ioDecay) ioLatchStep();
    {
        intHist_ = (intHist_ << 1) | uint32_t(ppu.drivenValue(p_int_) == 0);
    }
    halfSteps_++;

    // CPU cycle boundary: falling edge of M2.
    const bool m2 = cpu.isHigh(c_m2_);
    if (m2) { traceAddr_ = cpuAddr(); traceRead_ = cpu.isHigh(c_rw_); traceData_ = cpuBus_; }
    if (lastM2_ && !m2) {
        cpuCycles_++;
        if (onCpuCycle) onCpuCycle({traceAddr_, traceData_, traceRead_});
    }
    lastM2_ = m2;

    // Video: sample the palette output; emit when the dot counter advances.
    int h = 0, v = 0;
    for (int i = 0; i < 9; i++) { h |= ppu.isHigh(p_hpos_[i]) << i; v |= ppu.isHigh(p_vpos_[i]) << i; }
    if (h != lastHpos_) {
        if (lastHpos_ >= 0) {
            int x = lastHpos_ - 4, y = lastVpos_;
            if (x >= 0 && x < 256 && y >= 0 && y < 240) {
                fb_[y * 256 + x] = pendingPixel_;
                if (onPixel) onPixel(x, y, pendingPixel_);
            }
        }
        if (v == 0 && lastVpos_ != 0 && lastVpos_ >= 0) frames_++;
        lastHpos_ = h; lastVpos_ = v;
    }
    uint16_t px = 0;
    for (int i = 0; i < 6; i++) px |= uint16_t(ppu.isHigh(p_pal_[i])) << i;
    for (int i = 0; i < 3; i++) px |= uint16_t(!ppu.isHigh(p_emph_[i])) << (6 + i);
    pendingPixel_ = px;
}

namespace {
struct Writer {
    std::vector<uint8_t>& o;
    template <class T> void pod(const T& v) { o.insert(o.end(), reinterpret_cast<const uint8_t*>(&v), reinterpret_cast<const uint8_t*>(&v) + sizeof v); }
    template <class T> void vec(const std::vector<T>& v) { uint64_t n = v.size(); pod(n); o.insert(o.end(), reinterpret_cast<const uint8_t*>(v.data()), reinterpret_cast<const uint8_t*>(v.data()) + n * sizeof(T)); }
};
struct Reader {
    const uint8_t*& p; const uint8_t* end; bool ok = true;
    template <class T> void pod(T& v) { if (end - p < (ptrdiff_t)sizeof v) { ok = false; return; } memcpy(&v, p, sizeof v); p += sizeof v; }
    template <class T> void vec(std::vector<T>& v) { uint64_t n = 0; pod(n); if (!ok || n != v.size() || uint64_t(end - p) < n * sizeof(T)) { ok = false; return; } memcpy(v.data(), p, n * sizeof(T)); p += n * sizeof(T); }
};
const char kMagic[8] = {'T','L','N','E','S','S','T','1'};
}

#define BOARD_FIELDS(X) X(ram_) X(ciram_) X(cpuBus_) X(ppuBus_) X(latch373_) X(pads_) X(shift_) X(lastJoy_)     X(clk_) X(lastM2_) X(traceRead_) X(traceAddr_) X(traceData_) X(lastHpos_) X(lastVpos_) X(pendingPixel_)     X(cpuCycles_) X(frames_) X(halfSteps_)

bool Board::saveState(const std::string& path) const {
    std::vector<uint8_t> out(kMagic, kMagic + 8);
    cpu.saveState(out);
    ppu.saveState(out);
    Writer w{out};
#define W(f) w.pod(f);
    BOARD_FIELDS(W)
#undef W
    w.vec(fb_); w.vec(cpuPull_); w.vec(ppuPull_);
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
    return fclose(f) == 0 && ok;
}

bool Board::loadState(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> in;
    uint8_t buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) in.insert(in.end(), buf, buf + n);
    fclose(f);
    if (in.size() < 8 || memcmp(in.data(), kMagic, 8) != 0) return false;
    const uint8_t* p = in.data() + 8; const uint8_t* end = in.data() + in.size();
    if (!cpu.loadState(p, end) || !ppu.loadState(p, end)) return false;
    cpuPull_.assign(cpu.nodeCount(), -1);
    ppuPull_.assign(ppu.nodeCount(), -1);
    Reader r{p, end};
#define R(f) r.pod(f);
    BOARD_FIELDS(R)
#undef R
    r.vec(fb_); r.vec(cpuPull_); r.vec(ppuPull_);
    for (auto& t : ioRefresh_) t = halfSteps_;   // not in the state: treat the latch as just refreshed
    // /INT history is not in the state either: take the current /INT level as
    // having held for the whole delay window.
    intHist_ = ppu.drivenValue(p_int_) == 0 ? ~0u : 0u;
    return r.ok;
}

uint64_t Board::stateHash() const {
    uint64_t h = cpu.stateHash() * 31 + ppu.stateHash();
    for (uint8_t b : ram_) h = (h ^ b) * 1099511628211ull;
    return h;
}

void Board::runCpuCycles(uint64_t n) {
    uint64_t target = cpuCycles_ + n;
    while (cpuCycles_ < target) masterHalfStep();
}

bool Board::runFrame() {
    uint64_t f = frames_;
    while (frames_ == f) masterHalfStep();
    return true;
}

} // namespace tl
