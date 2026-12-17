// Helpers to run the fast core on the stub board (tests/stub_board.cpp).
#pragma once
#include <cstdio>
#include <memory>
#include <string>
#include <vector>
#include "../src/fast/nes.h"
#include "../src/fast/cpu2a03.h"
#include "stub_board.h"

inline std::unique_ptr<fast::Nes> makeStubNes() {
    auto n = std::make_unique<fast::Nes>();
    common::Cart c; c.prg.assign(0x8000, 0); std::string err;
    n->loadCart(c, &err);
    return n;
}
inline bool loadFile(const std::string& p, std::vector<uint8_t>& out) {
    FILE* f = fopen(p.c_str(), "rb"); if (!f) return false;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    out.resize(n); fread(out.data(), 1, n, f); fclose(f); return true;
}
