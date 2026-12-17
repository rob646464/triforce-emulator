// What a chip inside a cartridge looks like to the console.
#pragma once
#include <cstdint>
#include "state.h"
namespace snes {
struct Chip {
    using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t;
    bool irq = false;     // level on the cartridge IRQ pin
    bool busy = false;    // runs by itself now: the console keeps it in step at every CPU cycle
    bool remap = false;   // the console's memory map changed
    u32 cpuAddr = 0;      // address of the console CPU cycle in progress (for bus conflicts)
    virtual ~Chip() {}
    virtual void power() = 0;
    void base(State& s) { s.raw(&irq, sizeof irq); s.raw(&busy, sizeof busy); s.raw(&remap, sizeof remap); s.raw(&cpuAddr, sizeof cpuAddr); }
    virtual void state(State& s) = 0;                    // what changes while running
    struct Span { void* p; size_t n; };
    virtual void battery(std::vector<Span>&) {}          // what its battery keeps, besides the cartridge RAM
    virtual void passTime(int64_t /*seconds*/) {}        // clocks: time that went by while switched off
    virtual void runTo(int64_t) {}                       // master clocks since power-on
    virtual bool owns(u32 a) const = 0;                  // address answered by read()/write()
    virtual u8 read(u32 a, u8 mdr) = 0;
    virtual void write(u32 a, u8 v) = 0;
    virtual void dmaStart(int /*channel*/, u32 /*address*/, u32 /*bytes*/) {}
    virtual int dmaRead(u32) { return -1; }              // byte put on the bus instead of the ROM's, or -1
};
}
