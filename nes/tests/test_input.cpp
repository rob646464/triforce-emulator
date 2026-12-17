// Input peripherals: protocol checks through the real CPU/bus path (small
// 6502 programs on an NROM cart read the ports into RAM) and direct checks
// of the timing-dependent devices.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../src/fast/input_devices.h"
#include "../src/fast/nes.h"

using namespace fast;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)
#define CHECKEQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); if (_a != _b) { \
    printf("FAIL %s:%d: %s == %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } } while (0)

// ---------------------------------------------------------------- tiny assembler
struct Asm {
    std::vector<uint8_t> b;
    uint16_t pc() const { return uint16_t(0x8000 + b.size()); }
    void op(std::initializer_list<int> v) { for (int x : v) b.push_back(uint8_t(x)); }
    void lda(int v) { op({0xA9, v}); }
    void sta(int a) { op({0x8D, a & 0xFF, a >> 8}); }
    void ldaAbs(int a) { op({0xAD, a & 0xFF, a >> 8}); }
    void staX(int a) { op({0x9D, a & 0xFF, a >> 8}); }
    void ldx(int v) { op({0xA2, v}); }
    void inx() { op({0xE8}); }
    void cpx(int v) { op({0xE0, v}); }
    void bne(uint16_t target) { int off = target - (pc() + 2); op({0xD0, off & 0xFF}); }
    void hang() { uint16_t p = pc(); op({0x4C, p & 0xFF, p >> 8}); }
};

static void boot(Nes& nes, const Asm& a) {
    common::Cart c;
    c.prg.assign(32768, 0xEA);
    std::memcpy(c.prg.data(), a.b.data(), a.b.size());
    c.prg[0x7FFC] = 0x00; c.prg[0x7FFD] = 0x80;     // reset -> $8000
    c.prg[0x7FFA] = 0x00; c.prg[0x7FFB] = 0x90;     // NMI/IRQ -> $9000 (RTI)
    c.prg[0x7FFE] = 0x00; c.prg[0x7FFF] = 0x90;
    c.prg[0x1000] = 0x40;
    c.chr.assign(8192, 0);
    c.mapper = 0;
    std::string err;
    if (!nes.loadCart(c, &err)) { printf("loadCart: %s\n", err.c_str()); failures++; }
    nes.powerOn(0);
}

// Strobe, then read both ports `n` times into $0200,X / $0300,X.
static Asm readBoth(int n, int strobeValue = 1) {
    Asm a;
    a.lda(strobeValue); a.sta(0x4016); a.lda(0); a.sta(0x4016);
    a.ldx(0);
    uint16_t loop = a.pc();
    a.ldaAbs(0x4016); a.staX(0x0200);
    a.ldaAbs(0x4017); a.staX(0x0300);
    a.inx(); a.cpx(n); a.bne(loop);
    a.hang();
    return a;
}

static void testFourScore() {
    Nes nes;
    InputBus bus(nes);
    InputConfig c; c.exp = ExpDev::FourScore;
    boot(nes, readBoth(32));
    bus.configure(c);
    HostInput h;
    h.pad = {0x01, 0x80, 0x09, 0x42};        // A; Right; A+Start; B+Left
    bus.setHost(h);
    nes.runCpuCycles(3000);
    uint32_t r1 = 0, r2 = 0;
    for (int i = 0; i < 32; i++) {
        r1 |= uint32_t(nes.ram()[0x200 + i] & 1) << i;
        r2 |= uint32_t(nes.ram()[0x300 + i] & 1) << i;
    }
    CHECKEQ(r1, 0x01u | 0x09u << 8 | 1u << 19 | 0xFF000000u);
    CHECKEQ(r2, 0x80u | 0x42u << 8 | 1u << 18 | 0xFF000000u);
    // Open-bus upper bits come from the address high byte ($40).
    CHECKEQ(nes.ram()[0x200] & 0xE0, 0x40);
}

static void testHori4P() {
    Nes nes;
    InputBus bus(nes);
    InputConfig c; c.exp = ExpDev::Hori4P; c.famicom = true;
    boot(nes, readBoth(32));
    bus.configure(c);
    HostInput h;
    h.pad = {0x01, 0x02, 0x04, 0x08};
    bus.setHost(h);
    nes.runCpuCycles(3000);
    uint32_t r1 = 0, r2 = 0, d0 = 0;
    for (int i = 0; i < 32; i++) {
        r1 |= uint32_t(nes.ram()[0x200 + i] >> 1 & 1) << i;
        r2 |= uint32_t(nes.ram()[0x300 + i] >> 1 & 1) << i;
        d0 |= nes.ram()[0x200 + i] & 1;
    }
    CHECKEQ(r1, 0x01u | 0x04u << 8 | 1u << 18 | 0xFF000000u);
    CHECKEQ(r2, 0x02u | 0x08u << 8 | 1u << 19 | 0xFF000000u);
    CHECKEQ(d0, 0);    // hardwired pads idle in 4-player mode
}

static void testFamicomPadsAndMic() {
    Nes nes;
    InputBus bus(nes);
    InputConfig c; c.exp = ExpDev::FamicomPads; c.famicom = true;
    boot(nes, readBoth(8));
    bus.configure(c);
    HostInput h;
    h.pad = {0x08, 0x0C | 0x10, 0x81, 0x03};   // pad 2's Select/Start do not exist on a Famicom
    h.mic = true;
    bus.setHost(h);
    nes.runCpuCycles(3000);
    uint8_t p1 = 0, p2 = 0, p3 = 0, p4 = 0;
    int micOnes = 0;
    for (int i = 0; i < 8; i++) {
        p1 |= uint8_t((nes.ram()[0x200 + i] & 1) << i);
        p3 |= uint8_t((nes.ram()[0x200 + i] >> 1 & 1) << i);
        p2 |= uint8_t((nes.ram()[0x300 + i] & 1) << i);
        p4 |= uint8_t((nes.ram()[0x300 + i] >> 1 & 1) << i);
        CHECKEQ(nes.ram()[0x300 + i] & 4, 0);      // mic only on $4016
    }
    CHECKEQ(p1, 0x08); CHECKEQ(p2, 0x10); CHECKEQ(p3, 0x81); CHECKEQ(p4, 0x03);
    // The microphone reads 1 most of the time while active, with dips.
    for (int i = 0; i < 700; i++) { micOnes += nes.input(0)->read() >> 2 & 1; nes.runCpuCycles(50); }
    CHECK(micOnes > 450 && micOnes < 700);
    h.mic = false; bus.setHost(h);
    CHECKEQ(nes.input(0)->read() & 4, 0);
}

// Family BASIC keyboard scan as Family BASIC does it: $05, then per row $04 / read / $06 / read.
static void testFamilyKeyboard() {
    Nes nes;
    InputBus bus(nes);
    InputConfig c; c.exp = ExpDev::FamilyKeyboard; c.famicom = true; c.dataRecorder = true;
    Asm a;
    a.lda(5); a.sta(0x4016);
    a.ldx(0);
    uint16_t row = a.pc();
    a.lda(4); a.sta(0x4016); a.ldaAbs(0x4017); a.staX(0x0200); a.inx();
    a.lda(6); a.sta(0x4016); a.ldaAbs(0x4017); a.staX(0x0200); a.inx();
    a.cpx(20); a.bne(row);
    a.lda(0); a.sta(0x4016); a.ldaAbs(0x4017); a.sta(0x0300);    // disabled -> 0
    a.hang();
    boot(nes, a);
    bus.configure(c);
    HostInput h;
    h.keys['A'] = true;            // row 6 col 0 D4
    h.keys[vk::Return] = true;     // row 0 col 0 D2
    h.keys[vk::Space] = true;      // row 8 col 1 D2
    h.keys[vk::F1] = true;         // row 7 col 0 D1
    bus.setHost(h);
    nes.runCpuCycles(5000);
    auto at = [&](int r, int col) { return nes.ram()[0x200 + r * 2 + col] & 0x1E; };
    CHECKEQ(at(0, 0), 0x1E & ~0x04);
    CHECKEQ(at(0, 1), 0x1E);
    CHECKEQ(at(6, 0), 0x1E & ~0x10);
    CHECKEQ(at(7, 0), 0x1E & ~0x02);
    CHECKEQ(at(8, 1), 0x1E & ~0x04);
    CHECKEQ(at(9, 0), 0x1E);        // keyless 10th row
    CHECKEQ(nes.ram()[0x300] & 0x1E, 0);
    for (int r = 1; r < 6; r++) { CHECKEQ(at(r, 0), 0x1E); CHECKEQ(at(r, 1), 0x1E); }
}

static void testPowerPadAndTrainer() {
    {
        Nes nes;
        InputBus bus(nes);
        InputConfig c; c.port[1] = PortDev::PowerPadB;
        boot(nes, readBoth(10));
        bus.configure(c);
        HostInput h;
        h.keys['U'] = true;           // sensor 1 (side B, top-left)
        h.keys[vk::Oem1] = true;      // ';' = row 2, col 4 = sensor 8
        applyClassicLayout(h);
        bus.setHost(h);
        nes.runCpuCycles(3000);
        uint16_t d3 = 0, d4 = 0;
        for (int i = 0; i < 10; i++) {
            d3 |= uint16_t((nes.ram()[0x300 + i] >> 3 & 1) << i);
            d4 |= uint16_t((nes.ram()[0x300 + i] >> 4 & 1) << i);
        }
        CHECKEQ(d3, 0x0002 | 0x300);  // 2,1,5,9,6,10,11,7: sensor 1 = read 2
        CHECKEQ(d4, 0x0008 | 0x3F0);  // 4,3,12,8: sensor 8 = read 4, then 1s
    }
    {
        Nes nes;
        InputBus bus(nes);
        InputConfig c; c.exp = ExpDev::FamilyTrainerA; c.famicom = true;
        Asm a;
        // select top row only ($03: ignore middle+bottom), then middle only ($05), bottom only ($06), none ($07)
        for (int v : {3, 5, 6, 7}) { a.lda(v); a.sta(0x4016); a.ldaAbs(0x4017); a.sta(0x0200 + v); }
        a.hang();
        boot(nes, a);
        bus.configure(c);
        HostInput h;
        h.keys['U'] = true;           // side A: leftmost as seen = sensor 4 -> D1
        h.keys[vk::OemPeriod] = true; // row 3, 3rd as seen = sensor 10 -> column 2 -> D3
        applyClassicLayout(h);
        bus.setHost(h);
        nes.runCpuCycles(3000);
        CHECKEQ(nes.ram()[0x203] & 0x1E, 0x1E & ~0x02);
        CHECKEQ(nes.ram()[0x205] & 0x1E, 0x1E);
        CHECKEQ(nes.ram()[0x206] & 0x1E, 0x1E & ~0x08);
        CHECKEQ(nes.ram()[0x207] & 0x1E, 0x1E);
    }
}

static void testTimedDevices() {
    // Oeka Kids handshake, done directly on the port device.
    {
        Nes nes;
        InputBus bus(nes);
        InputConfig c; c.exp = ExpDev::OekaKids; c.famicom = true;
        Asm a; a.hang(); boot(nes, a);
        bus.configure(c);
        HostInput h; h.mouseOn = true; h.mouseX = 120; h.mouseY = 100; h.mouseL = true;
        bus.setHost(h);
        InputDevice* p0 = nes.input(0);
        InputDevice* p1 = nes.input(1);
        p0->setOut(0);
        nes.runCpuCycles(300);
        CHECKEQ(p1->read() & 4, 0);        // S = 0: handshake low
        p0->setOut(1);
        CHECKEQ(p1->read() & 4, 0);        // ... and still low right after S = 1
        nes.runCpuCycles(300);
        CHECKEQ(p1->read() & 4, 4);
        uint32_t raw = 0;
        for (int i = 0; i < 18; i++) {
            p0->setOut(3);
            int spins = 0;
            while ((p1->read() & 4) && spins++ < 100) nes.runCpuCycles(10);
            CHECK(spins > 2 && spins < 100);      // the MCU takes a while to acknowledge
            raw = raw << 1 | ((p1->read() >> 3) & 1);
            p0->setOut(1);
            spins = 0;
            while (!(p1->read() & 4) && spins++ < 100) nes.runCpuCycles(10);
        }
        raw = ~raw & 0x3FFFF;
        CHECKEQ(raw >> 10 & 0xFF, (120 + 8) * 240 / 256);
        CHECKEQ(raw >> 2 & 0xFF, (100 - 14) * 256 / 240);
        CHECKEQ(raw & 3, 2);
    }
    // Arkanoid (NES): the read after a strobe returns the previous conversion.
    {
        Nes nes;
        InputBus bus(nes);
        InputConfig c; c.port[1] = PortDev::ArkanoidNes;
        Asm a; a.hang(); boot(nes, a);
        bus.configure(c);
        HostInput h; h.mouseOn = true; h.mouseX = 255;
        bus.setHost(h);
        InputDevice* p0 = nes.input(0);
        InputDevice* p1 = nes.input(1);
        auto readKnob = [&]() {
            p0->setOut(1); p0->setOut(0);
            uint8_t v = 0;
            for (int i = 0; i < 8; i++) { v = uint8_t(v << 1 | (~p1->read() >> 4 & 1)); p1->clock(); }
            return v;
        };
        readKnob();                    // starts the first conversion
        nes.runCpuCycles(15000);       // ~8 ms
        CHECKEQ(readKnob(), 0xF4);
        h.mouseX = 0; bus.setHost(h);
        nes.runCpuCycles(15000);
        CHECKEQ(readKnob(), 0x54);    // the knob turned during that conversion: its end value counts
        nes.runCpuCycles(15000);
        CHECKEQ(readKnob(), 0x54);
    }
    // Data recorder: record OUT0 activity, play it back on $4016 D1.
    {
        Nes nes;
        InputBus bus(nes);
        InputConfig c; c.exp = ExpDev::FamilyKeyboard; c.dataRecorder = true; c.famicom = true;
        Asm a; a.hang(); boot(nes, a);
        bus.configure(c);
        InputDevice* p0 = nes.input(0);
        bus.tape().record();
        std::vector<int> pattern;
        for (int i = 0; i < 40; i++) {
            int bit = (i * 7 / 3) & 1;
            pattern.push_back(bit);
            p0->setOut(uint8_t(4 | bit));
            nes.runCpuCycles(600);
        }
        bus.tape().stop();
        auto wav = bus.tape().saveWav();
        CHECK(wav.size() > 44);
        DataRecorder other(nes);
        std::string err;
        CHECK(other.loadWav(wav, &err));
        CHECKEQ(other.tape().size(), bus.tape().tape().size());
        bus.tape().play();
        p0->setOut(4);
        int mism = 0;
        for (int i = 0; i < 40; i++) {
            nes.runCpuCycles(300);
            int got = (p0->read() >> 1) & 1;
            if (got != pattern[size_t(i)]) mism++;
            nes.runCpuCycles(300);
        }
        CHECKEQ(mism, 0);
        p0->setOut(0);                  // OUT2 = 0 forces 0
        CHECKEQ(p0->read() & 2, 0);
    }
    // Barcode Battler: first byte of "     4901234567894EPOCH\r\n" padded to 20.
    {
        Nes nes;
        InputBus bus(nes);
        InputConfig c; c.exp = ExpDev::BarcodeBattler; c.famicom = true;
        Asm a; a.hang(); boot(nes, a);
        bus.configure(c);
        CHECK(bus.barcode()->scan("4901234567894"));
        const double bit = 1789772.727 / 1200;
        std::string got;
        uint64_t t0 = nes.cpuCycles();
        for (int ch = 0; ch < 20; ch++) {
            int v = 0;
            for (int b = 0; b < 10; b++) {
                uint64_t target = t0 + uint64_t((ch * 10 + b + 0.5) * bit);
                nes.runCpuCycles(target - nes.cpuCycles());
                int lvl = (nes.input(1)->read() >> 2) & 1;
                if (b == 0) CHECKEQ(lvl, 1);
                else if (b == 9) CHECKEQ(lvl, 0);
                else v |= (lvl ^ 1) << (b - 1);
            }
            got += char(v);
        }
        CHECK(got == "4901234567894EPOCH\r\n");
    }
}

static void testTurboFile() {
    Nes nes;
    InputBus bus(nes);
    InputConfig c; c.exp = ExpDev::TurboFile; c.famicom = true;
    Asm a; a.hang(); boot(nes, a);
    bus.configure(c);
    InputDevice* p0 = nes.input(0);
    InputDevice* p1 = nes.input(1);
    auto reset = [&]() { p0->setOut(0); p0->setOut(2); };
    auto put = [&](int bit) { p0->setOut(uint8_t(6 | bit)); p0->setOut(uint8_t(2 | bit)); };
    auto get = [&]() { int b = (p1->read() >> 2) & 1; put(b); return b; };
    reset();
    const uint8_t msg[3] = {0x00, 0xA5, 0x3C};
    for (uint8_t m : msg) for (int i = 0; i < 8; i++) put(m >> i & 1);   // LSB first
    reset();
    uint8_t back[3] = {};
    for (auto& m : back) for (int i = 0; i < 8; i++) m = uint8_t(m | get() << i);
    CHECKEQ(back[1], 0xA5); CHECKEQ(back[2], 0x3C);
    CHECKEQ(bus.turboFile().data()[1], 0xA5);
    CHECK(bus.turboFile().dirty());
}

static void testDefaults() {
    uint8_t h[16] = {'N', 'E', 'S', 0x1A, 2, 1, 0, 0x08, 0, 0, 0, 0, 0, 0, 0, 0x23};
    std::string how;
    InputConfig c = defaultInputFor(h, true, "Family BASIC (Japan).nes", true, &how);
    CHECK(c.exp == ExpDev::FamilyKeyboard && c.dataRecorder);
    h[15] = 0x01;
    c = defaultInputFor(h, true, "Oeka Kids - Anpanman (Japan).nes", true, &how);
    CHECK(c.exp == ExpDev::OekaKids);              // byte says "standard": title list decides
    c = defaultInputFor(nullptr, false, "Zelda no Densetsu (Japan).fds", true, &how);
    CHECK(c.exp == ExpDev::None && c.port[0] == PortDev::Pad);
    h[15] = 0x08;
    c = defaultInputFor(h, true, "x", false);
    CHECK(c.port[1] == PortDev::Zapper);
    for (int i = 0; i < int(ExpDev::Count); i++) {
        ExpDev e;
        CHECK(parseExpDev(expDevId(ExpDev(i)), e) && e == ExpDev(i));
    }
}

int main() {
    testFourScore();
    testHori4P();
    testFamicomPadsAndMic();
    testFamilyKeyboard();
    testPowerPadAndTrainer();
    testTimedDevices();
    testTurboFile();
    testDefaults();
    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("test_input: all passed\n");
    return 0;
}
