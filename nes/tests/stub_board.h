// Test stub for the fast core: flat memory board without a real PPU/mapper.
//   $2000-$3FFF and $4020-$FFFF read/write a flat 64 KiB array (stub::mem).
//   NMI / IRQ lines come from callbacks of the CPU cycle index.
#pragma once
#include <cstdint>
#include <functional>
namespace stub {
extern uint8_t mem[65536];
extern std::function<bool(uint64_t)> nmi, irq;   // argument: Nes::cpuCycles()-1 (index of the current cycle)
extern bool flatPpu;                              // true: $2000-$3FFF is flat memory
}
