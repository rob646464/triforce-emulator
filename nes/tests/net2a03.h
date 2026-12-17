// Bare RP2A03G transistor-level harness for probes and lockstep tests.
// Board model (CPU side of src/tlnes/board.cpp without the PPU):
//   * flat 64 KiB memory drives every read EXCEPT $4000-$401F (nothing on the
//     board decodes those: open bus) and any address in `undriven`.
//   * RAM writes store into the flat memory (all addresses).
//   * controllers: CD4021 shift registers clocked by the rising edge of the
//     /OE pins (joy1/joy2), parallel load while OUT0 is high; drive D0 (D1-D4 0)
//     while /OE is low.
//   * /IRQ and /NMI are driven by the test (irqLow / nmiLow).
#pragma once
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "../src/switch/chip.h"

struct NetCycle { uint16_t addr; uint8_t data; bool read; bool sync; };

class Net2A03 {
public:
    sw::Chip c;
    uint8_t mem[65536] = {};
    std::vector<bool> undriven = std::vector<bool>(65536, false);
    uint8_t bus = 0;
    uint8_t pads[2] = {0, 0}, shift[2] = {0, 0};
    bool lastJoy[2] = {true, true};
    bool irqLow = false, nmiLow = false;
    uint64_t cycles = 0;
    // optional hook to override the value driven on a read (addr, &v, &drive)
    std::function<void(uint16_t, uint8_t&, bool&)> readHook;
    bool mirrorRam = true;   // $0000-$1FFF mirrors $0000-$07FF (as the NES board)
    uint16_t phys(uint16_t a) const { return (mirrorRam && a < 0x2000) ? uint16_t(a & 0x7FF) : a; }

    bool init(const std::string& path = "data/2a03.net") {
        std::string err;
        if (!c.load(path, &err)) { printf("%s\n", err.c_str()); return false; }
        clk = c.node("clk_in"); res = c.node("res"); rw = c.node("rw"); m2 = c.node("phi2");
        nmi = c.node("nmi"); irq = c.node("irq"); out0 = c.node("out0"); joy1 = c.node("joy1"); joy2 = c.node("joy2");
        sync = c.node("sync");
        for (int i = 0; i < 16; i++) ab[i] = c.node("ab" + std::to_string(i));
        for (int i = 0; i < 8; i++) db[i] = c.node("db" + std::to_string(i));
        for (int i = 0x4000; i < 0x4020; i++) undriven[i] = true;
        return true;
    }
    // Power on with reset held; call release() to start.
    void powerOn() {
        c.powerOn();
        c.setLow(clk);
        for (int i = 0; i < 6; i++) { c.setHigh(clk); c.setLow(clk); }
        c.setLow(res);
        c.setLow(c.node("so"));
        c.setLow(c.node("dbg"));
        c.setHigh(irq); c.setHigh(nmi);
        c.recalcAll();
        for (int i = 0; i < 12 * 8; i++) { c.setHigh(clk); c.setLow(clk); }
        pull.assign(c.nodeCount(), -1);
        clkHigh = false;
        lastM2 = c.isHigh(m2);
        cycles = 0;
        bus = 0;
    }
    void setReset(bool asserted) { asserted ? c.setLow(res) : c.setHigh(res); }

    uint16_t addr() const { uint16_t a = 0; for (int i = 0; i < 16; i++) a |= uint16_t(c.isHigh(ab[i])) << i; return a; }
    uint32_t bits(const char* prefix, int n) const { return c.readBits(prefix, n); }
    bool node(const char* name) const { return c.isHigh(c.node(name)); }
    uint8_t pReg() const {
        const char* nm[8] = {"p0", "p1", "p2", "p3", nullptr, nullptr, "p6", "p7"};
        uint8_t v = 0x30;
        for (int i = 0; i < 8; i++) if (nm[i] && c.isHigh(c.node(nm[i]))) v |= 1 << i;
        return v;
    }

    // Run one CPU cycle (until the next falling edge of M2). Returns the cycle.
    NetCycle step() {
        for (;;) {
            clkHigh = !clkHigh;
            clkHigh ? c.pullHigh(clk) : c.pullLow(clk);
            c.recalc();
            resolve();
            if (onHalf) onHalf();
            bool m = c.isHigh(m2);
            if (lastM2 && !m) {
                lastM2 = m;
                cycles++;
                last = hi;
                return last;
            }
            if (m) hi = {addr(), bus, c.isHigh(rw), c.isHigh(sync)};
            lastM2 = m;
        }
    }
    NetCycle last{};
    std::function<void()> onHalf;   // after every master half-step
    bool m2High() const { return c.isHigh(m2); }
    bool clkPhase() const { return clkHigh; }

private:
    void setPin(sw::NodeId n, bool high, bool& changed) {
        int8_t want = high ? 1 : 0;
        if (pull[n] == want) return;
        pull[n] = want; changed = true;
        high ? c.pullHigh(n) : c.pullLow(n);
    }
    void resolve() {
        for (int iter = 0; iter < 16; iter++) {
            bool changed = false;
            const uint16_t a = addr();
            const bool r = c.isHigh(rw), m = c.isHigh(m2);
            int drvAnd = 0xFF; uint8_t drvMask = 0;
            auto drive = [&](uint8_t v, uint8_t mask) { drvAnd &= v | ~mask; drvMask |= mask; };
            if (!r) {
                uint8_t v = 0, mk = 0;
                for (int i = 0; i < 8; i++) { int d = c.drivenValue(db[i]); if (d >= 0) { mk |= 1 << i; v |= d << i; } }
                if (mk) drive(v, mk);
            }
            if (m && r) {
                bool dr = !undriven[a]; uint8_t v = mem[phys(a)];
                if (readHook) readHook(a, v, dr);
                if (dr) drive(v, 0xFF);
            }
            const bool j1 = c.isHigh(joy1), j2 = c.isHigh(joy2);
            if (!j1) drive(uint8_t(shift[0] & 1), 0x1F);
            if (!j2) drive(uint8_t(shift[1] & 1), 0x1F);
            bus = uint8_t((bus & ~drvMask) | (drvAnd & drvMask));
            for (int i = 0; i < 8; i++) setPin(db[i], (bus >> i) & 1, changed);
            setPin(nmi, !nmiLow, changed);
            setPin(irq, !irqLow, changed);
            c.recalc();
            if (!changed) break;
        }
        const uint16_t a = addr();
        if (c.isHigh(m2) && !c.isHigh(rw)) mem[phys(a)] = bus;
        const bool strobe = c.isHigh(out0);
        const bool j[2] = {c.isHigh(joy1), c.isHigh(joy2)};
        for (int p = 0; p < 2; p++) {
            if (!lastJoy[p] && j[p]) shift[p] = uint8_t((shift[p] >> 1) | 0x80);
            if (strobe) shift[p] = pads[p];
            lastJoy[p] = j[p];
        }
    }
    sw::NodeId clk, res, rw, m2, nmi, irq, out0, joy1, joy2, sync;
    sw::NodeId ab[16], db[8];
    std::vector<int8_t> pull;
    bool clkHigh = false, lastM2 = false;
    NetCycle hi{};
};
