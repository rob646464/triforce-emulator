// Minimal stand-in for the rest of the fast core so the PPU can be tested
// alone: defines the Nes members the PPU uses, a stub Cpu2A03 and a test
// mapper (8 KiB CHR RAM, vertical mirroring, bus event log).
#pragma once
#include <functional>
#include "../src/fast/nes.h"
#include "../src/fast/cpu2a03.h"
#include "../src/fast/ppu2c02.h"

namespace fast {
struct TestMapper : Mapper {
    TestMapper(Nes& n, common::Cart& c) : Mapper(n, c) {}
    uint8_t chr[0x2000] = {};
    std::function<void(uint16_t, char, uint8_t)> onBus;
    bool cpuRead(uint16_t, uint8_t&) override { return false; }
    void cpuWrite(uint16_t, uint8_t) override {}
    uint8_t ppuRead(uint16_t a) override {
        uint8_t v = (a & 0x2000) ? ciramAt(a, common::Mirroring::Vertical) : chr[a & 0x1FFF];
        if (onBus) onBus(a, 'R', v);
        return v;
    }
    void ppuWrite(uint16_t a, uint8_t v) override {
        if (onBus) onBus(a, 'W', v);
        if (a & 0x2000) ciramAt(a, common::Mirroring::Vertical) = v; else chr[a & 0x1FFF] = v;
    }
    void ppuAddress(uint16_t a) override { if (onBus) onBus(a, 'A', 0); }
    uint8_t& ci(uint16_t a) { return ciramAt(a, common::Mirroring::Vertical); }
};
}
