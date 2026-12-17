// Mapper unit tests: MMC1 serial port (incl. consecutive-write ignore and
// SUROM outer bank), MMC3 IRQ counter with the M2-based A12 filter, and a few
// discrete boards (bus conflicts).
#include <cstdio>
#include <memory>
#include <string>

#include "../src/fast/mappers_api.h"
#include "../src/fast/nes.h"

using namespace fast;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

// PRG where every 8 KiB bank is filled with its bank number.
static common::Cart makeCart(int mapper, int prgKb, int chrKb, int submapper = 0) {
    common::Cart c;
    c.mapper = mapper; c.submapper = submapper;
    c.prg.resize(size_t(prgKb) * 1024);
    for (size_t i = 0; i < c.prg.size(); i++) c.prg[i] = uint8_t(i / 8192);
    if (chrKb) { c.chr.resize(size_t(chrKb) * 1024); for (size_t i = 0; i < c.chr.size(); i++) c.chr[i] = uint8_t(i / 1024); }
    else { c.chrRam = true; c.chr.assign(8192, 0); }
    return c;
}

struct Rig {
    Nes nes;
    common::Cart cart;
    std::unique_ptr<Mapper> m;
    explicit Rig(const common::Cart& c) : cart(c) {
        std::string err;
        m = createMapper(nes, cart, &err);
        if (!m) printf("createMapper: %s\n", err.c_str());
    }
    uint8_t rd(uint16_t a) { uint8_t v = 0xAA; m->cpuRead(a, v); cyc(); return v; }
    void wr(uint16_t a, uint8_t v) { m->cpuWrite(a, v); cyc(); }
    void idle(int n) { for (int i = 0; i < n; i++) cyc(); }
    void cyc() { m->cpuCycle(); nes.testPpuCycle++; }   // (no PPU runs here: give the cart its clock)
    // MMC1 serial write of a 5-bit value with idle cycles between writes.
    void serial(uint16_t a, uint8_t v) { for (int i = 0; i < 5; i++) { wr(a, uint8_t((v >> i) & 1)); idle(2); } }
};

static void testMmc1() {
    Rig r(makeCart(1, 256, 0));
    CHECK(r.m);
    // Power on: PRG mode 3, $C000 fixed to the last bank.
    CHECK(r.rd(0xC000) == 30 && r.rd(0xE000) == 31);
    r.serial(0xE000, 5);
    CHECK(r.rd(0x8000) == 10 && r.rd(0xA000) == 11);
    // Consecutive-cycle writes (RMW): the second is ignored.
    r.wr(0xE000, 0x80); r.idle(2);           // reset shift register
    r.wr(0xE000, 1);                          // bit 0 = 1
    r.m->cpuWrite(0xE000, 0);                 // consecutive cycle -> ignored
    r.idle(3);
    r.wr(0xE000, 1); r.idle(2);               // bit 1
    r.wr(0xE000, 0); r.idle(2);               // bit 2
    r.wr(0xE000, 0); r.idle(2);               // bit 3
    r.wr(0xE000, 0); r.idle(2);               // bit 4 -> value 3
    CHECK(r.rd(0x8000) == 6);
    // Reset bit mid-sequence discards the partial value and forces PRG mode 3.
    r.wr(0xE000, 1); r.idle(2); r.wr(0xE000, 1); r.idle(2);
    r.wr(0x8000, 0x80); r.idle(2);
    r.serial(0xE000, 2);
    CHECK(r.rd(0x8000) == 4);
    // PRG mode 0 (32 KiB): bank 2 -> 16 KiB banks 2,3.
    r.serial(0x8000, 0x00);
    r.serial(0xE000, 2);
    CHECK(r.rd(0x8000) == 4 && r.rd(0xC000) == 6);
    // PRG mode 2: $8000 fixed to first, $C000 switchable.
    r.serial(0x8000, 0x08);
    r.serial(0xE000, 7);
    CHECK(r.rd(0x8000) == 0 && r.rd(0xC000) == 14);
    // PRG-RAM enable (bit 4 of the PRG register, MMC1B): disabled -> open bus.
    r.serial(0xE000, 0x00);
    r.wr(0x6000, 0x5A);
    CHECK(r.rd(0x6000) == 0x5A);
    r.serial(0xE000, 0x10);
    CHECK(r.rd(0x6000) == 0xAA);
    // A RMW instruction writing the old value with bit 7 set resets (Bill & Ted style).
    r.wr(0xE000, 1); r.idle(2);
    r.wr(0xFFFF, 0xFF); r.m->cpuWrite(0xFFFF, 0x7F); r.idle(2);
    r.serial(0xE000, 3);
    CHECK(r.rd(0x8000) == 6);                 // mode 3 after reset

    // SUROM: 512 KiB, CHR register bit 4 selects the 256 KiB half.
    Rig s(makeCart(1, 512, 0));
    CHECK(s.rd(0xC000) == 30);                // last bank of the first half
    s.serial(0xA000, 0x10);
    CHECK(s.rd(0xC000) == 62);
    s.serial(0xE000, 1);
    CHECK(s.rd(0x8000) == 34);
}

// One rendered scanline's worth of PPU address activity for MMC3: background
// at $0000 (A12 low ~85 CPU cycles), then 8 sprite fetches at $1000 with short
// A12-low gaps between them (< 3 M2 edges), then the next line's prefetch.
static void scanline(Rig& r, bool spritesHigh = true) {
    for (int i = 0; i < 85; i++) { r.m->ppuAddress(uint16_t(0x0000 + i * 16)); r.cyc(); }
    for (int s = 0; s < 8; s++) {
        r.m->ppuAddress(0x2000);                      // garbage NT fetch: A12 low
        r.cyc();
        r.m->ppuAddress(spritesHigh ? 0x1000 : 0x0000);
        r.m->ppuAddress(spritesHigh ? 0x1008 : 0x0008);
        r.cyc();
    }
    for (int i = 0; i < 13; i++) { r.m->ppuAddress(0x0000); r.cyc(); }
}

static void testMmc3Irq() {
    Rig r(makeCart(4, 128, 128));
    // Latch 3, reload, enable.
    r.wr(0xC000, 3); r.wr(0xC001, 0); r.wr(0xE001, 0);
    int fired = -1;
    for (int line = 0; line < 10; line++) {
        scanline(r);
        if (r.m->irq() && fired < 0) fired = line;
    }
    // Clocks: line0 reload->3, line1 2, line2 1, line3 0 -> IRQ.
    CHECK(fired == 3);
    // Acknowledge via $E000 (also disables).
    r.wr(0xE000, 0);
    CHECK(!r.m->irq());
    scanline(r); scanline(r); scanline(r); scanline(r);
    CHECK(!r.m->irq());
    // Rev B: latch 0 -> IRQ on every clock while enabled.
    r.wr(0xC000, 0); r.wr(0xC001, 0); r.wr(0xE001, 0);
    scanline(r);
    CHECK(r.m->irq());
    r.wr(0xE000, 0); r.wr(0xE001, 0);
    scanline(r);
    CHECK(r.m->irq());
    r.wr(0xE000, 0);

    // A12 filter: rises after fewer than 3 M2 falling edges are ignored.
    Rig f(makeCart(4, 128, 128));
    f.wr(0xC000, 1); f.wr(0xC001, 0); f.wr(0xE001, 0);
    f.m->ppuAddress(0x0000); f.idle(10);
    f.m->ppuAddress(0x1000); f.idle(1);          // clock 1: reload to 1
    for (int k = 0; k < 20; k++) {               // rapid toggles: 2 M2 edges low each time
        f.m->ppuAddress(0x0000); f.idle(2);
        f.m->ppuAddress(0x1000); f.idle(1);
    }
    CHECK(!f.m->irq());
    f.m->ppuAddress(0x0000); f.idle(3);
    f.m->ppuAddress(0x1000);                     // clock 2: 1 -> 0, IRQ
    CHECK(f.m->irq());

    // MMC3A (submapper 4): reload to 0 without the reload flag does not fire.
    Rig a(makeCart(4, 128, 128, 4));
    a.wr(0xC000, 0); a.wr(0xC001, 0); a.wr(0xE001, 0);
    scanline(a);                                  // reload flag set -> fires (counter 0)
    CHECK(a.m->irq());
    a.wr(0xE000, 0); a.wr(0xE001, 0);
    scanline(a);                                  // counter 0 -> reload 0, old == 0: no IRQ on MMC3A
    CHECK(!a.m->irq());

    // Banking: R6 at $8000, $C000 second-last, mode bit 6 swaps.
    r.wr(0x8000, 6); r.wr(0x8001, 5);
    CHECK(r.rd(0x8000) == 5 && r.rd(0xC000) == 14 && r.rd(0xE000) == 15);
    r.wr(0x8000, 0x46);
    CHECK(r.rd(0x8000) == 14 && r.rd(0xC000) == 5);
    // CHR: R2 = 1 KiB at $1000 (or $0000 with bit 7).
    r.wr(0x8000, 2); r.wr(0x8001, 9);
    CHECK(r.m->ppuRead(0x1000) == 9);
    r.wr(0x8000, 0x82);
    CHECK(r.m->ppuRead(0x0000) == 9);
}

static void testDiscrete() {
    // UxROM with bus conflict (NES 2.0 submapper 2; 0 = unspecified is
    // emulated without, as homebrew relies on that): written value ANDed
    // with the ROM byte at the address.
    Rig u(makeCart(2, 128, 0, 2));
    u.wr(0x8000, 0x07);                           // ROM at $8000 holds 0 -> bank 0
    CHECK(u.rd(0x8000) == 0);
    u.wr(0xC000, 0x03);                           // ROM byte there = 14 (0b1110) -> 3 & 14 = 2
    CHECK(u.rd(0x8000) == 4);
    // CNROM
    Rig c(makeCart(3, 32, 32, 2));
    c.wr(0xFFFF, 0xFF);                           // ROM byte = 3
    CHECK(c.m->ppuRead(0x0000) == 24);
    // AxROM one-screen select
    Rig ax(makeCart(7, 256, 0));
    ax.wr(0x8000, 0x12);
    CHECK(ax.rd(0x8000) == 8);
    ax.m->ppuWrite(0x2000, 0x77);
    CHECK(ax.m->ppuRead(0x2C00) == 0x77 && ax.nes.ciram()[0x400] == 0x77);
    // MMC2 latch: reading $0FE8 switches $0000-$0FFF to the FE bank after the fetch.
    Rig m2(makeCart(9, 128, 128));
    m2.wr(0xB000, 1); m2.wr(0xC000, 2);
    CHECK(m2.m->ppuRead(0x0000) == 8);            // latch starts at FE -> bank 2 (4 KiB) = 1K bank 8
    m2.m->ppuRead(0x0FD8);
    CHECK(m2.m->ppuRead(0x0000) == 4);            // FD -> bank 1
}

static void testN163PrgRam() {
    // Namco 163 PRG-RAM: writable only when $F800 = $4x with the region's protect bit clear.
    common::Cart c = makeCart(19, 128, 128);
    c.prgRamSize = 8192;
    Rig r(c);
    r.wr(0x6010, 0x55);
    CHECK(r.rd(0x6010) == 0x00);                  // protected after reset
    r.wr(0xF800, 0x40);
    r.wr(0x6010, 0x55); r.wr(0x7810, 0x66);
    CHECK(r.rd(0x6010) == 0x55 && r.rd(0x7810) == 0x66);
    r.wr(0xF800, 0x41);                           // protect $6000-$67FF only
    r.wr(0x6010, 0x11); r.wr(0x7810, 0x22);
    CHECK(r.rd(0x6010) == 0x55 && r.rd(0x7810) == 0x22);
}

// ---- boards added for the NES 2.0 mappers (mappers_more*.cpp, mappers_lockon.cpp)
static uint8_t chrBank(Rig& r, uint16_t a) { return r.m->ppuRead(a); }

static void testMoreDiscrete() {
    {   // 62: address latch; A5 = NROM-128, PRG A14-A19 = A8-A13 | A6, CHR = A0-A4:D0-D1
        Rig r(makeCart(62, 2048, 1024));
        r.wr(uint16_t(0x8000 | (5 << 8) | 0x20 | 0x03), 0x02);   // NROM-128 bank 5, CHR (3<<2)|2
        CHECK(r.rd(0x8000) == 10 && r.rd(0xC000) == 10);
        CHECK(chrBank(r, 0x0000) == ((14 * 8) & 0xFF));
        r.wr(uint16_t(0x8000 | (6 << 8)), 0);                      // NROM-256 bank 6 -> 16K banks 6,7
        CHECK(r.rd(0x8000) == 12 && r.rd(0xC000) == 14);
    }
    {   // 136 (JV001): staging -> accumulator -> output on any $8000 write
        Rig r(makeCart(136, 64, 64));
        r.wr(0x4102, 0x15);                      // staging 5, inverter 1x
        r.wr(0x4101, 0x00);                      // invert off
        r.wr(0x4100, 0x00);                      // acc = staging ^ invert = 5
        uint8_t v = 0xC0; r.m->cpuRead(0x4100, v);
        CHECK((v & 0x3F) == ((0x05 | 0x10) & 0x3F) && (v & 0xC0) == 0xC0);
        r.wr(0x8000, 0);                          // output = acc | inverter -> $15: PRG 1, CHR 5
        CHECK(r.rd(0x8000) == 4 && chrBank(r, 0x0000) == 40);
        r.wr(0x4103, 1); r.wr(0x4100, 0); r.wr(0x8000, 0);  // increment mode: acc 6
        CHECK(chrBank(r, 0x0000) == 48);
    }
    {   // 218 (Magic Floor): CIRAM as CHR, A10 from PPU A10/A11/A12/A13 per header wiring
        common::Cart c = makeCart(218, 16, 0);
        c.header[6] = 0x08 | 0x01;               // 1-screen via A13? (four-screen bit + vertical) -> A13
        Rig r(c);
        r.m->ppuWrite(0x0005, 0x77);             // A13=0 -> CIRAM page 0
        r.m->ppuWrite(0x2005, 0x99);             // A13=1 -> CIRAM page 1
        CHECK(r.nes.ciram()[5] == 0x77 && r.nes.ciram()[0x405] == 0x99);
        CHECK(r.m->ppuRead(0x1005) == 0x77);
    }
    {   // 553: $8000-$BFFF reads $3A; 533: CHR A13 from D4, $E000 reads latch nibble
        Rig r(makeCart(553, 16, 8));
        CHECK(r.rd(0x8123) == 0x3A && r.rd(0xC000) == 0);
        Rig q(makeCart(533, 32, 16));
        q.wr(0x8000, 0xF0);                       // bus conflict with ROM byte 0 -> 0
        CHECK(chrBank(q, 0) == 0);
        q.cart.prg[1] = 0xFF; q.wr(0x8001, 0x10);
        CHECK(chrBank(q, 0) == 8);
        CHECK((q.rd(0xE000) & 0x0F) == 1);
    }
    {   // 389 (Caltron 9-in-1): 16 KiB mode when CHR register bit 1 set
        Rig r(makeCart(389, 512, 256));
        r.wr(0x8000 | (3 << 3) | 1, 0);           // 32K bank 3, horizontal
        CHECK(r.rd(0x8000) == 12 && r.rd(0xE000) == 15);
        r.wr(0x9000 | 2, 0);                       // UNROM-like
        r.wr(0xA000 | (2 << 2), 0);                // inner bank 2
        CHECK(r.rd(0x8000) == ((3 << 1 | 2) * 2) && r.rd(0xC000) == ((3 << 1 | 3) * 2));
    }
    {   // 413: PCM ROM read through the serial address, $5000 = PRG 4K bank 1
        common::Cart c = makeCart(413, 256, 128);
        c.misc = {0x11, 0x22, 0x33, 0x44};
        Rig r(c);
        CHECK(r.rd(0x5000) == 0);                 // 8K bank 0 holds 0 everywhere (4K bank 1 = second half)
        r.wr(0xC000, 0x00); r.wr(0xC000, 0x80);   // serial address = 1
        r.wr(0xD000, 0x02);                        // auto-increment
        CHECK(r.rd(0x4800) == 0x22 && r.rd(0xC000) == 0x33);
    }
}

static void testMoreMmc3() {
    {   // 45: outer registers at $6000, written round-robin
        Rig r(makeCart(45, 1024, 1024));
        r.wr(0xA001, 0x80);                        // RAM enabled, not protected
        r.wr(0x6000, 0x00); r.wr(0x6000, 0x20); r.wr(0x6000, 0x0F); r.wr(0x6000, 0x40 | 0x30);   // PRG OR $20, AND $0F; lock
        r.wr(0x8000, 6); r.wr(0x8001, 0x03);
        CHECK(r.rd(0x8000) == 0x23 && r.rd(0xE000) == 0x2F);
        r.wr(0x6000, 0x55);                         // locked: ignored
        CHECK(r.rd(0x8000) == 0x23);
    }
    {   // 555: timer DIP and expiry flag at $5800
        Rig r(makeCart(555, 512, 256));
        auto* x = dynamic_cast<CartExtensions*>(r.m.get());
        CHECK(x && x->dipSwitchCount() == 4);
        CHECK((r.rd(0x5800) & 0x80) == 0);
        r.wr(0x5800, 0x08);                         // start the counter
        CHECK(x->timerSeconds() > 370 && x->timerSeconds() < 380);   // (16 + 4) * 2^25 cycles
        r.wr(0x5000, 0x42); CHECK(r.rd(0x5000) == 0x42 && r.rd(0x6000) != 0x42);   // $5000 = 16 KiB RAM at 8K, not $6000
    }
    {   // 250: register select from A10, value from A0-A7
        Rig r(makeCart(250, 256, 256));
        r.wr(0x8006, 0);                            // A10=0: $8000 <- 6 (select R6)
        r.wr(0x8405, 0);                            // A10=1: $8001 <- 5
        CHECK(r.rd(0x8000) == 5);
    }
}

static void testJyAndFk() {
    {   // 211/90: PRG mode 2 (8 KiB), 4 PRG registers, $C000 multiplier
        Rig r(makeCart(90, 512, 256));
        r.wr(0xD000, 0x02 | 0x04);                 // 8K PRG mode, last bank from reg 3
        for (int i = 0; i < 4; i++) r.wr(uint16_t(0x8000 + i), uint8_t(10 + i));
        CHECK(r.rd(0x8000) == 10 && r.rd(0xA000) == 11 && r.rd(0xC000) == 12 && r.rd(0xE000) == 13);
        r.wr(0x5800, 7); r.wr(0x5801, 9);
        CHECK(r.rd(0x5800) == 63);
    }
    {   // 176: FK23C outer PRG bank in $5001, MMC3 inner banks
        Rig r(makeCart(176, 1024, 512));
        r.wr(0x5010, 0x01);                         // PRG mode 1: 256 KiB inner (registers need A4 = DIP)
        r.wr(0x5011, 0x10);                         // outer 16K unit $10 -> 8K OR $20
        r.wr(0x8000, 6); r.wr(0x8001, 0x02);
        CHECK(r.rd(0x8000) == 0x22 && r.rd(0xE000) == 0x3F);
    }
}

static void testLockOn() {
    {   // Karaoke Studio: cassette slot and microphone bit
        Rig r(makeCart(188, 128, 0));
        auto* x = dynamic_cast<CartExtensions*>(r.m.get());
        CHECK(x && x->hasLockOnSlot() && x->hasMicrophone());
        r.wr(0x8000, 0x00);                          // external
        CHECK(r.rd(0x8000) == 0xAA);                 // no cassette: open bus
        common::Cart cas = makeCart(0, 128, 0);
        for (auto& b : cas.prg) b = uint8_t(b | 0x80);
        CHECK(x->setLockOnCart(&cas, nullptr));
        r.wr(0x8000, 0x02);
        CHECK(r.rd(0x8000) == (0x80 | 4));
        r.wr(0x8000, 0x13);
        CHECK(r.rd(0x8000) == 6 && r.rd(0xC000) == 14);
        CHECK(r.rd(0x6000) == 3);
        x->setMicrophone(1.0f);
        CHECK(r.rd(0x6000) == 7);
    }
    {   // Game Genie: code with compare at $8123
        common::Cart gg = makeCart(0, 16, 8);
        gg.crc32 = 0x2E4CCF46;
        Rig r(gg);
        auto* x = dynamic_cast<CartExtensions*>(r.m.get());
        CHECK(x && x->hasLockOnSlot());
        common::Cart game = makeCart(0, 32, 8);
        game.prg[0x0123] = 0x42;
        CHECK(x->setLockOnCart(&game, nullptr));
        r.wr(0x8001, 0x81); r.wr(0x8002, 0x23); r.wr(0x8003, 0x42); r.wr(0x8004, 0x99);
        r.wr(0x8000, 0x01 | 0x02 | 0x20 | 0x40);    // game mode, code 0 with compare, codes 1-2 off
        CHECK(r.rd(0x8123) == 0x99 && r.rd(0x8124) == 0x00);
    }
    {   // Datach: EAN-13 stream (check digit computed)
        std::vector<uint8_t> m;
        CHECK(eanModules("490123456789", m, nullptr) && m.size() == 32 + 95 + 32);
        CHECK(m[32] == 1 && m[33] == 0 && m[34] == 1);
        CHECK(eanModules("4901234", m, nullptr) && m.size() == 32 + 67 + 32);
        CHECK(!eanModules("12345", m, nullptr));
        Rig r(makeCart(157, 256, 0));
        auto* x = dynamic_cast<CartExtensions*>(r.m.get());
        CHECK(x && x->hasBarcodeReader() && x->scanBarcode("4901234567894", nullptr) && x->barcodeBusy());
        CHECK((r.rd(0x6000) & 0x08) == 0x08);
    }
}

static void testBoardFixes() {
    {   // battery SRAM powers up with the 00 00 00 00 FF FF FF FF pattern
        common::Cart c = makeCart(1, 128, 0); c.battery = true;
        Rig r(c);
        CHECK(r.m->saveRam() && (*r.m->saveRam())[0] == 0x00 && (*r.m->saveRam())[4] == 0xFF);
        CHECK(r.rd(0x6000) == 0x00 && r.rd(0x6004) == 0xFF);
    }
    {   // 30 with 2 MiB PRG and 8 KiB CHR-RAM: 7-bit PRG bank
        common::Cart c = makeCart(30, 2048, 0); c.nes2 = true; c.chrRamSize = 8192;
        for (size_t i = 0; i < c.prg.size(); i++) c.prg[i] = uint8_t(i / 16384);
        c.battery = true;                                   // no bus conflicts, register at $C000+
        Rig r(c);
        r.wr(0xC000, 126);
        CHECK(r.rd(0x8000) == 126 && r.rd(0xC000) == 127);
    }
    {   // 112: PRG-RAM at $6000
        Rig r(makeCart(112, 256, 256));
        r.wr(0x6000, 0x5A);
        CHECK(r.rd(0x6000) == 0x5A);
    }
    {   // 173: $4100 read decoded with mask $E100 (also $4101); S from $4102 bit 3
        Rig r(makeCart(173, 32, 32));
        r.wr(0x4102, 0x0D);                                 // S=1, PPP=5
        r.wr(0x4100, 0);                                    // RRR = PPP
        CHECK((r.rd(0x4101) & 0x0F) == 0x0D);
        r.wr(0x4101, 1);                                    // invert: S ^ V = 0
        CHECK((r.rd(0x4100) & 0x0F) == 0x05);
    }
    {   // 11: bus conflicts, except Raid 2020 (Beta)
        common::Cart c = makeCart(11, 128, 128);
        for (size_t i = 0; i < c.prg.size(); i++) c.prg[i] = uint8_t(i / 32768);   // bank 0 reads 0
        Rig r(c);
        r.wr(0x8000, 0x01);
        CHECK(r.rd(0x8000) == 0);                           // AND with ROM byte 0
        c.crc32 = 0xEB4D468B;
        Rig b(c);
        b.wr(0x8000, 0x01);
        CHECK(b.rd(0x8000) == 1);
    }
}

int main() {
    testMmc1();
    testMmc3Irq();
    testDiscrete();
    testN163PrgRam();
    testMoreDiscrete();
    testMoreMmc3();
    testJyAndFk();
    testLockOn();
    testBoardFixes();
    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("test_mappers: all passed\n");
    return 0;
}
