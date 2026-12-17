// RP2A03G: 6502 core (no decimal mode, all unofficial opcodes), OAM/DMC DMA
// unit, APU, and the controller-port pins. Cycle accurate: every CPU cycle is
// one Nes::cpuRead/cpuWrite call.
#pragma once
#include <cstdint>

namespace fast {

class Nes;

class Cpu2A03 {
public:
    explicit Cpu2A03(Nes& nes);
    ~Cpu2A03();
    void powerOn();
    // Register contents before the power-on reset sequence (default A=X=Y=S=0,
    // P=I: S ends at $FD, as on hardware). Nes uses the netlist's values for
    // its Netlist power-on state. Applied by the next powerOn().
    void setPowerOnRegisters(uint8_t a, uint8_t x, uint8_t y, uint8_t s, uint8_t p) { pon_[0] = a; pon_[1] = x; pon_[2] = y; pon_[3] = s; pon_[4] = p; }
    void reset();             // reset button (/RES pulse)
    void runInstruction();    // one instruction (or interrupt sequence), all its cycles
    // Interrupt inputs, sampled per the 6502 rules inside the core.
    void setNmiLine(bool low);        // /NMI level (edge-detected internally)
    bool apuIrq() const;              // frame counter or DMC IRQ asserted
    // Internal register file / APU access, used by Nes when the CPU address is
    // in $4000-$401F. Both are called during the bus cycle.
    // readReg returns true if the 2A03 itself supplies the value for the CPU
    // (e.g. $4015), in which case the external bus is NOT updated.
    bool readReg(uint16_t addr, uint8_t extBus, uint8_t& v);
    void writeReg(uint16_t addr, uint8_t v);
    // APU: clocked once per CPU cycle by Nes::endCycle.
    void apuCycle();
    float audioLevel() const;         // mixed 2A03 output, 0..~1

    // Register state (for debugging, lockstep and test harnesses).
    uint16_t pc() const;
    uint8_t a() const, x() const, y() const, s() const, p() const;

    // Internal APU access for test harnesses (see apu.h).
    const class Apu& apu() const;

    struct Impl;
private:
    Impl* d_;
    uint8_t pon_[5] = {0, 0, 0, 0, 0x04};   // A X Y S P before the power-on reset
};

} // namespace fast
