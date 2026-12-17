#include "stub_board.h"
#include "../src/fast/nes.h"
#include "../src/fast/ppu2c02.h"
namespace stub {
uint8_t mem[65536];
std::function<bool(uint64_t)> nmi, irq;
bool flatPpu = true;
}
namespace fast {
struct Ppu2C02::Impl { Nes& nes; uint64_t ticks = 0; };
Ppu2C02::Ppu2C02(Nes& nes) : d_(new Impl{nes}) {}
Ppu2C02::~Ppu2C02() { delete d_; }
void Ppu2C02::powerOn() { d_->ticks = 0; }
void Ppu2C02::reset() {}
void Ppu2C02::setOamAddr(uint8_t) {}            // Nes::powerOn (typical power-on state)
void Ppu2C02::setPalette(int, uint8_t) {}
void Ppu2C02::masterTick() { d_->ticks++; }
uint8_t Ppu2C02::read(uint16_t addr) { return stub::mem[addr]; }
void Ppu2C02::write(uint16_t addr, uint8_t v) { stub::mem[addr] = v; }
bool Ppu2C02::nmiLine() const { return stub::nmi ? stub::nmi(d_->nes.cpuCycles() - 1) : false; }
// The stub drives /NMI per CPU cycle straight at the CPU pin (as the netlist
// harness does), so the board's /INT->/NMI delay must not shift it: report
// the level as held for the whole history.
uint64_t Ppu2C02::nmiHistory() const { return nmiLine() ? ~0ull : 0; }
static uint16_t fb[256 * 240];
const uint16_t* Ppu2C02::frame() const { return fb; }
uint64_t Ppu2C02::frames() const { return d_->ticks / (341 * 262 * 4); }
int Ppu2C02::scanline() const { return int(d_->ticks / (341 * 4) % 262); }
int Ppu2C02::dot() const { return int(d_->ticks / 4 % 341); }

class StubMapper : public Mapper {
public:
    using Mapper::Mapper;
    bool cpuRead(uint16_t addr, uint8_t& v) override { v = stub::mem[addr]; return true; }
    void cpuWrite(uint16_t addr, uint8_t v) override { if (addr >= 0x4020) stub::mem[addr] = v; }
    uint8_t ppuRead(uint16_t) override { return 0; }
    void ppuWrite(uint16_t, uint8_t) override {}
    bool irq() const override { return stub::irq ? stub::irq(nes_.cpuCycles() - 1) : false; }
};
std::unique_ptr<Mapper> createMapper(Nes& nes, common::Cart& cart, std::string*) { return std::make_unique<StubMapper>(nes, cart); }
}
