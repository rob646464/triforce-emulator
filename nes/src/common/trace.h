#pragma once
#include <cstdint>

namespace common {
// One CPU bus cycle as seen on the board: address bus, data bus value at the
// end of the cycle (the value read, or written), and direction.
struct CpuCycleTrace { uint16_t addr; uint8_t data; bool read; };
}
