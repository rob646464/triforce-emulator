#include "ppu_fast_shim.h"
namespace fast {
Cpu2A03::Cpu2A03(Nes&) : d_(nullptr) {}
Cpu2A03::~Cpu2A03() {}
Nes::Nes() : cpu_(new Cpu2A03(*this)), ppu_(new Ppu2C02(*this)) {}
Nes::~Nes() = default;
uint8_t& Mapper::ciramAt(uint16_t addr, common::Mirroring m) {
    uint16_t a = addr & 0x0FFF;
    uint16_t page = m == common::Mirroring::Vertical ? (a >> 10) & 1 : (a >> 11) & 1;
    return nes_.ciram()[(page << 10) | (a & 0x3FF)];
}
std::unique_ptr<Mapper> createMapper(Nes& nes, common::Cart& cart, std::string*) { return std::unique_ptr<Mapper>(new TestMapper(nes, cart)); }
bool Nes::loadCart(const common::Cart& cart, std::string* err) { cart_ = cart; mapper_ = createMapper(*this, cart_, err); return true; }
uint8_t Nes::ppuBusRead(uint16_t addr) { return mapper_ ? mapper_->ppuRead(addr & 0x3FFF) : 0; }
void Nes::ppuBusWrite(uint16_t addr, uint8_t v) { if (mapper_) mapper_->ppuWrite(addr & 0x3FFF, v); }
void Nes::ppuBusAddress(uint16_t addr) { if (mapper_) mapper_->ppuAddress(addr & 0x3FFF); }
}
