// The console: 5A22 (65C816 + DMA/HDMA + timers + multiplier + joypads), memory map,
// cartridge, PPUs and sound module, in master clocks (21.477 MHz NTSC, 21.281 MHz PAL).
#pragma once
#include "w65816.h"
#include "ppu.h"
#include "apu.h"
#include "gsu.h"
#include "sa1.h"
#include "chips.h"
#include "cx4.h"
#include "dsp.h"
#include "necdsp.h"
#include "st018.h"
#include "sgb.h"
#include "bsx.h"
#include <memory>
#include <string>
#include <vector>
#include <cstdio>

namespace snes {
struct Cart {
    std::vector<uint8_t> rom, ram; int map = 0; /* 0 LoROM, 1 HiROM, 2 ExHiROM */ bool fast = false, pal = false, testerRam = false, packSlot = false; enum Kind { None, SuperFx, SA1, SDD1, SPC7110, OBC1, SRTC, CX4, BSX, DSP1, DSP2, DSP1A, DSP3, DSP4, ST010, ST011, ST018, SGB, SGB2 } kind = None; std::vector<uint8_t> firmware; uint8_t chip = 0; char title[22] = {};
    static int score(const std::vector<uint8_t>& r, size_t h, int map) {
        if (r.size() < h + 64) return -99; const uint8_t* p = &r[h]; int s = 0; const int m = p[0x15] & ~0x10, rst = p[0x3c] | p[0x3d] << 8; if (rst < 0x8000) return -9;
        const int ck = p[0x1e] | p[0x1f] << 8, cp = p[0x1c] | p[0x1d] << 8; if (ck + cp == 0xffff) s += 4;
        if ((map == 0 && (m == 0x20 || m == 0x22 || m == 0x23)) || (map == 1 && (m == 0x21 || m == 0x2a)) || (map == 2 && m == 0x25)) s += 3;
        const uint8_t op = r[(h & ~size_t(0x7fff)) | (rst & 0x7fff)];
        if (op == 0x78 || op == 0x18 || op == 0x38 || op == 0x9c || op == 0x4c || op == 0x5c) s += 4; else if (op == 0xc2 || op == 0xe2 || op == 0xad || op == 0xae || op == 0xac || op == 0xaf || op == 0xa9 || op == 0xa2 || op == 0xa0 || op == 0x20 || op == 0x22) s += 2; else if (op == 0x00 || op == 0xff || op == 0xcc || op == 0xdb) s -= 6;
        if (p[0x1a] == 0x33) s += 2; if (p[0x17] >= 7 && p[0x17] <= 13) s++; if (p[0x18] < 8) s++; if (p[0x19] < 14) s++; return s;
    }
    // names are UTF-8, or in the system's code page when they are not valid UTF-8
    static FILE* open(const std::string& f) {
        wchar_t w[1024]; if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, f.c_str(), -1, w, 1024) && !MultiByteToWideChar(CP_ACP, 0, f.c_str(), -1, w, 1024)) return nullptr; return _wfopen(w, L"rb");
    }
    static inline std::vector<std::string> folders;   // more places to look for chip programs
    bool load(const std::string& f) {
        FILE* q = open(f); if (!q) return false; fseek(q, 0, SEEK_END); rom.resize(size_t(ftell(q))); rewind(q); const bool ok = fread(rom.data(), 1, rom.size(), q) == rom.size(); fclose(q); if (!ok) return false;
        if ((rom.size() & 0x7fff) == 512) rom.erase(rom.begin(), rom.begin() + 512); if (rom.size() < 0x8000) return false;
        const bool cut = rom.size() & 0x7fff; if (cut) rom.resize((rom.size() + 0x7fff) & ~size_t(0x7fff), 0xff);   // development dumps without the unused end
        const size_t hs[3] = {0x7fc0, 0xffc0, 0x40ffc0}; int best = -100; for (int i = 0; i < 3; i++) { const int s = score(rom, hs[i], i) + (i == 2 ? 4 * (score(rom, hs[i], i) > 0) : 0); if (s > best) best = s, map = i; }
        const uint8_t* h = &rom[hs[map]]; memcpy(title, h, 21); fast = h[0x15] & 0x10; chip = h[0x16]; pal = h[0x19] >= 2 && h[0x19] <= 12; const int k = h[0x18]; if (k && k < 10) ram.assign(size_t(1024) << k, 0xff);
        uint32_t fnv = 2166136261u; for (uint8_t b : rom) fnv = (fnv ^ b) * 16777619u;
        if (fnv == 0xf0dce7c0u) { ram.assign(0x2000, 0); testerRam = true; }   // Nintendo's Control Deck Tester: its self-test needs RAM at 80:8000-9FFF
        packSlot = map == 0 && rom.size() == 0x300000 && h[-14] == 'Z' && h[-11] == 'J';   // 3 MB LoROM board with a memory pack slot
        const int ct = chip & 15, cl = chip >> 4, mm = h[0x15] & ~0x10;
        if (map == 0 && mm == 0x20 && cl == 1 && ct >= 3 && ct <= 10) { kind = SuperFx; const int x = h[0x1a] == 0x33 ? h[-3] : cut ? 6 : 5; ram.assign(size_t(1024) << (x >= 5 && x <= 7 ? x : 6), 0xff); }
        bool sa1Start = false; for (int i = 0; i < 62; i++) sa1Start |= rom[size_t(i)] == 0x8d && !rom[size_t(i + 1)] && rom[size_t(i + 2)] == 0x22;   // no header, but the first instructions set up an SA-1
        if (map == 0 && ((mm == 0x23 && cl == 3) || sa1Start)) { kind = SA1; ram.assign(size_t(1024) << (k && k < 9 ? k : 5), 0xff); }   // header: 00-05 only when the cartridge has none; 32 KB then, harmless
        if (chip == 0xf3 || !memcmp(title, "CX4", 3) || !memcmp(title, "ROCKMAN X2", 10) || !memcmp(title, "MEGAMAN X2", 10)) kind = CX4;
        if (kind == None && !cl && ct >= 3 && ct <= 5 && (mm == 0x20 || mm == 0x21)) kind = !memcmp(title, "DUNGEON MASTER", 14) ? DSP2 : !memcmp(title, "PILOTWINGS", 10) ? DSP1A : !memcmp(title, "SD\xb6\xde\xdd\xc0\xde\xd1GX", 10) ? DSP3 : !memcmp(title, "TOP GEAR 3000", 13) || !memcmp(title, "PLANETS CHAMP TG3000", 20) ? DSP4 : DSP1;
        if (map == 0 && chip == 0xf6) { kind = h[-1] == 1 && !memcmp(title, "2DAN MORITA SHOUGI", 18) ? ST011 : ST010; ram.clear(); } if (map == 0 && chip == 0xf5 && h[-1] == 2) kind = ST018; if (map == 0 && !memcmp(title, "Super GAMEBOY", 13)) kind = title[13] == '2' ? SGB2 : SGB;
        if (map == 0 && !memcmp(title, "Satellaview BS-X", 16)) { kind = BSX; ram.assign(0x8000, 0xff); }
        if (mm == 0x22 && cl == 4) { kind = SDD1; map = 0; }
        if (mm == 0x2a && (chip == 0xf5 || chip == 0xf9)) { kind = SPC7110; map = 1; ram.assign(0x2000, 0xff); }
        if (cl == 2 && mm == 0x20 && ct == 5) { kind = OBC1; ram.assign(0x2000, 0xff); } if (map == 2 && chip == 0x55) kind = SRTC;
        firmware.clear(); if (const char* q = firmwareName(kind)) firmware = extra(std::string(q) + " (Enhancement Chip).bin", f);
        return true;
    }
    // The program of the chip, dumped separately: looked for next to the game and in data/.
    static const char* firmwareName(Kind k) { switch (k) { case DSP1: return "DSP1 B (World)"; case DSP1A: return "DSP1 (World)"; case DSP2: return "DSP2 (World)"; case DSP3: return "DSP3 (Japan)"; case DSP4: return "DSP4 (World)"; case ST010: return "ST010 (Japan, USA)"; case ST011: return "ST011 (Japan)"; case ST018: return "ST018 (Japan)"; case SGB: return "Super Game Boy SGB-CPU (World)"; case SGB2: return "Super Game Boy 2 SGB2-CPU (Japan)"; default: return nullptr; } }
    static std::vector<uint8_t> file(const std::string& f) { std::vector<uint8_t> v; FILE* q = open(f); if (!q) return v; fseek(q, 0, SEEK_END); v.resize(size_t(ftell(q))); rewind(q); if (fread(v.data(), 1, v.size(), q) != v.size()) v.clear(); fclose(q); return v; }
    static std::vector<uint8_t> extra(const std::string& name, const std::string& game) { const size_t c = game.find_last_of("/\\"); auto v = file((c == std::string::npos ? std::string() : game.substr(0, c + 1)) + name); if (v.empty()) v = file("data/" + name); for (size_t i = 0; v.empty() && i < folders.size(); i++) v = file(folders[i] + "/" + name); return v; }
    // address of an offset in a chip set whose size is not a power of two
    static size_t mirror(size_t a, size_t n) { size_t base = 0, m = size_t(1) << 23; while (a >= n) { while (!(a & m)) m >>= 1; a -= m; if (n > m) { n -= m; base += m; } m >>= 1; } return base + a; }
};

struct Snes {
    using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t;
    Cart cart; Ppu ppu; Apu apu; W65816<Snes> cpu{*this}; std::vector<u8> wram = std::vector<u8>(0x20000, 0x55);
    std::unique_ptr<Chip> chip;     // chip in the cartridge, if any
    // ---- controllers. The host sets these between frames.
    enum class Dev : u8 { Pad, None, Mouse, Multitap, SuperScope, Justifier };
    u16 pad[5] = {};                // B Y Select Start Up Down Left Right A X L R, from bit 15 down; 0: port 1, 1: port 2, 1-4: multitap in port 2
    struct Mouse { int dx = 0, dy = 0; u8 buttons = 0; } mouse[2];   // movement since the last time the game asked; 1 left, 2 right
    struct Gun { int x = -1, y = -1; u8 buttons = 0; } gun[2];       // screen dot aimed at; Super Scope: 1 trigger, 2 cursor, 4 turbo, 8 pause; Justifier: 1 trigger, 2 start
    bool missing = false;           // the cartridge's chip needs a program file that was not found
    int hc = 0, vc = 0, field = 0; uint64_t frames = 0; bool pal = false;

    int region = 0;                 // 0 by cartridge, 1 NTSC, 2 PAL; for the next load()
    // what the cartridge keeps without power, RAM first
    std::vector<Chip::Span> battery() { std::vector<Chip::Span> v; const bool work = cart.kind == Cart::SuperFx && ((cart.chip & 15) == 3 || (cart.chip & 15) == 4);   /* the Super FX's own memory, no battery */ if (!cart.ram.empty() && !work) v.push_back({cart.ram.data(), cart.ram.size()}); if (chip) chip->battery(v); return v; }
    // slot: what is plugged into the cartridge itself (Game Boy game for a Super Game Boy, memory pack for the Satellaview)
    bool load(const std::string& f, const std::string& slot = {}) { if (!cart.load(f)) return false; pal = region ? region == 2 : cart.pal; chip.reset(); if (cart.kind == Cart::SuperFx) chip = std::make_unique<Gsu>(cart.rom, cart.ram); else if (cart.kind == Cart::SA1) chip = std::make_unique<Sa1>(cart.rom, cart.ram, pal); else if (cart.kind == Cart::SDD1) chip = std::make_unique<Sdd1>(cart.rom, cart.ram); else if (cart.kind == Cart::SPC7110) chip = std::make_unique<Spc7110>(cart.rom, cart.ram, cart.chip == 0xf9); else if (cart.kind == Cart::OBC1) chip = std::make_unique<Obc1>(cart.ram); else if (cart.kind == Cart::SRTC) chip = std::make_unique<Srtc>(); else if (cart.kind == Cart::CX4) chip = std::make_unique<Cx4>(cart.rom); else if (cart.kind == Cart::BSX) chip = std::make_unique<Bsx>(cart.rom, cart.ram, slot.empty() ? std::vector<u8>() : Cart::file(slot)); else if (cart.kind >= Cart::DSP1) {
            const bool hiRom = cart.map == 1, large = cart.rom.size() > 0x100000;
            if (cart.kind >= Cart::SGB) { if (cart.firmware.size() == 256) { auto g = std::make_unique<Sgb>(cart.kind == Cart::SGB2, pal); memcpy(g->gb.boot, cart.firmware.data(), 256); if (!slot.empty()) g->gb.cart.load(Cart::file(slot)); chip = std::move(g); } }
            else if (cart.kind == Cart::ST018) { if (St018::fits(cart.firmware)) chip = std::make_unique<St018>(cart.firmware, pal); }
            else if (NecDsp::fits(cart.firmware)) chip = std::make_unique<NecDsp>(cart.firmware, cart.kind == Cart::ST010 ? 11000000 : cart.kind == Cart::ST011 ? 15000000 : 7600000, pal, hiRom, large);
            else if (cart.kind == Cart::DSP2) chip = std::make_unique<Dsp2>(false, false); else if (cart.kind == Cart::DSP1 || cart.kind == Cart::DSP1A) chip = std::make_unique<Dsp1>(hiRom, large);   // no program: imitation
            missing = !chip;
        } buildMap(); return true; }
    void power() {
        hc = vc = field = 0; now = 0; apuDone = 0; ppu = Ppu(); ppu.pal = pal; ppu.reset(); apu.target = 0; apu.clock = -apuPhase; apu.reset();
        for (auto& c : ch) c = Chan{}; nmitimen = 0; pio = 0xff; romFast = 8; htime = vtime = 0x1ff; wrmpya = wrdiva = 0xff; wrmpyb = wrdivb = 0xff; rddiv = rdmpy = 0; mulN = divN = 0; dmaOn = hdmaOn = 0;
        nmiLine = nmiHold = nmiTr = nmiValid = irqLine = irqHold = irqTr = irqValid = false; snapN = snapI = irqLock = false; dmaActive = dmaPend = hdmaPend = false; refreshed = hdmaInit = hdmaRan = false; refreshPos = 538; hdmaInitPos = 12; nextEv = 0; dmaMark = 0; seen = Seen{}; marks = 1; joyN = 99; lineLen = 1364; dmaAt = -1;
        if (chip) { chip->power(); buildMap(); chipMap(); }
        cpu.reset();
    }
    // The reset button. Memory (work, video, sound, cartridge), the DMA registers and most picture registers keep their contents.
    void reset() {
        auto p = std::make_unique<Ppu>(ppu); Chan c[8]; memcpy(c, ch, sizeof c); power(); ppu = *p; ppu.resetPin(); ppu.lineStart();
        for (int i = 0; i < 8; i++) { ch[i] = c[i]; ch[i].done = ch[i].xfer = false; }
    }
    // The sound side runs from its own crystal, so on a console its phase at power-on is random. Some games have races
    // that go wrong at a few phases: Wolverine - Adamantium Rage (USA) writes a command as two bytes, the sound program reads
    // both at once, and a read in between hangs the game (3 of 64 phases without input; button timing matters too).
    int apuPhase = 5;   // half SPC700 cycles
    void runFrame() { const uint64_t f = frames; int64_t guard = now + 4000000; const size_t a = apu.audio.size(); while (frames == f && now < guard) step(); syncApu(); if (chip && cart.kind >= Cart::SGB) mixSgb(a); }
    // The Game Boy's sound joins the console's after both converters. The level is an assumption.
    void mixSgb(size_t from) { chip->runTo(now); auto& g = static_cast<Sgb&>(*chip).audio; const size_t n = std::min(g.size(), apu.audio.size() - from); for (size_t i = 0; i < n; i++) apu.audio[from + i] = int16_t(std::clamp(int(apu.audio[from + i]) + int(g[i] * 24.0f), -32768, 32767)); g.erase(g.begin(), g.begin() + long(n)); }
    // ---------------------------------------------------------------- save states
    std::vector<u8> saveState() {
        const size_t a = apu.audio.size(); apu.hold = true; while (!apu.resting) { syncApu(); if (!apu.resting) step(); } apu.hold = false; if (chip && cart.kind >= Cart::SGB) mixSgb(a);   // runs on for a few instructions at most
        State s; u32 h[4] = {0x53535948, stateLayout(), romSum(), 0}; s.raw(h, sizeof h); all(s); const u32 c = sum(s.d, 16); memcpy(&s.d[12], &c, 4); return std::move(s.d);
    }
    // false: not a state of this game and this version; nothing changed then
    bool loadState(const std::vector<u8>& d) {
        if (d.size() < 16) return false; u32 h[4]; memcpy(h, d.data(), 16); if (h[0] != 0x53535948 || h[1] != stateLayout() || h[2] != romSum() || h[3] != sum(d, 16)) return false;
        State now_; all(now_); State s; s.d = d; s.at = 16; s.saving = false; all(s); const bool ok = s.ok && s.at == d.size(); if (!ok) { now_.saving = false; now_.at = 0; all(now_); }
        buildMap(); if (chip) chipMap(); return ok;
    }
    void all(State& s) { s.vec(wram); s.vec(cart.ram); ppu.state(s); apu.state(s); cpu.state(s); s.tail(*this, hc, page); if (chip) chip->state(s); }
    static u32 sum(const std::vector<u8>& d, size_t from) { u32 a = 1, b = 0; for (size_t i = from; i < d.size(); i++) { a += d[i]; b += a; } return a ^ (b << 16 | b >> 16); }
    u32 romSum() const { return sum(cart.rom, 0); }
    u32 stateLayout() const { u32 v = 2166136261u; for (size_t n : {sizeof(Snes), sizeof(Ppu), sizeof(Apu), sizeof(Sdsp), sizeof(Gsu), sizeof(Sa1), sizeof(Sgb), sizeof(Bsx), sizeof(Cx4), sizeof(NecDsp), sizeof(St018), sizeof(Spc7110), size_t(kStateVersion)}) v = (v ^ u32(n)) * 16777619u; return v; }
    static constexpr int kStateVersion = 2;   // count up when a member changes its meaning but not its size
    void step() {
        if (cpu.stopped) { if (quiet()) skip(6); idle(); return; }
        if (cpu.waiting) { if (quiet()) skip(6); wait(); if (cpu.waiting) return; }
        else if (snapN || snapI) {
            if (snapN) { snapN = false; nmiTr = false; nextEv = 0; marks++; cpu.interrupt(0xffea, 0xfffa); return; }
            snapI = false; irqTr = false; nextEv = 0; marks++; if (!(cpu.pollI & 4)) { cpu.interrupt(0xffee, 0xfffe); return; }
        }
        if (snapN || snapI) return;
        const u16 from = cpu.pc; cpu.step(); if (u16(from - cpu.pc) < 24) loopEnd();
    }
    // Waiting loops. When a short loop comes back to the same instruction with every register as before, having written
    // nothing and read only memory, each further pass does exactly the same until the next event of the line. Those
    // passes are skipped by moving the clock. marks counts everything that breaks this: writes, registers, events, DMA.
    struct Seen { int64_t at = 0; u32 marks = 0; u16 a, x, y, s, d, pc; u8 db, pb, p, pollI, mdr; bool e; } seen; u32 marks = 0; bool noSkip = false; uint64_t skipped = 0;
    void loopEnd() {
        const Seen n{now, marks, cpu.a, cpu.x, cpu.y, cpu.s, cpu.d, cpu.pc, cpu.db, cpu.pb, cpu.p, cpu.pollI, mdr, cpu.e}; const Seen& o = seen;
        if (o.marks == n.marks && o.pc == n.pc && o.a == n.a && o.x == n.x && o.y == n.y && o.s == n.s && o.d == n.d && o.db == n.db && o.pb == n.pb && o.p == n.p && o.pollI == n.pollI && o.mdr == n.mdr && o.e == n.e && quiet()) skip(int(now - o.at));
        seen = n; seen.at = now;
    }
    bool quiet() const { return !noSkip && !(nmiTr | irqTr | snapN | snapI | irqLock | dmaActive) && !(mulN | divN) && (!chip || (!chip->busy && !chip->irq && !chip->remap)); }
    void skip(int pass) { const int end = nextEv < dmaAt ? nextEv : dmaAt, k = pass > 0 ? (end - hc - 1) / pass : 0; if (k > 0) { hc += k * pass; now += k * pass; skipped += uint64_t(k) * unsigned(pass); } }

    // ---------------------------------------------------------------- CPU bus
    u8 read(u32 a) {
        poll(); if (chip) chip->cpuAddr = a; const Page& p = page[a >> 13]; const int sp = p.speed > 0 ? p.speed : p.speed ? romFast : ioSpeed(a); unit = sp; dmaEdge(); advance(sp - 4);
        mdr = p.r ? p.r[a & 0x1fff] : ioRead(a); advance(4); alu(); return mdr;
    }
    void write(u32 a, u8 v) {
        marks++; poll(); if (chip) chip->cpuAddr = a; alu(); const Page& p = page[a >> 13]; const int sp = p.speed > 0 ? p.speed : p.speed ? romFast : ioSpeed(a); unit = sp; dmaEdge(); advance(sp);
        mdr = v; if (p.w) p.w[a & 0x1fff] = v; else if (!p.r || p.io) ioWrite(a, v);
    }
    void idle() { poll(); unit = 6; dmaEdge(); advance(6); alu(); }
    void idleLast(u32 a) { if (!irqLock && (nmiTr || irqTr || (chip && chip->irq))) read(a); else idle(); }
    void wait() { idle(); if (snapN || snapI) { const bool n = snapN, i = snapI; cpu.waiting = false; idle(); snapN = n; snapI = i; } }
    u8 peek(u32 a) const { const Page& p = page[a >> 13 & 2047]; return p.r ? p.r[a & 0x1fff] : 0; }
    void syncApu() {
        const int64_t t = int64_t((__int128)now * 2050560 / (pal ? 21281370 : 21477273)); apu.runTo(t);
    }
    int64_t now = 0;

private:
    struct Page { const u8* r = nullptr; u8* w = nullptr; signed char speed = 0; /* 0 by address, -1 ROM speed */ bool io = false; } page[2048];
    u8 mdr = 0; int unit = 8, romFast = 8; int64_t apuDone = 0;
    u8 nmitimen = 0, pio = 0xff; int htime = 0x1ff, vtime = 0x1ff; u32 wramAddr = 0;
    u8 wrmpya = 0xff, wrmpyb = 0xff, wrdivb = 0xff; u16 wrdiva = 0xffff, rddiv = 0, rdmpy = 0; u32 shift = 0; int mulN = 0, divN = 0;
    bool nmiLine, nmiHold, nmiTr, nmiValid, irqLine, irqHold, irqTr, irqValid, snapN, snapI, irqLock;
    bool dmaActive, dmaPend, hdmaPend, hdmaMode = false, refreshed, hdmaInit, hdmaRan; int refreshPos, hdmaInitPos, lineLen = 1364, prevLen = 1364; int64_t dmaMark = 0; int nextEv = 0;
    int joyN = 99; u16 joy[4] = {}; bool joyLatch = false, joyAuto = false;
    struct Port { Dev dev = Dev::Pad; bool latched = false, trig = false, turboHeld = false, pauseHeld = false, turbo = false; int n = 0, n2 = 0, speed = 0; u32 bits = 0xffff; } port[2]; int gunNow = 0, gunHc = -1;

    // ---------------------------------------------------------------- map
    void buildMap() {
        auto rom = [&](size_t off) { return &cart.rom[Cart::mirror(off, cart.rom.size()) & ~size_t(0x1fff)]; }; const size_t rn = cart.ram.size();
        for (int b = 0; b < 256; b++) for (int k = 0; k < 8; k++) {
            Page& p = page[b * 8 + k]; p = Page{}; const bool hiBank = b & 0x80; const int lb = b & 0x7f; p.speed = hiBank ? -1 : 8;
            if (b == 0x7e || b == 0x7f) { p.r = p.w = &wram[size_t((b & 1) << 16 | k << 13)]; p.speed = 8; continue; }
            if (lb < 0x40 && k < 4) {
                p.speed = 8; if (k == 0) { p.r = p.w = wram.data(); continue; } if (k < 3) { p.speed = 0; continue; }
                if (cart.map && lb >= 0x20 && rn) { p.r = p.w = &cart.ram[(size_t(lb & 31) << 13) & (rn - 1)]; if (rn < 0x2000) { p.r = p.w = nullptr; p.io = true; } } continue;
            }
            if (cart.map == 0) {
                if (lb >= 0x70 && k < 4 && rn) { p.speed = 8; if (hiBank) p.speed = -1; if (rn >= 0x2000) p.r = p.w = &cart.ram[(size_t(lb & 15) << 15 | size_t(k) << 13) & (rn - 1)]; else p.io = true; continue; }
                if (cart.testerRam && b == 0x80 && k == 4) { p.r = p.w = cart.ram.data(); continue; }
                // banks 00-1F: first MB, 20-3F and A0-BF: second, 80-9F: third, C0-EF: the (empty) slot
                if (cart.packSlot) { if (b >= 0xc0) continue; p.r = rom(size_t(b >= 0x80 && b < 0xa0 ? lb + 0x40 : lb) << 15 | size_t(k & 3) << 13); continue; }
                p.r = rom(size_t(lb) << 15 | size_t(k & 3) << 13);
            } else { size_t off = size_t(b & 0x3f) << 16 | size_t(k) << 13; if (cart.map == 2 && !hiBank) off |= 0x400000; p.r = rom(off); }
        }
    }
    int ioSpeed(u32 a) const { const int k = a & 0xffff; return k < 0x4000 ? 6 : k < 0x4200 ? 12 : 6; }
    u8* smallRam(u32 a) { const size_t n = cart.ram.size(); if (!n || n >= 0x2000) return nullptr; const int b = a >> 16 & 0x7f, k = a & 0xffff; return (cart.map ? b >= 0x20 && b < 0x40 && k >= 0x6000 && k < 0x8000 : b >= 0x70 && k < 0x8000) ? &cart.ram[k & (n - 1)] : nullptr; }

    // ---------------------------------------------------------------- time
    void advance(int n) {
        now += n; irqLock = false; if (hc + n < nextEv) { hc += n; return; }
        advanceSlow(n);
    }
    __attribute__((noinline)) void advanceSlow(int n) {
        marks++;
        for (; n > 0; n -= 2) { hc += 2; tick(); }
        if (!refreshed && hc >= refreshPos) { refreshed = true; nextEv = 0; refresh(); }
        schedule();
    }
    void refresh() { for (int i = 0; i < 5; i++) { advance(6); alu(); advance(2); } }
    void tick() {
        if (hc >= lineLen) newLine();
        if (hc & 2) pollLines();
        if (hc == gunHc && (pio & 0x80)) ppu.latch(hdot(), vc);
        if (hc == 1112) ppu.lineEnd();
        if (joyN < 34 && ((cpuCtr0() & 127) == 0)) joyStep();
    }
    int64_t cpuCtr0() const { return frameClock + lineClock + hc; }
    int64_t frameClock = 0, lineClock = 0;
    void newLine() {
        hc -= lineLen; lineClock += lineLen; prevLen = lineLen; vc++;
        int lines = pal ? 312 : 262; if (ppu.interlace() && !field) lines++;
        if (vc == lines) { vc = 0; field ^= 1; ppu.field = field; ppu.frameStart(); frames++; }
        lineLen = !pal && !ppu.interlace() && field && vc == 240 ? 1360 : pal && ppu.interlace() && field && vc == 311 ? 1368 : 1364;
        ppu.v = vc; ppu.lineStart(); if (vc == ppu.vdisp()) { ppu.vblankStart(); joyN = 0; }
        refreshed = false; refreshPos = 538 - int(now & 7); if (vc == 0) { hdmaInit = false; hdmaInitPos = 12 + int(now & 7); for (auto& c : ch) c.done = c.xfer = false; } hdmaRan = vc >= ppu.vdisp(); dmaPlan(); syncApu(); aimGun();
    }
    // positions up to 10 clocks ago, as the interrupt logic sees them
    int vAgo(int n) const { return hc >= n ? vc : vc ? vc - 1 : (pal ? 311 : 261) + (ppu.interlace() && field); }   // field has just changed: the longer one was field 0
    int hAgo(int n) const { return hc >= n ? hc - n : hc - n + prevLen; }
    void pollLines() {
        if (nmiHold) { nmiHold = false; if (nmitimen & 0x80) nmiTr = true; }
        const bool nv = vAgo(2) >= ppu.vdisp(); if (nv && !nmiValid) nmiLine = nmiHold = true; else if (!nv && nmiValid) nmiLine = false; nmiValid = nv;
        irqHold = false; if (irqLine && (nmitimen & 0x30)) irqTr = true;
        bool iv = nmitimen & 0x30; if (iv && (nmitimen & 0x20) && vAgo(10) != vtime) iv = false; if (iv && (nmitimen & 0x10) && hAgo(10) != (htime + 1) * 4) iv = false; if (iv && vc && vAgo(6) == 0 && false) iv = false;
        if (iv && !irqValid) irqLine = irqHold = true; irqValid = iv;
    }
    // next clock of this line where anything above can change; before it, advance() only adds
    void schedule() {
        int e = lineLen - 8; auto at = [&](int x) { if (x > hc && x < e) e = x; };
        if (hc < 24 || nmiHold || irqHold || nmiTr || (irqLine && (nmitimen & 0x30) && !irqTr) || joyN < 34) { nextEv = 0; return; }
        if (!refreshed) at(refreshPos); at(1112); at(gunHc);
        if (nmitimen & 0x10) { const int t = (htime + 1) * 4 + 10; if (hc >= t - 8 && hc <= t + 8) { nextEv = 0; return; } at(t - 8); }
        if (hc >= e) { nextEv = 0; return; } nextEv = e;
    }
    void poll() { if (chip) { if (chip->busy) chip->runTo(now); if (chip->remap) chipMap(); } snapN = !irqLock && nmiTr; snapI = !irqLock && (irqTr || (chip && chip->irq)); }
    // While the Super FX has the ROM or RAM the console must ask it for every byte; otherwise it reads the memory itself.
    void chipMap() {
        chip->remap = false;
        if (cart.kind == Cart::SA1) { auto& c = static_cast<Sa1&>(*chip); for (int b = 0; b < 256; b++) for (int k = 0; k < 8; k++) { const u32 a = u32(b) << 16 | u32(k) << 13; Page& p = page[b * 8 + k]; if (Sa1::isRom(a)) { p.r = b == 0 && k == 7 ? nullptr : &cart.rom[Cart::mirror(c.romAt(a), cart.rom.size()) & ~size_t(0x1fff)]; p.w = nullptr; } else if ((b & 0xc0) == 0x40 && b < 0x7e || (!(b & 0x40) && k == 3)) { p.r = p.w = nullptr; p.io = true; p.speed = 8; } } return; }
        if (cart.kind == Cart::SDD1) { auto& c = static_cast<Sdd1&>(*chip); for (int b = 0xc0; b < 256; b++) for (int k = 0; k < 8; k++) { Page& p = page[b * 8 + k]; p.r = &cart.rom[Cart::mirror(c.romAt(u32(b) << 16 | u32(k) << 13), cart.rom.size()) & ~size_t(0x1fff)]; p.w = nullptr; } return; }
        if (cart.kind == Cart::SPC7110) { auto& c = static_cast<Spc7110&>(*chip); for (int b = 0; b < 256; b++) { if (b == 0x7e || b == 0x7f) continue; for (int k = 0; k < 8; k++) { Page& p = page[b * 8 + k]; if ((b & 0xc0) == 0xc0 || (!(b & 0x40) && k >= 4)) { const u32 o = c.romAt(u32(b) << 16 | u32(k) << 13); static const u8 none[0x2000] = {}; p.r = o == ~0u ? none : &cart.rom[o]; p.w = nullptr; } else if ((b & 0x40) || k == 3) { p.r = p.w = nullptr; p.io = true; } } } return; }
        if (cart.kind >= Cart::DSP1 && cart.kind < Cart::ST018) { for (int b = 0; b < 256; b++) for (int k = 0; k < 8; k++) { const u32 a = u32(b) << 16 | u32(k) << 13; if (b != 0x7e && b != 0x7f && chip->owns(a)) { Page& p = page[b * 8 + k]; p.r = p.w = nullptr; p.io = true; } } return; }
        if (cart.kind == Cart::OBC1 || cart.kind == Cart::CX4 || cart.kind >= Cart::SGB) { for (int b = 0; b < 256; b++) if (!(b & 0x40)) { Page& p = page[b * 8 + 3]; p.r = p.w = nullptr; p.io = true; } return; }
        if (cart.kind == Cart::BSX) { auto& c = static_cast<Bsx&>(*chip); for (int b = 0; b < 256; b++) if (b != 0x7e && b != 0x7f) for (int k = b & 0x40 ? 0 : 3; k < 8; k++) { const u32 a = u32(b) << 16 | u32(k) << 13; Page& p = page[b * 8 + k]; p.r = c.page(a, p.w); p.io = !p.w; } return; }
        if (cart.kind != Cart::SuperFx) return; auto& g = static_cast<Gsu&>(*chip); const bool ro = g.romTaken(), ra = g.ramTaken();
        for (int b = 0; b < 256; b++) { const int lb = b & 0x7f; for (int k = 0; k < 8; k++) { Page& p = page[b * 8 + k];
            if ((lb < 0x40 && k >= 4) || (lb >= 0x40 && lb < 0x60)) { const size_t o = lb < 0x40 ? size_t(lb) << 15 | size_t(k & 3) << 13 : size_t(lb & 31) << 16 | size_t(k) << 13; p.r = ro ? nullptr : &cart.rom[Cart::mirror(o, cart.rom.size()) & ~size_t(0x1fff)]; p.w = nullptr; }
            else if ((lb < 0x40 && k == 3) || (lb >= 0x70 && lb < 0x74)) { u8* q = &cart.ram[(lb < 0x40 ? 0 : size_t(lb & 1) << 16 | size_t(k) << 13) & (cart.ram.size() - 1)]; p.r = p.w = ra ? nullptr : q; } } }
    }

    // ---------------------------------------------------------------- multiplier, one step per CPU cycle
    void alu() {
        if (!(mulN | divN)) return;
        if (mulN) { mulN--; if (rddiv & 1) rdmpy = u16(rdmpy + shift); rddiv >>= 1; shift <<= 1; }
        if (divN) { divN--; rddiv = u16(rddiv << 1); shift >>= 1; if (rdmpy >= shift) { rdmpy = u16(rdmpy - shift); rddiv |= 1; } }
    }

    // ---------------------------------------------------------------- joypads
    // Reading starts with a pulse on the latch line; then each clock brings the next bit on two data lines per port.
    void portLatch(int i, bool l) {
        Port& d = port[i]; if (d.latched == l) return; d.latched = l; d.n = d.n2 = 0; const Gun* g = gun;
        switch (d.dev) {
        case Dev::Pad: if (!l) d.bits = u32(pad[i]) << 16 | 0xffff; break;
        case Dev::Mouse: if (l) { Mouse& m = mouse[i]; auto mag = [&](int v) { v = v < 0 ? -v : v; if (d.speed == 1) v = v * 3 / 2; else if (d.speed == 2) v *= 2; return u32(v > 127 ? 127 : v); };
            d.bits = u32(m.buttons >> 1 & 1) << 23 | u32(m.buttons & 1) << 22 | u32(d.speed) << 20 | 1u << 16 | u32(m.dy < 0) << 15 | mag(m.dy) << 8 | u32(m.dx < 0) << 7 | mag(m.dx); m.dx = m.dy = 0; } break;
        case Dev::SuperScope: if (!l) { const u8 b = g->buttons; const bool off = g->x < 0 || g->x > 255 || g->y < 0 || g->y >= ppu.vdisp() - 1;
            if ((b & 4) && !d.turboHeld) d.turbo = !d.turbo; d.turboHeld = b & 4; const bool t = (b & 1) && (d.turbo || !d.trig), p = (b & 8) && !d.pauseHeld; d.trig = b & 1; d.pauseHeld = b & 8;
            d.bits = u32(t && !off) << 31 | u32(b >> 1 & 1) << 30 | u32(d.turbo) << 29 | u32(p) << 28 | u32(off) << 25 | 0xffffff; } break;
        case Dev::Justifier: if (!l) { gunNow ^= 1; d.bits = 0x000e5500 | u32(g[0].buttons & 1) << 7 | u32(g[1].buttons & 1) << 6 | u32(g[0].buttons >> 1 & 1) << 5 | u32(g[1].buttons >> 1 & 1) << 4 | u32(gunNow) << 3; } break;
        default: break;
        }
    }
    u8 portClock(int i) {   // the two data lines, then one clock
        Port& d = port[i];
        switch (d.dev) {
        case Dev::None: return 0;
        case Dev::Pad: if (d.latched) return u8(pad[i] >> 15); break;
        case Dev::Mouse: if (d.latched) { d.speed = (d.speed + 1) % 3; d.bits = (d.bits & ~(3u << 20)) | u32(d.speed) << 20; return 0; } break;
        case Dev::Multitap: { if (d.latched) return 2; const bool hi = pio & (i ? 0x80 : 0x40); int& n = hi ? d.n : d.n2; const int k = n; if (n < 16) n++; if (k >= 16) return 3; const u16 *q = pad + (hi ? 1 : 3); return u8((q[0] >> (15 - k) & 1) | (q[1] >> (15 - k) & 1) << 1); }
        default: if (d.latched) return u8(d.bits >> 31);
        }
        const u8 v = u8(d.bits >> 31); d.bits = d.bits << 1 | 1; return v;
    }
    // A light gun pulls the latch line of port 2 when the beam lights the spot it sees, which stores the beam position.
    void aimGun() {
        const Dev d = port[1].dev; const Gun& g = gun[d == Dev::Justifier ? gunNow : 0]; gunHc = (d == Dev::SuperScope || d == Dev::Justifier) && g.x >= 0 && g.x < 256 && g.y >= 0 && vc == g.y + 1 && vc < ppu.vdisp() ? (g.x + 24) * 4 : -1;
    }
    // The automatic reading, in steps of 128 clocks: latch line high for two, a pause of one, then a bit every second one:
    // 4224 clocks (documented total; pulse widths from the pads' documented signals). While the line is high extra clocks do nothing.
    void joyStep() {
        if (vc < ppu.vdisp()) { joyN = 99; return; }
        if (joyN == 0) { if ((cpuCtr0() & 255) || (vc == ppu.vdisp() && hc < 130)) return; joyAuto = nmitimen & 1; if (joyAuto) for (int i = 0; i < 2; i++) { joy[i] = joy[i + 2] = 0; portLatch(i, true); } }
        else if (joyAuto && joyN == 2) for (int i = 0; i < 2; i++) portLatch(i, joyLatch);
        else if (joyAuto && joyN >= 3 && (joyN & 1)) for (int i = 0; i < 2; i++) { const u8 v = portClock(i); joy[i] = u16(joy[i] << 1 | (v & 1)); joy[i + 2] = u16(joy[i + 2] << 1 | v >> 1); }
        joyN++;
    }
    bool strobe() const { return joyLatch || (joyAuto && (joyN == 1 || joyN == 2)); }
public:
    u16 joyWord(int i) const { return joy[i]; }   // what the automatic reading found
    void plug(int i, Dev d) { if (port[i].dev != d) { port[i] = Port{}; port[i].dev = d; } }
private:

    // ---------------------------------------------------------------- registers
    int hdot() const { return lineLen == 1360 ? hc >> 2 : (hc - ((hc > 1292) << 1) - ((hc > 1310) << 1)) >> 2; }
    u8 ioRead(u32 a) {
        marks++;
        if (chip && chip->owns(a)) { chip->runTo(now); const u8 v = chip->read(a, mdr); return v; }
        if (u8* q = smallRam(a)) return *q; if ((a >> 16 & 0x7f) >= 0x40) return mdr; const int k = a & 0xffff;
        if (k >= 0x2100 && k < 0x2200) return bRead(k & 0xff);
        if (k == 0x4016 || k == 0x4017) { const int i = k & 1; return u8((mdr & (i ? 0xe0 : 0xfc)) | portClock(i) | (i ? 0x1c : 0)); }
        if (k >= 0x4200 && k < 0x4220) switch (k & 31) {
            case 0x10: { const u8 v = u8(nmiLine << 7 | (mdr & 0x70) | 2); if (!nmiHold) nmiLine = false; nextEv = 0; return v; }
            case 0x11: { const u8 v = u8(irqLine << 7 | (mdr & 0x7f)); if (!irqHold) irqLine = irqTr = false; nextEv = 0; return v; }
            case 0x12: return u8((vc >= ppu.vdisp()) << 7 | (hc <= 2 || hc >= 1096) << 6 | (mdr & 0x3e) | (joyAuto && joyN >= 1 && joyN < 34));
            case 0x13: return pio; case 0x14: return u8(rddiv); case 0x15: return u8(rddiv >> 8); case 0x16: return u8(rdmpy); case 0x17: return u8(rdmpy >> 8);
            case 0x18: case 0x19: case 0x1a: case 0x1b: case 0x1c: case 0x1d: case 0x1e: case 0x1f: return u8(joy[(k - 0x4218) >> 1] >> (k & 1) * 8); default: return mdr; }
        if (k >= 0x4300 && k < 0x4380) { const Chan& c = ch[k >> 4 & 7]; switch (k & 15) { case 0: return c.ctl; case 1: return c.b; case 2: return u8(c.a); case 3: return u8(c.a >> 8); case 4: return c.ab; case 5: return u8(c.n); case 6: return u8(c.n >> 8); case 7: return c.ib; case 8: return u8(c.ha); case 9: return u8(c.ha >> 8); case 10: return c.lines; case 11: case 15: return c.spare; default: return mdr; } }
        return mdr;
    }
    u8 bRead(int k) {
        if (k < 0x40) { if (k == 0x37 && (pio & 0x80)) ppu.drawTo((hc - 88) >> 2); return ppu.read(k, mdr, hdot(), vc, pio & 0x80); }
        if (k < 0x80) { syncApu(); return apu.out[k & 3]; } if (k == 0x80) { const u8 v = wram[wramAddr]; wramAddr = (wramAddr + 1) & 0x1ffff; return v; } return mdr;
    }
    void bWrite(int k, u8 v) {
        if (k < 0x34) { if (k < 0x16 || k > 0x19) ppu.drawTo((hc - 88) >> 2); if (k < 2 || k == 0x33) ppu.objTo((hc - 1 - ((hc > 1296) << 1) - ((hc > 1314) << 1)) >> 2); ppu.write(k, v); return; }
        if (k >= 0x40 && k < 0x80) { syncApu(); apu.in[k & 3] = v; return; }
        switch (k) { case 0x80: wram[wramAddr] = v; wramAddr = (wramAddr + 1) & 0x1ffff; break; case 0x81: wramAddr = (wramAddr & 0x1ff00) | v; break; case 0x82: wramAddr = (wramAddr & 0x100ff) | u32(v) << 8; break; case 0x83: wramAddr = (wramAddr & 0xffff) | u32(v & 1) << 16; break; default: break; }
    }
    void ioWrite(u32 a, u8 v) {
        if (chip && chip->owns(a)) { chip->runTo(now); chip->write(a, v); if (chip->remap) chipMap(); return; }
        if (u8* q = smallRam(a)) { *q = v; return; } if ((a >> 16 & 0x7f) >= 0x40) return; const int k = a & 0xffff;
        if (k >= 0x2100 && k < 0x2200) { bWrite(k & 0xff, v); return; }
        if (k == 0x4016) { joyLatch = v & 1; portLatch(0, strobe()); portLatch(1, strobe()); return; }
        if (k >= 0x4200 && k < 0x420e) { nextEv = 0; switch (k & 15) {
            case 0: { const u8 o = nmitimen; nmitimen = v; if ((v & 0x30) == 0x20 && irqLine) irqTr = true; else if (!(v & 0x30)) irqLine = irqTr = false; if (!(o & 0x80) && (v & 0x80) && nmiLine) nmiTr = true; irqLock = true; break; }
            case 1: if ((pio & 0x80) && !(v & 0x80)) ppu.latch(hdot(), vc); pio = v; break;
            case 2: wrmpya = v; break; case 3: rdmpy = 0; if (mulN | divN) break; wrmpyb = v; rddiv = u16(v << 8 | wrmpya); mulN = 8; shift = v; break;
            case 4: wrdiva = u16((wrdiva & 0xff00) | v); break; case 5: wrdiva = u16((wrdiva & 0xff) | v << 8); break; case 6: rdmpy = wrdiva; if (mulN | divN) break; wrdivb = v; divN = 16; shift = u32(v) << 16; break;
            case 7: htime = (htime & 0x100) | v; break; case 8: htime = (htime & 0xff) | (v & 1) << 8; break; case 9: vtime = (vtime & 0x100) | v; break; case 10: vtime = (vtime & 0xff) | (v & 1) << 8; break;
            case 11: dmaOn = v; if (v) { dmaPend = true; dmaAt = -1; } break; case 12: hdmaOn = v; break; case 13: romFast = v & 1 ? 6 : 8; break; default: break; } return; }
        if (k >= 0x4300 && k < 0x4380) { Chan& c = ch[k >> 4 & 7]; switch (k & 15) { case 0: c.ctl = v; break; case 1: c.b = v; break; case 2: c.a = u16((c.a & 0xff00) | v); break; case 3: c.a = u16((c.a & 0xff) | v << 8); break; case 4: c.ab = v; break; case 5: c.n = u16((c.n & 0xff00) | v); break; case 6: c.n = u16((c.n & 0xff) | v << 8); break; case 7: c.ib = v; break; case 8: c.ha = u16((c.ha & 0xff00) | v); break; case 9: c.ha = u16((c.ha & 0xff) | v << 8); break; case 10: c.lines = v; break; case 11: case 15: c.spare = v; break; default: break; } }
    }

    // ---------------------------------------------------------------- DMA
    struct Chan { u8 ctl = 0xff, b = 0xff, ab = 0xff, ib = 0xff, lines = 0xff, spare = 0xff; u16 a = 0xffff, n = 0xffff, ha = 0xffff; bool done = false, xfer = false; } ch[8]; u8 dmaOn = 0, hdmaOn = 0;
    bool hActive(int i) const { return (hdmaOn >> i & 1) && !ch[i].done; }
    static bool aValid(u32 a) { if (a & 0x400000) return true; const int k = a & 0xffff; return !((k & 0xff00) == 0x2100 || (k & 0xfe00) == 0x4000 || (k & 0xffe0) == 0x4200 || (k & 0xff80) == 0x4300); }
    u8 aRead(u32 a) { if (chip) { if (chip->busy) chip->runTo(now); chip->cpuAddr = a; } advance(4); if (const int q = chip ? chip->dmaRead(a) : -1; q >= 0) mdr = u8(q); else if (aValid(a)) { const Page& p = page[a >> 13]; mdr = p.r ? p.r[a & 0x1fff] : ioRead(a); } else mdr = 0; advance(4); return mdr; }
    void aWrite(u32 a, u8 v) { if (!aValid(a)) return; const Page& p = page[a >> 13]; if (p.w) p.w[a & 0x1fff] = v; else if (!p.r) ioWrite(a, v); }
    void transfer(Chan& c, u32 a, int i) {
        static constexpr u8 o[8][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1}, {0, 1, 2, 3}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1}}; const int b = (c.b + o[c.ctl & 7][i & 3]) & 0xff;
        const bool ok = b != 0x80 || ((a & 0xfe0000) != 0x7e0000 && (a & 0x40e000) != 0);   // work RAM to itself
        if (!(c.ctl & 0x80)) { const u8 v = aRead(a); if (ok) bWrite(b, v); } else { advance(4); mdr = ok ? bRead(b) : 0; advance(4); aWrite(a, mdr); }
    }
    int dmaAt = -1;   // nothing to do for DMA before this clock of the line
    void dmaEdge() { if (hc >= dmaAt) dmaEdgeNow(); }
    void dmaEdgeNow() {
        marks++;
        if (dmaActive) {
            if (hdmaPend) { hdmaPend = false; if (hdmaOn) {
                if (!dmaOn) { const int s = 8 - int(now & 7); dmaMark = now; advance(s); }
                hdmaMode ? hdmaRun() : hdmaSetup(); if (!dmaOn) { advance(unit - int((now - dmaMark) % unit)); dmaActive = false; } } }
            if (dmaPend) { dmaPend = false; if (dmaOn) { const int s = 8 - int(now & 7); dmaMark = now; advance(s); dmaRun(); advance(unit - int((now - dmaMark) % unit)); dmaActive = false; } }
        }
        if (!hdmaInit && vc == 0 && hc >= hdmaInitPos) { hdmaInit = true; for (auto& c : ch) c.done = c.xfer = false; if (hdmaOn) hdmaPend = true, hdmaMode = false; }
        if (!hdmaRan && hc >= 1104) { hdmaRan = true; for (int i = 0; i < 8; i++) if (hActive(i)) hdmaPend = true, hdmaMode = true; }
        if (!dmaActive && (dmaPend || hdmaPend)) dmaActive = true;
        dmaPlan();
    }
    void dmaPlan() { dmaAt = dmaActive || dmaPend || hdmaPend ? -1 : !hdmaInit && vc == 0 ? hdmaInitPos : !hdmaRan ? 1104 : 1 << 20; }
    void dmaRun() {
        advance(8); dmaEdge();
        for (int i = 0; i < 8; i++) { if (!(dmaOn >> i & 1)) continue; Chan& c = ch[i]; advance(8); dmaEdge(); int k = 0; if (chip) chip->dmaStart(i, u32(c.ab) << 16 | c.a, c.n ? c.n : 0x10000);
            do { if (!(dmaOn >> i & 1)) break; transfer(c, u32(c.ab) << 16 | c.a, k++); if (!(c.ctl & 8)) c.a = u16(c.ctl & 0x10 ? c.a - 1 : c.a + 1); dmaEdge(); } while ((dmaOn >> i & 1) && --c.n);
            dmaOn &= u8(~(1 << i)); }
        irqLock = true;
    }
    void hdmaReload(int i) {
        Chan& c = ch[i]; const u8 d = aRead(u32(c.ab) << 16 | c.ha); if (c.lines & 0x7f) return;
        c.lines = d; c.ha++; c.done = !c.lines; c.xfer = !c.done;
        if (c.ctl & 0x40) {
            c.n = u16(aRead(u32(c.ab) << 16 | c.ha) << 8); c.ha++; if (c.done) { bool later = false; for (int k = i + 1; k < 8; k++) later |= hActive(k); if (!later) return; }
            const u8 h = aRead(u32(c.ab) << 16 | c.ha); c.ha++; c.n = u16(h << 8 | c.n >> 8);
        }
    }
    void hdmaSetup() { advance(8); for (int i = 0; i < 8; i++) { ch[i].xfer = true; if (!(hdmaOn >> i & 1)) continue; dmaOn &= u8(~(1 << i)); ch[i].ha = ch[i].a; ch[i].lines = 0; hdmaReload(i); } irqLock = true; }
    void hdmaRun() {
        static constexpr u8 len[8] = {1, 2, 2, 4, 4, 4, 2, 4}; advance(8);
        for (int i = 0; i < 8; i++) { if (!hActive(i)) continue; Chan& c = ch[i]; dmaOn &= u8(~(1 << i)); if (c.xfer) for (int k = 0; k < len[c.ctl & 7]; k++) { const u32 a = c.ctl & 0x40 ? u32(c.ib) << 16 | c.n++ : u32(c.ab) << 16 | c.ha++; transfer(c, a, k); } }
        for (int i = 0; i < 8; i++) if (hActive(i)) { ch[i].lines--; ch[i].xfer = ch[i].lines & 0x80; hdmaReload(i); }
        irqLock = true;
    }
};
}
