// Changes by the 2A03 core (CPU/DMA/APU agent):
//  * Nes::setRegSpace(): the 2A03 register file ($4000-$401F) is selected by
//    the 6502's own address, not by the external (possibly DMA) address; the
//    register index comes from the external address. cpuRead/cpuWrite call
//    readReg/writeReg only when the CPU says the register space is active.
//  * cpuRead: while a controller port's /OE is low its D0-D4 replace the
//    bus bits, also when memory drives the bus at the same time (DMA bus
//    conflicts).
//  * endCycle/onCpuCycle reports the EXTERNAL data bus value (what the board
//    sees), also for internal-only reads such as $4015.
#include "nes.h"

#include <cmath>

#include "cpu2a03.h"
#include "ppu2c02.h"

namespace fast {

// Master clock (within the 12-clock CPU cycle) at which the bus access takes
// place relative to PPU progress. Calibrated against the transistor-level
// board with tools/lockstep.
static constexpr int kAccessPoint = 5;

// The /INT -> /NMI net (board glue). The 2C02's /INT is an open-drain output
// tied to the 2A03's /NMI and a pull-up resistor (nesdev "PPU pinout"). The
// switch-level netlists switch in zero time, so a level change of /INT reaches
// the 2A03's NMI sampler at once; on the board it does not:
//   * assertion: the PPU's output driver pulls the loaded net down and the
//     2A03's input pad has to switch, ~2 master clocks (~90 ns) later than the
//     zero-delay chips;
//   * release: only the pull-up resistor charges the net capacitance back
//     over the input threshold (RC rise), one master clock (~45 ns) slower
//     than the active pull-down, so a release takes ~3 master clocks.
// The two delays are not taken from the schematic (the pull-up value and net
// capacitance are not documented); they are the only values at master-clock
// resolution that reproduce what consoles show across the four CPU/PPU
// alignments: AccuracyCoin "NMI at VBlank end" passes at every alignment
// (its answer key has no alignment tolerance), "NMI Timing" and "NMI
// Suppression" are off by one PPU dot at exactly one alignment (the test
// comments), and blargg's ppu_vbl_nmi / vbl_nmi_timing / cpu_interrupts
// pass at the common alignments and fail some tests at the odd one (the
// ppu_vbl_nmi readme). Without the delay the zero-delay board meets none of
// these. Only /NMI timing changes; reads and writes are untouched.
static constexpr int kNmiAssertDelay = 2;    // master clocks
static constexpr int kNmiReleaseDelay = 3;   // master clocks (>= kNmiAssertDelay)

uint8_t& Mapper::ciramAt(uint16_t addr, common::Mirroring m) {
    uint16_t a = addr & 0x0FFF;
    uint16_t page;
    switch (m) {
    case common::Mirroring::Horizontal: page = (a >> 11) & 1; break;
    case common::Mirroring::Vertical: page = (a >> 10) & 1; break;
    case common::Mirroring::SingleA: page = 0; break;
    case common::Mirroring::SingleB: page = 1; break;
    default: page = (a >> 10) & 3; break; // four screen
    }
    return nes_.ciram()[(page << 10) | (a & 0x3FF)];
}

Nes::Nes() : cpu_(new Cpu2A03(*this)), ppu_(new Ppu2C02(*this)) {}
Nes::~Nes() = default;

bool Nes::load(const std::string& path, std::string* err) {
    common::Cart c;
    if (!c.load(path, err)) return false;
    return loadCart(c, err);
}

bool Nes::loadCart(const common::Cart& cart, std::string* err) {
    cart_ = cart;
    mapper_ = createMapper(*this, cart_, err);
    return mapper_ != nullptr;
}

void Nes::setInput(int port, std::unique_ptr<InputDevice> dev) {
    ports_[port & 1] = std::move(dev);
    if (ports_[port & 1]) { ports_[port & 1]->setStrobe(out_ & 1); ports_[port & 1]->setOut(out_ & 7); }
}

void Nes::powerOn(int alignment) {
    ppuAlignment_ = alignment & 3;
    masterClock_ = 0;
    ppuMaster_ = 0;
    cpuCycles_ = 0;
    openBus_ = 0;
    region_ = regionSet_;
    if (region_ == Region::Auto) {
        const int timing = cart_.nes2 ? cart_.header[12] & 3 : 0;   // (2: runs on both)
        region_ = timing == 1 ? Region::Pal : timing == 3 ? Region::Dendy : Region::Ntsc;
    }
    palClock_ = region_ == Region::Pal;
    palPhase_ = 0;
    cpuHz_ = region_ == Region::Pal ? 26601712.0 / 16.0 : region_ == Region::Dendy ? 26601712.0 / 15.0 : 21477272.0 / 12.0;
    const bool typical = powerOnState_ == PowerOnState::Typical;
    // Internal RAM is undefined at power-on. Typical: 4 bytes $FF, 4 bytes
    // $00, repeating (real 2 KiB SRAMs tend to come up in such blocks). The
    // phase is chosen so the known RAM-dependent games behave as on their
    // consoles (nesdev "Game bugs"): Minna no Taabou no Nakayoshi Daisakusen
    // needs $11 != 0 (else its NMI VRAM-update loop never terminates),
    // Chinese Kungfu $0707 != $FF, Dancing Blocks not $EC = $ED = $FF,
    // Famicom Wars $FF != $FF (EXT output mode), Huang Di $0100 != 0 (cheat
    // mode), Terminator 2 RAM not all $00 (copyright screen skipped).
    // Nobunaga's Ambition (USA) takes nonzero bytes at $0720-$0724 for sound
    // requests and then jumps into a bank that does not exist: that block is $00.
    for (int i = 0; i < 0x800; i++) ram_[i] = (typical && !(i & 4) && (i & 0x420) != 0x420) ? 0xFF : 0x00;
    ciram_.fill(0);
    oe_[0] = oe_[1] = false;
    out_ = 0;
    audio_.clear();
    ppu_->setResetWired(console_ == Console::Nes);
    ppu_->setRegion(region_ == Region::Ntsc ? 0 : region_ == Region::Pal ? 1 : 2);
    ppu_->powerOn();
    if (typical) {
        // The netlist powers up with OAMADDR = 5 (an artefact of the
        // simulator's initial node state); real consoles come up with $00
        // (nesdev "PPU power up state"), and Cosmo Police Galivan does its
        // first OAM DMA without writing $2003 (with 5 the sprite-0 hit it
        // waits for never happens: sprite 0 lands at OAM bytes 5-8).
        ppu_->setOamAddr(0);
        // Palette RAM as read back from a real 2C02 after power-on (nesdev
        // "PPU power up state"; $3F10/14/18/1C agree with their mirrors).
        static const uint8_t kPal[32] = {
            0x09, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x0D, 0x08, 0x10, 0x08, 0x24, 0x00, 0x00, 0x04, 0x2C,
            0x09, 0x01, 0x34, 0x03, 0x00, 0x04, 0x00, 0x14, 0x08, 0x3A, 0x00, 0x02, 0x00, 0x20, 0x2C, 0x08};
        for (int i = 0; i < 32; i++) ppu_->setPalette(i, kPal[i]);
    }
    for (int i = 0; i < ppuAlignment_; i++) ppu_->masterTick();
    ppuTickBase_ = int64_t(ppu_->tickNumber());   // (no access yet, so nothing simulated ahead)
    if (mapper_) mapper_->reset(true);
    // CPU registers before the reset sequence. Typical: 0 (A=X=Y=0, S=$FD,
    // P=$34 after it - blargg cpu_reset/registers, verified on hardware).
    // Netlist: the Visual2A03 initial node state of the board (data/2a03.net):
    // A=0, X=$C0, Y=0, S=$C0 (-> $BD), Z set.
    if (typical) cpu_->setPowerOnRegisters(0, 0, 0, 0, 0x04);
    else cpu_->setPowerOnRegisters(0, 0xC0, 0, 0xC0, 0x06);
    cpu_->powerOn();
}

Nes::Console Nes::consoleForFile(const std::string& fileName, bool fds) {
    if (fds) return Console::Famicom;
    for (const char* tag : {"(Japan", "(Asia", "(China", "(Taiwan", "(Hong Kong"})
        if (fileName.find(tag) != std::string::npos) return Console::Famicom;
    return Console::Nes;
}

void Nes::reset() {
    syncPpu(); ppuLagUntil_ = 0;
    ppu_->reset();
    if (mapper_) mapper_->reset(false);
    cpu_->reset();
}

void Nes::runFrame() {
    uint64_t f = frames();
    ppuLagUntil_ = 0;
    while (frames() == f) cpu_->runInstruction();
    syncPpu();
}

void Nes::runCpuCycles(uint64_t n) {
    uint64_t t = cpuCycles_ + n;
    ppuLagUntil_ = 0;
    while (cpuCycles_ < t) cpu_->runInstruction();
    syncPpu();
}

uint64_t Nes::frames() const { return ppu_->frames(); }
const uint16_t* Nes::frame() const { return ppu_->frame(); }
int Nes::ppuScanline() const { return ppu_->scanline(); }
int Nes::ppuDot() const { return ppu_->dot(); }
bool Nes::irqLine() const { return cpu_->apuIrq() || (mapper_ && mapper_->irq()); }

int64_t Nes::ppuCycle() const {
    if (testPpuCycle >= 0) return testPpuCycle;
    const int64_t t = int64_t(ppu_->tickNumber()) - 1 - ppuTickBase_;
    return t < 0 ? 0 : palClock_ ? t * 5 / 64 : t / 12;
}

void Nes::advancePpuTo(uint64_t master) {
    if (ppuMaster_ < master) { ppu_->advance(int(master - ppuMaster_)); ppuMaster_ = master; }
}

void Nes::setJoyPins(bool oe1, bool oe2, uint8_t out) {
    if (oe1 != oe_[0] || oe2 != oe_[1] || out != out_) syncPpu();   // (light guns look at the picture)
    bool oe[2] = {oe1, oe2};
    for (int p = 0; p < 2; p++) {
        if (oe_[p] && !oe[p] && ports_[p]) ports_[p]->clock();
        oe_[p] = oe[p];
    }
    if ((out ^ out_) & 1) for (auto& d : ports_) if (d) d->setStrobe(out & 1);
    if ((out ^ out_) & 7) for (auto& d : ports_) if (d) d->setOut(out & 7);
    out_ = out;
}

uint8_t Nes::cpuRead(uint16_t addr) {
    const uint64_t start = cycleStart();
    if (addr < 0x2000 && !oe_[0] && !oe_[1] && !regSpace_) {
        // Internal RAM: nothing on the board can tell when within the cycle
        // it is read, so the PPU runs the whole cycle in one go. (It looks at
        // openBus_ only for the value left by the last cycle before a write.)
        const uint8_t v = ram_[addr & 0x7FF];
        openBus_ = v;
        masterClock_ = start + 12;
        if (masterClock_ >= ppuLagUntil_) advancePpuTo(masterClock_);
        endCycle(addr, v, true);
        return v;
    }
    // (a cart that may let the PPU lag does not depend on it in reads either,
    // except for registers below $6000 and the vectors, which the MMC5 watches)
    if (!(addr >= 0x6000 && addr < 0xFFFA && start + 12 < ppuLagUntil_ && !oe_[0] && !oe_[1] && !regSpace_)) advancePpuTo(start + kAccessPoint);
    uint8_t v = openBus_;   // undriven bits keep the bus capacitance value
    if (addr < 0x2000) v = ram_[addr & 0x7FF];
    else if (addr < 0x4000) v = ppu_->read(addr);
    else if (addr >= 0x4020 && mapper_) mapper_->cpuRead(addr, v);
    // Controllers drive D0-D4 through the 74HC368 while /OE is low (any
    // address: during a DMA the 2A03 can assert /OE while the DMA reads
    // elsewhere). In such a bus conflict the port's bits win over the
    // memory's (AccuracyCoin "DMC DMA Bus Conflicts": D5-D7 = sample byte,
    // D0-D4 = controller, for both $00 and $FF samples).
    for (int p = 0; p < 2; p++) {
        if (!oe_[p]) continue;
        uint8_t d = uint8_t((ports_[p] ? ports_[p]->read() : 0) & 0x1F);
        v = uint8_t((v & 0xE0) | d);
    }
    uint8_t cpuSees = v;
    if (regSpace_) cpu_->readReg(addr, v, cpuSees);
    openBus_ = v;   // external data bus (unchanged by internal-only registers)
    masterClock_ = start + 12;
    if (masterClock_ >= ppuLagUntil_ || (addr >= 0x2000 && addr < 0x6000) || addr >= 0xFFFA) { ppuLagUntil_ = 0; advancePpuTo(masterClock_); }
    endCycle(addr, v, true);
    return cpuSees;
}

void Nes::cpuWrite(uint16_t addr, uint8_t v) {
    const uint64_t start = cycleStart();
    if (addr < 0x2000 && start + 12 < ppuLagUntil_ && !regSpace_) {
        // internal RAM (the carts that let the PPU lag ignore such writes)
        openBus_ = v;
        ram_[addr & 0x7FF] = v;
        if (mapper_) mapper_->cpuWrite(addr, v);
        masterClock_ = start + 12;
        endCycle(addr, v, false);
        return;
    }
    advancePpuTo(start + kAccessPoint);
    ppuLagUntil_ = 0;
    openBus_ = v;
    if (addr < 0x2000) ram_[addr & 0x7FF] = v;
    else if (addr < 0x4000) ppu_->write(addr, v);
    if (regSpace_) cpu_->writeReg(addr, v);
    if (mapper_) mapper_->cpuWrite(addr, v);
    masterClock_ = start + 12;
    advancePpuTo(masterClock_);
    endCycle(addr, v, false);
}

// /NMI as the 2A03 sees it at the end of the current cycle: low if /INT was
// low kNmiAssertDelay..kNmiReleaseDelay master clocks ago (bit k of the
// history = k ticks before now).
static bool nmiPinLow(const Ppu2C02& ppu) {
    constexpr uint64_t mask = ((2ull << (kNmiReleaseDelay - kNmiAssertDelay)) - 1) << kNmiAssertDelay;
    return (ppu.nmiHistory() & mask) != 0;
}

void Nes::endCycle(uint16_t addr, uint8_t data, bool read) {
    cpuCycles_++;
    cpu_->apuCycle();
    if (mapper_) mapper_->cpuCycle();
    if (ppuMaster_ == masterClock_) {
        cpu_->setNmiLine(nmiPinLow(*ppu_));
        ppuLagUntil_ = 0;
        if (lazyPpu && !onCpuCycle && mapper_)
            if (const int lag = mapper_->ppuLag()) ppuLagUntil_ = masterClock_ + uint64_t(std::min(lag, ppu_->steadyAhead()));
    }
    float level = cpu_->audioLevel() + (mapper_ ? mapper_->audio() : 0.0f);
    pushAudioSample(level);
    if (onCpuCycle) onCpuCycle({addr, data, read});
}

uint8_t Nes::ppuBusRead(uint16_t addr) { return mapper_ ? mapper_->ppuRead(addr & 0x3FFF) : 0; }
void Nes::ppuBusWrite(uint16_t addr, uint8_t v) { if (mapper_) mapper_->ppuWrite(addr & 0x3FFF, v); }
void Nes::ppuBusAddress(uint16_t addr) { if (mapper_) mapper_->ppuAddress(addr & 0x3FFF); }

void Nes::pushAudioSample(float s) {
    // CPU-rate (1.789773 MHz) input -> box filter decimation to audioRate_,
    // then the NES's output filters: 1st-order HP 90 Hz, HP 440 Hz, LP 14 kHz.
    audioAcc_ += s;
    audioN_++;
    audioPhase_ += audioRate_;
    if (audioPhase_ < cpuHz_) return;
    audioPhase_ -= cpuHz_;
    float x = float(audioAcc_ / audioN_);
    audioAcc_ = 0; audioN_ = 0;
    const float dt = 1.0f / audioRate_;
    auto hpA = [&](float rc) { return rc / (rc + dt); };
    float a90 = hpA(1.0f / (2 * 3.14159265f * 90.0f));
    hpOut_ = a90 * (hpOut_ + x - hpPrev_);
    hpPrev_ = x;
    float alp = dt / (dt + 1.0f / (2 * 3.14159265f * 14000.0f));
    lp_ += alp * (hpOut_ - lp_);
    audio_.push_back(lp_);
}

} // namespace fast
