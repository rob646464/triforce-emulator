// FDS unit tests: disk image conversion round trip, timer IRQ timing, drive
// read path through the registers (byte timing, start mark, CRC check), and
// write-back of a rewritten block.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../src/fast/fds.h"

using namespace fast;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

// A plausible disk side: block 1, block 2 (2 files), then two file header/data pairs.
static std::vector<uint8_t> makeSide(uint8_t fileCount = 2) {
    std::vector<uint8_t> s;
    s.push_back(1);
    const char* id = "*NINTENDO-HVC*";
    s.insert(s.end(), id, id + 14);
    for (int i = 0; i < 41; i++) s.push_back(uint8_t(i * 7));      // rest of block 1 (56 bytes total)
    s.push_back(2); s.push_back(fileCount);
    for (int f = 0; f < 2; f++) {
        uint16_t size = uint16_t(f == 0 ? 300 : 17);
        uint8_t hdr[16] = {3, uint8_t(f), uint8_t(f + 0x10), 'F', 'I', 'L', 'E', ' ', ' ', ' ', uint8_t('0' + f),
                           0x00, 0x60, uint8_t(size), uint8_t(size >> 8), 0};
        s.insert(s.end(), hdr, hdr + 16);
        s.push_back(4);
        for (int i = 0; i < size; i++) s.push_back(uint8_t(i * 13 + f));
    }
    s.resize(fdsdisk::kSideSize, 0);
    return s;
}

static void testRoundTrip() {
    auto side = makeSide();
    auto raw = fdsdisk::toRaw(side);
    // Leading gap, then the start mark and block 1.
    CHECK(raw[fdsdisk::kLeadingGapBytes - 1] == 0);
    CHECK(raw[fdsdisk::kLeadingGapBytes] == 0x80);
    CHECK(raw[fdsdisk::kLeadingGapBytes + 1] == 0x01);
    // CRC over start mark + block + stored CRC is zero.
    uint16_t crc = 0;
    for (int i = 0; i < 1 + 56 + 2; i++) crc = fdsdisk::crcUpdate(crc, raw[fdsdisk::kLeadingGapBytes + i]);
    CHECK(crc == 0);
    // Gap then block 2.
    size_t b2 = fdsdisk::kLeadingGapBytes + 1 + 56 + 2 + fdsdisk::kBlockGapBytes;
    CHECK(raw[b2 - 1] == 0 && raw[b2] == 0x80 && raw[b2 + 1] == 0x02 && raw[b2 + 2] == 2);
    std::vector<uint8_t> back;
    CHECK(fdsdisk::fromRaw(raw, back));
    CHECK(back == side);
    // Known CRC-16/KERMIT check value ("123456789" -> $2189).
    uint16_t k = 0;
    for (const char* p = "123456789"; *p; p++) k = fdsdisk::crcUpdate(k, uint8_t(*p));
    CHECK(k == 0x2189);
    // Unformatted side.
    std::vector<uint8_t> blank(fdsdisk::kSideSize, 0);
    CHECK(fdsdisk::fromRaw(fdsdisk::toRaw(blank), back) && back == blank);
}

struct Rig {
    Nes nes;
    common::Cart cart;
    std::unique_ptr<FdsMapper> fds;
    Rig() {
        nes.setFdsBios(std::vector<uint8_t>(8192, 0xEA));
        cart.isFds = true; cart.mapper = 20;
        cart.fdsSides.push_back(makeSide());
        cart.fdsSides.push_back(makeSide(1));
        fds = std::make_unique<FdsMapper>(nes, cart);
    }
    uint8_t rd(uint16_t a) { uint8_t v = 0; fds->cpuRead(a, v); fds->cpuCycle(); return v; }
    void wr(uint16_t a, uint8_t v) { fds->cpuWrite(a, v); fds->cpuCycle(); }
    void idle(int n) { for (int i = 0; i < n; i++) fds->cpuCycle(); }
};

static void testTimer() {
    Rig r;
    r.fds->emulateWatchdog = false;
    // $4022 is ignored while disk I/O is disabled.
    r.wr(0x4020, 5); r.wr(0x4021, 0); r.wr(0x4022, 0x02);
    r.idle(50);
    CHECK(!r.fds->irq());
    r.wr(0x4023, 0x83);
    // One-shot: the write cycle loads 5, then 5,4,3,2,1,0 -> IRQ on the 6th check.
    r.fds->cpuWrite(0x4022, 0x02);
    int cycles = 0;
    while (!r.fds->irq() && cycles < 100) { r.fds->cpuCycle(); cycles++; }
    CHECK(cycles == 6);
    // Acknowledge by reading $4030 (bit 0 set in the value read).
    uint8_t s = r.rd(0x4030);
    CHECK(s & 0x01);
    CHECK(!r.fds->irq());
    r.idle(100);
    CHECK(!r.fds->irq());           // one-shot: no repeat
    // Repeat mode: IRQ every reload+1 cycles.
    r.fds->cpuWrite(0x4022, 0x03);
    std::vector<int> at;
    for (int c = 0; c < 40; c++) {
        r.fds->cpuCycle();
        if (r.fds->irq()) { at.push_back(c); uint8_t v = 0; r.fds->cpuRead(0x4030, v); }
    }
    CHECK(at.size() >= 3 && at[1] - at[0] == 6 && at[2] - at[1] == 6);
    // Writing $4022 with bit 1 clear stops the counter and acknowledges.
    r.fds->cpuWrite(0x4022, 0x01);
    r.idle(50);
    CHECK(!r.fds->irq());
    // Reload 0 with enable: immediate IRQ.
    r.wr(0x4020, 0); r.wr(0x4021, 0);
    r.wr(0x4022, 0x02);
    CHECK(r.fds->irq());
    // Clearing $4023 bit 0 acknowledges.
    r.wr(0x4023, 0x82);
    CHECK(!r.fds->irq());
}

// Wait for the byte-transfer flag ($4030.7); returns cycles waited or -1.
static int waitByte(Rig& r, int limit = 2000) {
    for (int c = 0; c < limit; c++) {
        uint8_t v = 0;
        r.fds->cpuRead(0x4030, v);
        r.fds->cpuCycle();
        if (v & 0x80) return c;
    }
    return -1;
}

static void testDiskRead() {
    Rig r;
    r.fds->emulateWatchdog = false;
    r.wr(0x4023, 0x83);
    CHECK((r.rd(0x4032) & 0x05) == 0);          // inserted, writable (bit 1: not ready yet)
    r.wr(0x4025, 0x2E);                          // motor off, transfer reset, read mode
    r.idle(1000);
    CHECK(r.rd(0x4032) & 0x02);                  // not ready
    r.wr(0x4025, 0x2F);                          // motor on, still in transfer reset: drive waits
    r.idle(FdsMapper::kSpinUpCycles + 100);
    CHECK(r.rd(0x4032) & 0x02);
    r.wr(0x4025, 0x2D);                          // start
    r.idle(FdsMapper::kSpinUpCycles + 10);
    CHECK((r.rd(0x4032) & 0x02) == 0);           // ready, head at the start of the leading gap
    CHECK((r.rd(0x4033) & 0x80) != 0);           // battery good while the motor runs
    // Enable CRC/transfer: the first delivered byte is the block code after the start mark.
    r.wr(0x4025, 0x6D);
    int w = waitByte(r, 1000000);
    CHECK(w > 0);
    CHECK(r.rd(0x4031) == 0x01);
    std::string id;
    std::vector<int> gaps;
    for (int i = 0; i < 14; i++) { gaps.push_back(waitByte(r)); id += char(r.rd(0x4031)); }
    CHECK(id == "*NINTENDO-HVC*");
    // Byte cells are 149 1/3 CPU cycles: polls take 1 cycle and the $4031 read 1 more.
    int total = 0; for (int g : gaps) total += g + 2;
    CHECK(total >= 14 * 149 - 2 && total <= 14 * 150 + 2);
    for (int i = 0; i < 41; i++) { waitByte(r); r.rd(0x4031); }
    // CRC as the BIOS does it ($E706): the first CRC byte arrives, then the
    // CRC bit is set, and the flag is tested when the second one has arrived.
    waitByte(r); r.rd(0x4031);
    r.wr(0x4025, 0x7D);
    waitByte(r); r.rd(0x4031);
    CHECK((r.rd(0x4030) & 0x10) == 0);           // good CRC
    // Next block: drop CRC enable (resets the gap detector), re-enable after the gap starts.
    r.wr(0x4025, 0x2D);
    r.idle(300);
    r.wr(0x4025, 0x6D);
    CHECK(waitByte(r, 100000) > 0);
    CHECK(r.rd(0x4031) == 0x02);
    waitByte(r);
    CHECK(r.rd(0x4031) == 2);
    // Corrupt-CRC detection: corrupt block 3's first data byte in the raw image is not
    // possible through the API, so check the IRQ path instead: byte IRQ when $4025.7 set.
    r.wr(0x4025, 0x7D | 0x80);   // CRC bytes for block 2, IRQ enabled
    int c = 0; while (!r.fds->irq() && c < 1000) { r.fds->cpuCycle(); c++; }
    CHECK(r.fds->irq());
    r.rd(0x4031);
    CHECK(!r.fds->irq());
    CHECK(!r.fds->dirty());
}

static void testDiskWriteBack() {
    Rig r;
    r.fds->emulateWatchdog = false;
    r.wr(0x4023, 0x83);
    r.wr(0x4025, 0x2D);
    r.idle(FdsMapper::kSpinUpCycles + 10);
    r.wr(0x4025, 0x6D);
    waitByte(r, 1000000); r.rd(0x4031);
    for (int i = 0; i < 55; i++) { waitByte(r); r.rd(0x4031); }
    r.wr(0x4025, 0x7D);
    waitByte(r); r.rd(0x4031); waitByte(r); r.rd(0x4031);
    CHECK((r.rd(0x4030) & 0x10) == 0);
    // Rewrite block 2 with a file count of 1: write mode, gap of zeros longer
    // than the old gap, then start mark + block + CRC.
    r.wr(0x4025, 0x29);              // write mode, CRC disabled -> zeros
    int start = r.fds->headPosition();
    while (r.fds->headPosition() < start + fdsdisk::kBlockGapBytes + 8) r.idle(1);
    r.wr(0x4024, 0x80);
    r.wr(0x4025, 0x69);              // CRC enable: $4024 data goes to disk
    waitByte(r); r.wr(0x4024, 0x02);
    waitByte(r); r.wr(0x4024, 0x01);
    waitByte(r);
    r.wr(0x4025, 0x79);              // CRC out
    int p = r.fds->headPosition();
    while (r.fds->headPosition() < p + 2) r.idle(1);
    r.wr(0x4025, 0x2D);              // back to read mode
    CHECK(r.fds->dirty());
    // The raw stream now has the new block 2 with a valid CRC.
    std::vector<uint8_t> side;
    const auto& raw = r.fds->rawSide(0);
    size_t i = fdsdisk::kLeadingGapBytes + 59;
    while (raw[i] == 0) i++;
    CHECK(raw[i] == 0x80 && raw[i + 1] == 0x02 && raw[i + 2] == 0x01);
    uint16_t crc = 0;
    for (int k = 0; k < 5; k++) crc = fdsdisk::crcUpdate(crc, raw[i + k]);
    CHECK(crc == 0);
    auto img = r.fds->exportImage();
    CHECK(img.size() == 2u * fdsdisk::kSideSize);
    CHECK(img[56] == 0x02 && img[57] == 0x01);
    CHECK(img[58] == 0x03);                      // file headers still follow
    CHECK(r.fds->saveRam() != nullptr);
}

// Rewrites blocks with the register sequence and timing of the BIOS
// (WriteBlockType $E6B0, EndOfBlockWrite $E729: the CRC bit stays set for ~890
// cycles) and reads them back like CheckFile.
static void biosWrite(Rig& r, const std::vector<uint8_t>& block) {
    r.wr(0x4025, 0x29);
    r.idle(17900);                               // 10 ms gap
    r.wr(0x4024, 0x00); r.wr(0x4025, 0x69); r.wr(0x4025, 0xE9);
    waitByte(r); r.wr(0x4024, 0x80);
    for (uint8_t b : block) { waitByte(r); r.wr(0x4024, b); }
    waitByte(r); r.wr(0x4024, block[0]);         // (a leftover value that must not reach the disk)
    r.wr(0x4025, 0xF9);
    r.idle(890);
    r.wr(0x4025, 0x2D);
}
static bool biosRead(Rig& r, std::vector<uint8_t>& block, size_t n) {
    r.idle(8950);                                // 5 ms
    r.wr(0x4025, 0x6D); r.wr(0x4025, 0xED);
    block.clear();
    for (size_t i = 0; i < n; i++) { if (waitByte(r, 1000000) < 0) return false; block.push_back(r.rd(0x4031)); }
    waitByte(r); r.rd(0x4031);
    r.wr(0x4025, 0xFD);
    waitByte(r); r.rd(0x4031);
    bool ok = (r.rd(0x4030) & 0x10) == 0;
    r.wr(0x4025, 0x2D);
    return ok;
}
static void testBiosRewrite() {
    Rig r;
    r.fds->emulateWatchdog = false;
    auto restart = [&] {
        r.wr(0x4023, 0x83); r.wr(0x4025, 0x2E); r.idle(1000);
        r.wr(0x4025, 0x2D); r.idle(FdsMapper::kSpinUpCycles + 10);
    };
    const auto side = makeSide();
    std::vector<uint8_t> b, h(side.begin() + 58, side.begin() + 74);
    const size_t size = size_t(h[13] | (h[14] << 8));
    std::vector<uint8_t> data{4};
    for (size_t i = 0; i < size; i++) data.push_back(uint8_t(0xA5 ^ i));
    restart();
    CHECK(biosRead(r, b, 56));
    biosWrite(r, {2, 2});
    CHECK(biosRead(r, b, 16) && b == h);         // the block behind it is intact
    biosWrite(r, data);
    restart();
    CHECK(biosRead(r, b, 56));
    CHECK(biosRead(r, b, 2) && b == (std::vector<uint8_t>{2, 2}));
    CHECK(biosRead(r, b, 16) && b == h);
    CHECK(biosRead(r, b, size + 1) && b == data);
    CHECK(biosRead(r, b, 16));                   // next file
    auto expect = side;
    std::copy(data.begin(), data.end(), expect.begin() + 74);
    auto img = r.fds->exportImage();
    CHECK(std::equal(expect.begin(), expect.end(), img.begin()));
    CHECK(!fdsdisk::savedSideTruncated(expect, side));
    // A damaged byte is reported, and costs no other file in the saved image.
    auto raw = fdsdisk::toRaw(side);
    size_t i = fdsdisk::kLeadingGapBytes;
    for (int blk = 0; blk < 3; blk++) { while (!raw[i]) i++; i += blk == 0 ? 59 : blk == 1 ? 5 : 19; }
    while (!raw[i]) i++;
    raw[i + 5] ^= 0xFF;
    std::vector<uint8_t> out;
    CHECK(!fdsdisk::fromRaw(raw, out));
    size_t diff = 0;
    for (size_t k = 0; k < side.size(); k++) diff += out[k] != side[k];
    CHECK(diff == 1);
    // Files cut off by the old save code are recognised.
    auto cut = side;
    std::fill(cut.begin() + 58, cut.end(), uint8_t(0));
    CHECK(fdsdisk::savedSideTruncated(cut, side));
}

static void testSideSwitch() {
    Rig r;
    r.wr(0x4023, 0x83);
    CHECK(r.fds->currentSide() == 0);
    r.fds->switchSide(1, 1000);
    CHECK((r.rd(0x4032) & 0x07) == 0x07);       // ejected: not inserted, not ready, protected
    r.idle(1000);
    CHECK(r.fds->currentSide() == 1);
    CHECK((r.rd(0x4032) & 0x05) == 0);
    // Mirroring follows $4025 bit 3 (1 = horizontal mirroring).
    r.wr(0x4025, 0x2E | 0x08);
    r.fds->ppuWrite(0x2000, 0x11);
    CHECK(r.fds->ppuRead(0x2400) == 0x11);
    r.wr(0x4025, 0x26);
    CHECK(r.fds->ppuRead(0x2800) == 0x11);
}

static void testAudio() {
    Rig r;
    r.wr(0x4023, 0x83);
    r.wr(0x4089, 0x80);
    for (int i = 0; i < 64; i++) r.wr(uint16_t(0x4040 + i), i < 32 ? 63 : 0);   // square wave
    r.wr(0x4089, 0x00);
    r.wr(0x4080, 0x80 | 32);         // fixed gain 32
    r.wr(0x4087, 0x80);              // mod off
    r.wr(0x4082, 0x00); r.wr(0x4083, 0x02);   // pitch $200
    float mn = 1, mx = -1;
    for (int i = 0; i < 200000; i++) {
        r.fds->cpuCycle();
        if (i > 20000) { float o = r.fds->fdsAudio().output(); mn = std::min(mn, o); mx = std::max(mx, o); }
    }
    // 2 kHz low-pass on a ~218 Hz square: swing close to 2.4x APU square full scale.
    CHECK(mx > 0.2f && mx < 0.37f);
    CHECK(mn < 0.12f);
    uint8_t v = 0;
    r.fds->cpuRead(0x4090, v);
    CHECK((v & 0x3F) == 32);
}

static void testAutoInsert() {
    // Disk-ID match at the BIOS CheckDiskHeader entry ($E445).
    Rig r;
    r.cart.fdsSides[0][21] = 0; r.cart.fdsSides[1][21] = 1;    // side numbers
    r.fds = std::make_unique<FdsMapper>(r.nes, r.cart);
    r.fds->autoInsert = true;
    uint8_t* ram = r.nes.ram();
    ram[0] = 0x00; ram[1] = 0x03;                              // ID at $0300
    for (int i = 0; i < 10; i++) ram[0x300 + i] = 0xFF;        // wildcards...
    ram[0x300 + 6] = 1;                                        // ...except the side number
    r.rd(0xE445);
    CHECK(r.fds->currentSide() == 1 && r.fds->autoInsertCount() == 1);
    ram[0x300 + 6] = 0;
    r.rd(0xE445);
    CHECK(r.fds->currentSide() == 0);
    // Off: nothing happens.
    r.fds->autoInsert = false;
    ram[0x300 + 6] = 1;
    r.rd(0xE445);
    CHECK(r.fds->currentSide() == 0);
    // Tight $4032 polling with the motor off for ~1 s ejects and flips the side.
    r.fds->autoInsert = true;
    r.wr(0x4023, 0x83);
    for (int i = 0; i < 1789773 / 4; i++) { r.rd(0x4032); r.idle(3); }
    CHECK(r.fds->currentSide() == -1 || r.fds->currentSide() == 1);
    r.idle(4000000);
    CHECK(r.fds->currentSide() == 1);
}

static void testMoreDisks() {
    Rig r;
    r.fds->autoInsert = true;
    // A second .fds image: its sides are appended, image 0 stays the save.
    common::Cart second;
    second.isFds = true;
    second.fdsSides.push_back(makeSide(1));
    std::string err;
    int first = r.fds->addDiskImage(second, &err);
    CHECK(first == 2 && r.fds->sideCount() == 3 && r.fds->diskImageCount() == 2);
    CHECK(r.fds->diskImageOfSide(2) == 1 && r.fds->diskImageOfSide(1) == 0);
    common::Cart notFds;
    CHECK(r.fds->addDiskImage(notFds, &err) == -1);
    // The user's hand on the drive turns automatic changes off.
    r.fds->switchSide(first, 10);
    CHECK(!r.fds->autoInsert);
    r.idle(10);
    CHECK(r.fds->currentSide() == 2);
    CHECK(r.fds->exportDiskImage(1).size() == size_t(fdsdisk::kSideSize));
    CHECK(r.fds->exportImage().size() == 2u * fdsdisk::kSideSize);
    // Blank destination disk: formatted, no files.
    int b = r.fds->addBlankDisk(2);
    CHECK(b == 3 && r.fds->sideCount() == 5 && r.fds->diskImageOfSide(4) == 2);
    auto img = r.fds->exportDiskImage(2);
    CHECK(img.size() == 2u * fdsdisk::kSideSize && img[0] == 1 && img[56] == 2 && img[57] == 0 && img[65500 + 21] == 1);
    CHECK(!r.fds->diskImageDirty(2) && !r.fds->dirty());
}

int main() {
    testRoundTrip();
    testTimer();
    testDiskRead();
    testDiskWriteBack();
    testBiosRewrite();
    testSideSwitch();
    testAudio();
    testAutoInsert();
    testMoreDisks();
    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("test_fds: all passed\n");
    return 0;
}
