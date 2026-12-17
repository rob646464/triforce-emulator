// RP2C02G (NTSC PPU). See ppu2c02.h for the timing contract.
//
// Model: the 2C02 is clocked by clk0 (master clock); a /4 divider produces the
// two dot-clock phases pclk0 and pclk1. All internal state changes happen on
// rising clk0 edges, so the simulation steps one rising edge per masterTick.
// Phase q of a tick: 0 = pclk0 rises (dot counter advances), 1 = pclk0 still
// high, 2 = pclk1 rises, 3 = pclk1 still high. CPU-side /CE edges happen
// between ticks (after the rising edge of the 5th master clock of the CPU
// cycle, and after the 12th).
#include "ppu2c02.h"

#include <emmintrin.h>

#include <algorithm>
#include <cstring>
#include <cstdio>

#include "nes.h"

namespace fast {

struct Ppu2C02::Impl {
    explicit Impl(Nes& n) : nes(n) {}
    Nes& nes;

    // ------------------------------------------------------------- clock
    int q = 2;                 // phase of the last processed tick
    int h = 0, vline = 0;      // hpos / vpos counters
    int hp = 0, vp = 0;        // position during the previous dot (the fetch
                               // cadence runs one dot behind the counters)
    bool oddFrame = false;     // even_frame_toggle
    // PAL/Dendy: 50 more blank lines. `vline` keeps the 2C02's numbers (241 =
    // /NMI, 261 = pre-render) and stands still for them: on line 250 in the
    // 2C07 (vertical blanking 70 lines), on 240 in the UA6538 (51 lines between
    // the picture and /NMI). No dot is ever skipped.
    int region = 0, extraLine = 0;
    int lineNo() const { return region == 0 ? vline : extraLine ? vline + extraLine : vline > (region == 1 ? 250 : 240) ? vline + 50 : vline; }
    // The 2C07 refreshes its OAM from line 265 on (nesdev "PAL video": sprites
    // must be uploaded within the first 24 lines of vertical blanking).
    bool oamRefresh() const { return region == 1 && rendering && vline >= 250 && vline < 261 && lineNo() >= 265; }
    // Both swap red and green emphasis.
    uint8_t emphBits(uint8_t d) const { d >>= 5; return region ? uint8_t((d & 4) | ((d & 1) << 1) | ((d >> 1) & 1)) : d; }
    [[gnu::noinline]] void nextLineSlow() {
        if (vline == (region == 1 ? 250 : 240) && extraLine < 50) extraLine++;
        else { extraLine = 0; vline++; }
        if (region == 1 && vline == 241) {
            // the 2C07's picture has a black edge: first line, 2 dots left and right
            for (int x = 0; x < 256; x++) fb[x] = 0x0F;
            for (int y = 0; y < 240; y++) fb[y * 256] = fb[y * 256 + 1] = fb[y * 256 + 254] = fb[y * 256 + 255] = 0x0F;
        }
    }
    uint64_t frameCount = 0;
    int credit = 0;            // ticks already simulated ahead
    uint8_t busPrev = 0;       // Nes::openBus() seen at the last masterTick
    uint64_t tickCount = 0;
    uint64_t intHist = 0;      // /INT pin low after each of the last 64 ticks (bit 0 = latest)

    // ------------------------------------------------------- CPU interface
    bool ceLow = false, ceRead = false;
    int ceReg = 0;
    uint8_t ioLatch = 0;               // PPU I/O bus latch ("open bus")
    uint64_t ioRefresh[8] = {};        // tick of last refresh to 1, per bit
    bool decayOn = true;
    static constexpr uint64_t kDecayTicks = 21477272ull * 6 / 10;   // ~600 ms

    // registers
    bool nmiEnable = false, sprSize16 = false, bgTable = false, sprTable = false, inc32 = false, slave = false;
    bool mono = false, bgClipShow = false, sprClipShow = false, bgEnable = false, sprEnable = false;
    uint8_t emph = 0;
    bool rendering = false;            // rendering latch (bg|spr), updated when not writing $2001
    uint16_t v = 0, t = 0;
    uint8_t fineX = 0;
    bool w = false;
    bool vbl = false, spr0Hit = false, sprOvf = true;
    bool vblReadBuf = false;           // /vbl_flag_read_buffer (latched when a $2002 read starts)
    bool resetFlag = true;
    uint8_t readBuf = 0;

    // delayed register actions (synchronised to the dot clock)
    int w2006Sync = 0;                 // $2006 second write -> v copy
    bool vFollowsT = false;            // v = t latch transparent (pclk1 after a $2006 write)
    uint8_t ctrlMaster = 0, maskMaster = 0;
    bool w2004PulseP1 = false;
    bool w2004Bump = false, evalIncNow = false, oamWrNow = false, w2004EndsEval = false;
    // $2007 access chains (netlist read_2007_reg / not_reading_2007_and_read_2007_reg
    // delay line; identical structure for writes)
    struct Chain { bool reg = false, p1 = false, p2 = false, p3 = false, p4 = false, p5 = false; };
    Chain rc, wc;
    bool rEnd1 = false, rEnd2 = false, wEnd1 = false, wEnd2 = false, wEnd2d = false, rwActive = false;

    // ---------------------------------------------------------- VRAM bus
    bool ale = false, rdLow = false, wrLow = false;
    bool pinAle = false, pinRd = false, pinWr = false;   // last emitted pin levels (true = active)
    uint8_t wrData = 0;
    uint16_t abOut = 0;                // address driven by the PPU (14 bits)
    uint8_t extLatch = 0;              // board 74LS373

    // ------------------------------------------------------- background
    // (power-on contents as in the netlist; they show if a program first
    // switches rendering on in the middle of the picture)
    uint8_t ntByte = 0xFF, atBits = 3, ptLo = 0xFF, ptHi = 0xFF;
    uint16_t bgLo = 0x00FF, bgHi = 0xFFFF;   // shift registers, bit 15 = current
    uint16_t atLo = 0, atHi = 0;       // attribute shift registers (8 bit, bit 7 used) + latch in bit 8
    uint8_t atLatchLo = 1, atLatchHi = 1;
    uint16_t fetchAddr = 0;            // address used by the current fetch

    // ---------------------------------------------------------- sprites
    uint8_t oamMem[256] = {};
    uint8_t oam2[32] = {};
    uint8_t oamAddr = 5;               // spr_addr
    uint8_t oam2Addr = 3;              // spr_ptr (5 bits); 3 after power-on in the netlist
    bool oam2Full = false;
    uint8_t oamBus = 0xFF;             // spr_d
    // OAM rows (8 bytes) are connected to the bit lines only during pclk1; the
    // bit lines are precharged during pclk0. If the row address changes while
    // a row is connected, the new row is overwritten with the bit-line contents
    // (the 2C02G "$2003 write corrupts OAM" behaviour, stale CPU bus value).
    int rowSel = -1;
    uint8_t rowLatch[9] = {};          // 8 primary bytes + the secondary-OAM byte of the row
    bool evalCopy = false;
    int copyCount = 0;
    bool spr0Next = false, spr0Cur = false;
    bool sprInRange = false;
    // sprite output units: X down-counters, pattern shifters (8 units each)
    alignas(8) uint8_t slotX[8] = {}, slotLo[8] = {}, slotHi[8] = {};
    struct Slot { uint8_t attr; uint8_t xl; bool xFresh; };   // xl: X latch
    Slot slot[8] = {};
    uint8_t fetchY = 0, fetchAttr = 0, fetchX = 0;
    // sprite row latch (vpos_minus_spr_d*_buf): loaded on every dot with
    // hpos % 8 == 3 whose PLA term (hpos % 8 in {0,1} and rendering) was true
    // two dots earlier; the pattern address takes the row from it. A slot whose
    // strobe ran with rendering off keeps the stale row (netlist).
    uint8_t rowBuf = 0;
    uint8_t oamBusP0 = 0xFF;           // OAM bus during the last pclk0 (= spr_d at the subtractor during the following pclk1)
    uint8_t renPla = 0;                // rendering at the last pclk1s (bit 0 = previous dot)

    // ------------------------------------------------------- palette/out
    uint8_t pal[32] = {};
    uint16_t fb[256 * 240] = {};
    uint16_t pipe[8] = {};

    // ================================================================ helpers
    static int palIndex(int a) { a &= 0x1F; if ((a & 0x13) == 0x10) a &= 0x0F; return a; }

    bool inVisibleOrPre() const { return vline < 240 || vline == 261; }
    bool renderActive() const { return rendering && inVisibleOrPre(); }

    void ioSet(uint8_t val, uint8_t mask) {
        ioLatch = uint8_t((ioLatch & ~mask) | (val & mask));
        for (int b = 0; b < 8; b++) if ((mask >> b & 1) && (val >> b & 1)) ioRefresh[b] = tickCount;
        ioSchedule();
    }
    uint64_t ioNextDecay = 0;          // no bit can decay up to this tick
    void ioSchedule() {
        ioNextDecay = ~0ull;
        for (int b = 0; b < 8; b++)
            if (ioLatch >> b & 1) ioNextDecay = std::min(ioNextDecay, ioRefresh[b] + kDecayTicks);
    }
    void ioDecayStep() {
        if (tickCount <= ioNextDecay || !decayOn) return;
        for (int b = 0; b < 8; b++)
            if ((ioLatch >> b & 1) && tickCount - ioRefresh[b] > kDecayTicks) ioLatch &= uint8_t(~(1 << b));
        ioSchedule();
    }

    // ---------------------------------------------------------- VRAM pins
    void setAle(uint16_t addr) {
        ale = true; abOut = addr & 0x3FFF; rdLow = false;
        extLatch = uint8_t(abOut);
        nes.ppuBusAddress(abOut);
    }
    uint16_t busAddr() const { return uint16_t((abOut & 0x3F00) | extLatch); }
    uint8_t busRead() { return nes.ppuBusRead(busAddr()); }

    // ====================================================== register writes
    // Transparent latches: applied while /CE is low (at the /CE fall with the
    // stale bus value, then again when the real data arrives).
    void applyWrite(int reg, uint8_t d) {
        ioSet(d, 0xFF);
        switch (reg) {
        case 0:
            if (resetFlag) break;
            t = uint16_t((t & ~0x0C00) | ((d & 3) << 10));
            // increment / pattern table / sprite size have master-slave
            // latches: their outputs change only when the write ends (ceRise)
            ctrlMaster = d; slave = d & 0x40; nmiEnable = d & 0x80;
            break;
        case 1:
            if (resetFlag) break;
            // greyscale acts straight from the master latch; the other bits
            // have master-slave latches whose outputs change when the write ends
            // (so does blue emphasis, bit 7)
            mono = d & 1; maskMaster = d; emph = uint8_t((emph & 3) | ((d >> 5) & 4));
            break;
        case 3:
            oamAddr = d;
            rowChanged();
            break;
        case 5:
            if (resetFlag) break;
            if (!w) { t = uint16_t((t & ~0x001F) | (d >> 3)); fineX = d & 7; }
            else t = uint16_t((t & ~0x73E0) | ((d & 0xF8) << 2) | ((d & 7) << 12));
            break;
        case 6:
            if (resetFlag) break;
            if (!w) t = uint16_t((t & 0x00FF) | ((d & 0x3F) << 8));
            else t = uint16_t((t & 0x7F00) | d);
            break;
        default: break;
        }
        if (vFollowsT) v = t;
        else if (vCopyMask) v = uint16_t((v & ~vCopyMask) | (t & vCopyMask));
    }
    uint16_t vCopyMask = 0;            // t -> v copy (dot 257 / 280-304) transparent for this pclk1

    void ceFall(int reg, bool read, uint8_t data) {
        ceLow = true; ceRead = read; ceReg = reg;
        if (read) {
            if (reg == 2) vblReadBuf = vbl || setVblNow();
        } else {
            applyWrite(reg, data);
            emphS = emph;
        }
        ceLevel();
        chainLevel();
        w2004Level();
    }
    // $2004 write pulse generator (netlist nodes in brackets). An SR latch
    // [241] arms when the write ends and is cleared by the delayed pulse [121]
    // itself, so a write that ends while the previous pulse is still in the
    // pipeline produces no pulse. [2918] follows the latch output [163] during
    // pclk0, [2921] takes [2918] at the pclk0 edge, [121] follows [2921] in
    // pclk1, [135] follows [121] in
    // pclk0. Pulse = [2921] & ![135]: OAM write at that pclk1, spr_addr_next
    // load at the following pclk0.
    bool n241 = true, n2918 = false, n2921 = false, n121 = false, n135 = false;
    void w2004Level() {
        bool W = ceLow && !ceRead && ceReg == 4;
        if (W) n241 = false;
        else if (n121) n241 = true;
        if (q < 2) n2918 = !W && !n241;
    }
    void w2004Edge() {           // after q advanced, before the phase logic
        if (q == 0) { n2921 = n2918; n135 = n121; }
        else if (q == 2) n121 = n2921;
        w2004Level();
    }
    bool w2004Pulse() const { return n2921 && !n135; }
    // Level-sensitive effects while /CE is low.
    void ceLevel() {
        if (!ceLow) return;
        if (ceRead && ceReg == 2) { vbl = false; w = false; }
        // $2003 is a transparent load of spr_addr: it overrides evaluation
        // increments for the whole /CE-low window
        // (except against the dot 257-320 clear, which wins)
        if (!ceRead && ceReg == 3 && oamAddr != ioLatch && !(rendering && inVisibleOrPre() && h >= 257 && h <= 320)) { oamAddr = ioLatch; rowChanged(); }
    }
    void ceRise() {
        // end of access
        if (!ceRead) {
            switch (ceReg) {
            case 0:
                if (!resetFlag) { uint8_t d = ctrlMaster; inc32 = d & 4; sprTable = d & 8; bgTable = d & 0x10; sprSize16 = d & 0x20; }
                break;
            case 1:
                if (!resetFlag) { uint8_t d = maskMaster; bgClipShow = d & 2; sprClipShow = d & 4; bgEnable = d & 8; sprEnable = d & 0x10; emph = emphBits(d); }
                break;
            case 5: if (!resetFlag) w = !w; break;
            case 6: if (!resetFlag) { if (w) w2006Sync = 1; w = !w; } break;
            default: break;
            }
        }
        ceLow = false;
        // a write that ends right at the pclk0 -> pclk1 edge still reaches
        // the ++++do_bg_render_ops latch (netlist race outcome)
        if (q == 1) { bgGateEn = bgEnable; bgGateClip = bgClipShow; }
        chainLevel();
        w2004Level();
        bool wasRendering = rendering;
        rendering = bgEnable || sprEnable;
        if (wasRendering && !rendering && q < 2) {
            // Switched off during pclk0. The latches that close at the end of
            // this pclk0 took the flag before it fell: the v increments and the
            // fetch latch of the coming pclk1 still run (the latter holds the
            // PPU's address byte, /RD being gone), the OAM rows are not
            // connected (no row copy), and the evaluation step is only a +1.
            edgeOff = edgeOffRow = edgeOffSpr = true;
            // odd evaluation dot: the load of spr_addr is still open. If the
            // step was not a plain +1 already, its mode changes to +1 now and
            // the incremented value goes round once more.
            if (vline < 240 && h >= 67 && h <= 257 && (h & 1) && evalBump) { addrIncrement(1); rowChanged(); }
        }
        // a write ending in pclk0 is too late for the v increments of the
        // coming pclk1, either way (they use the flag sampled before this dot)
        if (q < 2) incRenderOld = wasRendering ? 1 : 0;
        // so is the attribute-address select: the nametable address shows up
        // in an attribute slot until the next dot
        if (q == 0 && !wasRendering && rendering) atLate = true;
        if (q == 1) {
            if (!wasRendering && rendering && vline < 240 && h >= 257 && h <= 320 && ((h - 257) & 1) && kOddHold) firstHoldH = h + 2;
            // switched on exactly at the pclk0 -> pclk1 edge of an ALE dot:
            // the ALE gate glitches and the external latch takes the fetch
            // address (netlist race outcome)
            // (on a read dot the address lines switch to the fetch address)
            // NOT modelled on purpose: in the zero-delay netlist simulation v
            // loses bits here (v is still connected to PA0-7 for two gate
            // delays after the pattern address: v &= address on dots 5-8 of a
            // tile). Real consoles do not do this: Hard Drivin' (Tengen
            // prototype) switches on mid-line every frame and its dashboard
            // would jump (tested 2026-12-15).
            if (!wasRendering && rendering && (vp < 240 || vp == 261)) {
                // (the attribute-address select is latched in pclk0, so an
                // attribute slot shows the nametable address instead)
                int sh = hp; if (hp & 1) hp = hp - 1;
                int savedKind = fetchKind;
                uint16_t m = fetchAddress(true);
                int origKind = fetchKind;
                if (fetchKind == kAT) { fetchKind = kNT; m = uint16_t(0x2000 | (v & 0x0FFF)); }
                hp = sh;
                abOut = m;
                if (!(hp & 1)) { adOut = uint8_t(m); extLatch = adOut; }
                else {
                    // read dot: /RD comes up at once and the fetch latch
                    // (transparent in this pclk1) takes the byte; nothing
                    // is latched in an attribute slot
                    uint8_t d = memPeek(busAddr());
                    switch (origKind == kAT ? int(kNone) : fetchKind) {
                    case kNT: ntByte = d; break;
                    case kPTL: ptLo = d; break;
                    case kPTH: ptHi = d; break;
                    default: break;
                    }
                    fetchKind = savedKind;
                }
            }
        }
        // Switched on: the secondary-access bit comes back at once. In pclk1
        // that copies the row at spr_addr onto row spr_ptr.
        if (!wasRendering && rendering && inVisibleOrPre() && ptrLowFromOff && kEnCopy) {
            if (q < 2) { ptrHi = true; ptrLowFromOff = false; }   // (pclk0: no row connected, no copy)
            else if (!(vline < 240 && h >= 257 && h <= 320)) {
                int src = oamAddr >> 3, dst = oam2Addr;
                if (src != dst) { loadRow(src); storeRow(dst); }
                ptrHi = true; ptrLowFromOff = false; rowConnect();
                oamBus = oam2[oam2Addr];
            }
        }
        // rendering switched on inside a sprite-fetch pclk1: the transparent
        // fetch latch still takes this step's byte
        if (!wasRendering && rendering && q >= 2 && vline < 240 && h >= 257 && h <= 320 && kLateLatch) {
            uint8_t d0 = oam2[oam2Addr];
            // the secondary-access bit comes back at once: the row at spr_addr
            // is copied onto row spr_ptr now; the Y/tile latches still caught
            // the byte from before the copy, the step's own latch the new one
            if (ptrLowFromOff && kEnCopy) {
                int src = oamAddr >> 3, dst = oam2Addr;
                if (src != dst) { loadRow(src); storeRow(dst); }
                ptrHi = true; ptrLowFromOff = false; rowConnect();
            }
            if (((h - 257) & 1) && kOddHold) firstHoldH = h + 2;
            fetchStepLatch(d0, oam2[oam2Addr]);
        }
        // rendering switched off inside a fetch's data pclk1: /RD goes away and
        // the PPU drives AD with the fetch address byte, which the still
        // transparent fetch latch then holds
        if (wasRendering && !rendering && q >= 2 && lastLatchPend) {
            switch (lastLatchKind) {
            case kNT: ntByte = adOut; break;
            case kAT: atByte = adOut; break;
            case kPTL: ptLo = adOut; break;
            case kPTH: ptHi = adOut; break;
            default: break;
            }
        }
        if (setVblNow()) vbl = true;
    }
    // netlist race / edge behaviours (kept switchable for diff_ppu experiments)
    static constexpr bool kEdgeRow = true, kEnCopy = true, kOddHold = true, kXLoad339 = false, kLateLatch = true, kS0Free = false;
    uint8_t readValue() const {
        switch (ceReg) {
        case 2: return uint8_t((vblReadBuf ? 0x80 : 0) | (spr0Hit ? 0x40 : 0) | (sprOvf ? 0x20 : 0) | (ioLatch & 0x1F));
        case 4: return oamReadValue();
        case 7:
            if ((v & 0x3F00) == 0x3F00) {
                uint8_t p = pal[palIndex(v)];
                if (mono) p &= 0x30;
                return uint8_t((ioLatch & 0xC0) | p);
            }
            return readBuf;
        default: return ioLatch;
        }
    }
    uint8_t oamReadValue() const {
        if (renderActive()) {
            return oamBusBuf;    // spr_d buffer: transparent during pclk0 only
        }
        uint8_t val = oamMem[oamAddr];
        if ((oamAddr & 3) == 2) val &= 0xE3;
        return val;
    }

    // OAM physical row k holds primary bytes 8k..8k+7 and secondary byte k.
    // Row selected during pclk1: spr_ptr when the secondary-access bit is set,
    // else spr_addr[7:3]; nothing while rendering in vblank.
    int oamRow() const {
        if (!rendering) return oamAddr >> 3;
        if (!inVisibleOrPre()) return -1;
        return ptrHi ? oam2Addr : oamAddr >> 3;
    }
    void loadRow(int r) { memcpy(rowLatch, &oamMem[r * 8], 8); rowLatch[8] = oam2[r]; rowLazy = false; }
    // The whole-dot path only notes the connected row: its 8 primary bytes are
    // copied (leaveFast) if a register access follows inside the same pclk1.
    // Primary OAM cannot change in between.
    bool rowLazy = false;
    void rowConnectLazy() {
        rowSel = oamRow();
        if (rowSel >= 0) { rowLatch[8] = oam2[rowSel]; rowLazy = true; }
    }
    void leaveFast() {
        if (rowLazy) { if (rowSel >= 0) memcpy(rowLatch, &oamMem[rowSel * 8], 8); rowLazy = false; }
        settle = kSettle;
    }
    void storeRow(int r) { memcpy(&oamMem[r * 8], rowLatch, 8); oam2[r] = rowLatch[8]; }
    void rowChanged() {
        if (rowSel < 0) return;
        int r = oamRow();
        if (r == rowSel || r < 0) return;
        rowSel = r;
        storeRow(r);
    }
    void rowConnect() {
        rowSel = oamRow();
        if (rowSel >= 0) loadRow(rowSel);
    }

    bool setVblNow() const { return vline == 241 && h == 1 && q < 2; }

    // =============================================================== ticks
    // Whole-dot path. tick() below is the reference: it steps every master
    // clock and handles every register access. Once an access has worked its
    // way through all synchronisers (quiet()), nothing but the dot clock edges
    // q = 0 (pclk0) and q = 2 (pclk1) changes any state, and the pins change
    // only at q = 0; advance() then runs those two steps only. It must stay
    // equivalent to tick() in every bit of state: check with
    // src/tools/core_hash.cpp after any change.
    static constexpr int kSettle = 12;  // ticks in tick() after the end of an access before quiet() is asked
    int settle = kSettle;
    bool quiet() const {
        return !(ceLow || rc.reg || rc.p1 || rc.p2 || rc.p3 || rc.p4 || rc.p5 || wc.reg || wc.p1 || wc.p2 || wc.p3 ||
                 wc.p4 || wc.p5 || rEnd1 || rEnd2 || wEnd1 || wEnd2 || wEnd2d || rwActive || !n241 || n2918 || n2921 ||
                 n121 || n135 || w2004PulseP1 || w2004Bump || oamWrNow || w2004EndsEval || w2006Sync || vFollowsT ||
                 pinWr || hiChanged || atLate || edgeOff || edgeOffRow || edgeOffSpr || incRenderOld >= 0);
    }
    void advance(int n) {
        if (credit > 0) { int c = std::min(credit, n); credit -= c; n -= c; }
        while (n > 0 && settle > 0) {
            if (--settle == 0 && !quiet()) settle = 1;
            if (settle == 0) break;
            tick(); n--;
        }
        if (n <= 0) return;
        // finish the dot in progress, then whole dots, then the remainder
        while (n > 0 && q != 3) { quietTick(); n--; }
        while (n >= 4) {
            const int dots = n >> 2;
            if (dots < 8) {   // (a short stretch is not worth the choice)
                n -= 4 * steadyDots<0>(dots);
            } else if (vline < 240 && rendering && (renPla & 7) == 7 && bgShiftEn && !ptrLowFromOff && !clr339 && h < 339) {
                if (h < 64) n -= 4 * steadyDots<1>(std::min(dots, 64 - h));
                else if (h < 256) n -= 4 * steadyDots<2>(std::min(dots, 256 - h));
                else if (h < 320) n -= 4 * steadyDots<3>(std::min(dots, 320 - h));
                else n -= 4 * steadyDots<4>(std::min(dots, 339 - h));
            } else if (vline >= 240 && vline <= 260 && h >= 1 && h < 340 && !clr339) {
                n -= 4 * steadyDots<5>(std::min(dots, 340 - h));
            } else {
                n -= 4 * steadyDots<0>(1);
            }
        }
        while (n > 0) { quietTick(); n--; }
    }
    // Whole dots. Z = 1..5: a stretch of one line whose conditions cannot
    // change before its end (no register access is in flight here), so the same
    // code is compiled once more for each with what is known there:
    // 1-4 rendering on for a while on a visible line, next dots 1-64 (clear),
    // 65-256 (evaluation), 257-320 (sprite fetches), 321-339; 5 lines 240-260,
    // next dots 2-340. Z = 0: anything.
    template <int Z> [[gnu::always_inline]] void factsBeforeCommon() const {
        if constexpr (Z >= 1 && Z <= 4) {
            __builtin_assume(rendering); __builtin_assume((renPla & 7) == 7); __builtin_assume(vline >= 0 && vline < 240);
            __builtin_assume(bgShiftEn); __builtin_assume(!ptrLowFromOff);
        }
        if constexpr (Z == 5) { __builtin_assume(vline >= 240 && vline <= 260); }
        if constexpr (Z) {
            __builtin_assume(!edgeOff); __builtin_assume(!edgeOffRow); __builtin_assume(!edgeOffSpr);
            __builtin_assume(!atLate); __builtin_assume(incRenderOld < 0); __builtin_assume(clr339 == 0);
        }
    }
    template <int Z> [[gnu::always_inline]] void factsBefore() const {
        factsBeforeCommon<Z>();
        if constexpr (Z) __builtin_assume(h >= 0 && h < 340);
    }
    template <int Z> [[gnu::always_inline]] void facts() const {
        factsBeforeCommon<Z>();
        if constexpr (Z == 1) __builtin_assume(h >= 1 && h <= 64);
        if constexpr (Z == 2) __builtin_assume(h >= 65 && h <= 256);
        if constexpr (Z == 3) __builtin_assume(h >= 257 && h <= 320);
        if constexpr (Z == 4) __builtin_assume(h >= 321 && h <= 339);
        if constexpr (Z == 5) __builtin_assume(h >= 2 && h <= 340);
        if constexpr (Z) { __builtin_assume(hp == h - 1); __builtin_assume(vp == vline); }
    }
    template <int Z> [[gnu::flatten]] int steadyDots(int dots) {
        for (int i = 0; i < dots; i++) {
            tickCount++;
            q = 0;
            quietPclk0<Z>();
            quietPclk1<Z>();
            tickCount += 3;
            q = 3;
            intHist = (intHist << 4) | (vbl && nmiEnable ? 15u : 0u);
        }
        return dots;
    }
    void quietTick() {
        tickCount++;
        q = (q + 1) & 3;
        if (q == 0) quietPclk0();
        else if (q == 2) quietPclk1();
        intHist = (intHist << 1) | uint64_t(vbl && nmiEnable);
    }
    // tick() at q = 0 (and the no-op at q = 1) without an access in flight
    template <int Z = 0> void quietPclk0() {
        factsBefore<Z>();
        renPla = uint8_t((renPla << 1) | (rendering && inVisibleOrPre() ? 1 : 0));
        if (pixOn) { pixD1 = bgMux(); pixOn = false; }
        lastLatchPend = false;
        rowSel = -1;
        emitPixel<Z>();
        advanceCounters<Z>();
        facts<Z>();
        ioDecayStep();
        if (h == 1) {
            if (vline == 261) { vbl = false; spr0Hit = false; sprOvf = false; resetFlag = false; }
            else if (vline == 241) vbl = true;
        }
        vCopyMask = 0;
        if (yWrapPend) { v &= ~0x03E0; yWrapPend = false; }
        backgroundPclk0<Z>();
        if (h >= 257 && h <= 320 && ((h - 257) & 7) == 0) stepLatched = 0;
        evalIncNow = false;
        if ((h & 7) == 3 && (renPla & 2))
            rowBuf = uint8_t(((vline & 0xFF) - ((h >= 257 && h <= 320) ? fetchY : oamBusP0)) & 0x0F);
        spritePclk0<Z>();
        outputPclk0<Z>();
        oamBusP0 = oamBus;
        quietPins<Z>();
        oamBusBuf = oamBus;
        emphS = emph;
        bgGateEn = bgEnable; bgGateClip = bgClipShow;
    }
    // updatePins() at q = 0: no $2007 access, so ALE on even fetch dots, /RD on
    // odd ones, never both, and no /WR.
    template <int Z = 0> void quietPins() {
        facts<Z>();
        if (!(rendering && (vp < 240 || vp == 261))) {
            uint16_t m = uint16_t(v & 0x3FFF);
            bool hi = (m ^ abOut) & 0x3F00;
            abOut = m; adOut = uint8_t(m);
            if (hi) { hiAddrOnly = true; nes.ppuBusAddress(busAddr()); hiAddrOnly = false; }
            adBus = adOut; pinAle = pinRd = false;
            return;
        }
        if (!(hp & 1)) {
            uint16_t m = fetchAddress(true);
            abOut = m; adOut = uint8_t(m);
            if (!pinAle || extLatch != adOut) { extLatch = adOut; nes.ppuBusAddress(busAddr()); }
            adBus = adOut; pinAle = true; pinRd = false;   // ALE falls at q = 2
            return;
        }
        uint16_t m = fetchAddress(false);
        bool hi = (m ^ abOut) & 0x3F00;
        abOut = m; adOut = uint8_t(m);
        if (!pinRd) busData = nes.ppuBusRead(busAddr());
        if (hi) { hiAddrOnly = true; nes.ppuBusAddress(busAddr()); hiAddrOnly = false; }
        adBus = busData; pinAle = false; pinRd = true;
    }
    // tick() at q = 2 (and the no-op at q = 3)
    template <int Z = 0> void quietPclk1() {
        facts<Z>();
        rowConnectLazy();
        pinAle = false;
        vIncremented = false; vIncMask = 0;
        backgroundPclk1<Z>();
        spritePclk1<Z>();
        outputPclk1();
    }

    void tick() {
        tickCount++;
        q = (q + 1) & 3;
        w2004Edge();
        if (q == 0) pclk0();
        else if (q == 2) pclk1();
        if (setVblNow() && !(ceLow && ceRead && ceReg == 2)) vbl = true;
        intHist = (intHist << 1) | uint64_t(vbl && nmiEnable);
        ceLevel();
        updatePins();
        if (q < 2) oamBusBuf = oamBus;
        emphS = emph;
        if (q < 2) { bgGateEn = bgEnable; bgGateClip = bgClipShow; }   // ++++do_bg_render_ops: transparent in pclk0
    }
    bool bgGateEn = false, bgGateClip = false;
    // emphasis as the output stage sees them in the last half of
    // a master clock: the /CE fall (stale data, 2nd half of the 5th clock)
    // is visible in that clock; the real write data (1st half of the 7th
    // clock) and the end of the access (1st half of the next cycle) are not.
    uint8_t emphS = 0;
    uint8_t oamBusBuf = 0;

    // ------------------------------------------------------- $2007 chains
    bool trig(bool rd) const { return ceLow && ceReg == 7 && ceRead == rd; }
    // p1 (+not_reading..) is transparent during pclk0; p3/p5 load at the pclk0
    // rising edge, p2/p4 at the pclk1 rising edge.
    void chainLevel() {
        rc.reg = (trig(true) || rc.reg) && !rc.p4;
        wc.reg = (trig(false) || wc.reg) && !wc.p4;
        if (q < 2) { rc.p1 = !trig(true) && rc.reg; wc.p1 = !trig(false) && wc.reg; }
    }
    void chainPclk0() {
        for (int i = 0; i < 2; i++) {
            Chain& c = i ? wc : rc;
            c.p5 = c.p4; c.p3 = c.p1;
        }
        chainLevel();
        rEnd1 = rc.p3 && !rc.p5; rEnd2 = rc.p5 && !rc.p3;
        wEnd1 = wc.p3 && !wc.p5;
        wEnd2d = wEnd2;
        rwActive = rEnd2 || wEnd2d;
        if (wEnd2d && (v & 0x3F00) == 0x3F00 && !renderActive()) {
            uint8_t d = ioLatch & 0x3F;
            pal[palIndex(v)] = d;
        }
    }
    void chainPclk1() {
        if (rwActive) {
            if (renderActive()) { incCoarseX(); incY(); }
            else { v = uint16_t((v + (inc32 ? 32 : 1)) & 0x7FFF); vIncremented = true; vIncMask = 0x7FFF; }
        }
        for (int i = 0; i < 2; i++) { Chain& c = i ? wc : rc; c.p4 = c.p3; c.p2 = c.p1; }
        chainLevel();
        wEnd2 = wc.p4 && !wc.p2;
    }

    // ---------------------------------------------------------- bus pins
    uint8_t busData = 0;
    // Board-level VRAM bus. The PPU's address output registers (AD0-7 and
    // A8-13) load from the address mux (render fetch address on fetch lines,
    // else v; AD: the $2007 write data while write_2007_ended_2) during pclk0
    // and hold during pclk1. AD is not driven while /RD is low. The external
    // octal latch is transparent while ALE is high; with ALE and /RD both
    // active it sits in a loop with the memory (latch -> address -> data ->
    // latch), which we iterate to a fixed point like the board does.
    uint8_t memPeek(uint16_t a) { busRewrite = true; uint8_t d = nes.ppuBusRead(a); busRewrite = false; return d; }
    void updatePins() {
        bool rb = renderActive();
        bool fb = rendering && (vp < 240 || vp == 261);
        bool a = rEnd1 || wEnd1 || (fb && !(hp & 1) && q < 2);
        bool r = rEnd2 || (fb && (hp & 1));
        bool palW = (v & 0x3F00) == 0x3F00 && !rb;
        bool wr = wEnd2 && !palW;
        if (q < 2) {
            uint16_t m = uint16_t(v & 0x3FFF);
            if (q == 0) atLate = false;
            if (fb) m = fetchAddress(false);
            if (atLate && fb && (hp & 6) == 2 && (hp < 256 || (hp >= 320 && hp < 336))) m = uint16_t(0x2000 | (v & 0x0FFF));
            // sprite pattern addresses are sampled at the start of pclk0 only
            if (q == 1 && fb && hp >= 256 && hp < 320 && (hp & 4)) m = abOut;
            // PA8-PA13 are driven straight from the address mux (only PA0-7
            // go through the external ALE latch), so the cartridge sees a
            // change of the high address lines at once - e.g. A12 toggled by
            // $2006 writes with rendering off (MMC3 IRQ clocking, blargg
            // mmc3_test 1-clocking #3 / 3-A12_clocking #4).
            // (Reported after the ALE logic below unless an ALE reports it.)
            if ((m ^ abOut) & 0x3F00) hiChanged = true;
            abOut = m;
            adOut = wEnd2 ? ioLatch : uint8_t(m);
        }
        if (a && fb && !(hp & 1) && !pinAle) fetchAddress(true);   // fetch kind of this slot
        if (a && !r) {
            if (!pinAle || extLatch != adOut) { extLatch = adOut; nes.ppuBusAddress(busAddr()); hiChanged = false; }
        }
        if (r) {
            uint8_t start = extLatch;
            if (a && !pinAle) { extLatch = adBus; nes.ppuBusAddress(busAddr()); start = extLatch; hiChanged = false; }
            if (!pinRd) busData = nes.ppuBusRead(busAddr());
            if (a) {
                // 16 rounds per half step like the board harness (an unstable
                // loop has no defined result on hardware anyway)
                for (int k = 0; k < 32; k++) {
                    uint8_t d = memPeek(busAddr());
                    busData = d;
                    if (d == extLatch) break;
                    extLatch = d;
                }
                if (extLatch != start) { nes.ppuBusAddress(busAddr()); hiChanged = false; }
            }
            if (rEnd2) readBuf = busData;
        }
        if ((wr || pinWr) && !r) {
            uint8_t wd = adOut;
            if (wr && !pinWr) { wrData = wd; nes.ppuBusWrite(busAddr(), wd); }
            else if (wd != wrData) { wrData = wd; busRewrite = true; nes.ppuBusWrite(busAddr(), wd); busRewrite = false; }
        }
        if (hiChanged) { hiChanged = false; hiAddrOnly = true; nes.ppuBusAddress(busAddr()); hiAddrOnly = false; }
        adBus = r ? busData : adOut;
        pinAle = a; pinRd = r; pinWr = wr;
    }
    uint8_t adBus = 0;                 // value on AD (PPU output or memory data)

    template <int Z = 0> void advanceCounters() {
        factsBefore<Z>();
        // odd frame: dot 340 of the pre-render line is skipped when rendering
        hp = h; vp = vline;
        bool skip = vline == 261 && h == 339 && oddFrame && rendering && !region;
        if (h == 340 || skip) {
            h = 0;
            if (vline == 261) { vline = 0; frameCount++; oddFrame = !oddFrame; }
            else if (region) nextLineSlow();
            else vline++;
        } else {
            h++;
        }
    }

    void pclk0() {
        // PLA terms with rendering are sampled when pclk1 ends (bit 0 = previous dot)
        renPla = uint8_t((renPla << 1) | (rendering && inVisibleOrPre() ? 1 : 0));
        // the background fine-x multiplexer output is latched when pclk1 ends
        if (pixOn) { pixD1 = bgMux(); pixOn = false; }
        lastLatchPend = false;
        rowSel = -1;
        emitPixel();
        advanceCounters();
        ioDecayStep();
        if (vline == 261 && h == 1) { vbl = false; spr0Hit = false; sprOvf = false; resetFlag = false; }

        vFollowsT = false; vCopyMask = 0;
        if (yWrapPend) { v &= ~0x03E0; yWrapPend = false; }
        // delayed register actions
        chainPclk0();
        if (w2006Sync == 1) w2006Sync = 2;
        if (w2004PulseP1) { w2004Bump = true; w2004PulseP1 = false; }

        backgroundPclk0();
        if (h >= 257 && h <= 320 && ((h - 257) & 7) == 0) stepLatched = 0;
        if (kS0Free && vline < 240 && !rendering) {
            // sprite-0 flags follow the dot decoder even with rendering off
            if (h == 65) spr0Next = false;
            if (h == 257) spr0Cur = spr0Next;
        }
        evalIncNow = false;
        if ((h & 7) == 3 && (renPla & 2))
            rowBuf = uint8_t(((vline & 0xFF) - ((h >= 257 && h <= 320) ? fetchY : oamBusP0)) & 0x0F);
        spritePclk0();
        if (w2004Bump) {
            // the delayed $2004 pulse loads spr_addr_next: +1 outside rendering;
            // while rendering whatever the evaluation incrementer computes
            // (nothing extra if the evaluation loads it at this edge anyway)
            w2004Bump = false;
            if (!(rendering && inVisibleOrPre())) oamAddr++;
            else if (!evalIncNow) {
                // (copy: +1; otherwise n + 1 with m cleared, like an out-of-range step)
                int a = copyCount > 0 ? oamAddr + 1 : ((oamAddr + 4) & 0x1FC);
                oamAddr = uint8_t(a);
                if (a > 0xFF && vline < 240 && h >= 65 && h <= 256) endFlag = true;   // wrap ends the evaluation
            }
        }
        outputPclk0();
        oamBusP0 = oamBus;
    }

    void pclk1() {
        rowConnect();
        bool copy2006 = w2006Sync == 2;
        vIncremented = false; vIncMask = 0;
        chainPclk1();
        bool oamWr = false; uint8_t oamWrData = oamBus;
        w2004PulseP1 = w2004Pulse();
        if (w2004PulseP1) {
            uint8_t d = ioLatch;
            if (oamRefresh()) {}
            else if (!renderActive()) {
                oamMem[oamAddr] = ((oamAddr & 3) == 2) ? uint8_t(d & 0xE3) : d;
                rowLatch[oamAddr & 7] = oamMem[oamAddr];
                oamBus = d;
            } else if (inVisibleOrPre()) {
                // while rendering the OAM write still happens, but with the
                // data the OAM bus holds (spr_d), into the cell selected now
                oamWr = true;
            }
        }
        backgroundPclk1();
        if (copy2006) {
            // v = t (transparent for this pclk1). If an increment drives v in
            // the same phase the two sources fight: zeros win, in v and t.
            // (only in the bits the incrementer drives)
            if (vIncremented) t = v = uint16_t((t & ~vIncMask) | (v & t & vIncMask));
            else v = t;
            w2006Sync = 0; vFollowsT = true;
        }
        oamWrNow = oamWr;
        // a $2004 write pulse on a secondary-OAM access edge of the evaluation
        // with secondary OAM full ends the evaluation without flagging an
        // overflow: from then on only +4 steps (netlist)
        // (that step itself clears m)
        w2004EndsEval = oamWr && ptrOvf && !endFlag && ptrHi && vline < 240 && h >= 65 && h <= 256;
        if (w2004EndsEval) endFlag = true;
        spritePclk1();
        if (oamWr) {
            uint8_t d = oamWrData;
            if (ptrHi) { oam2[oam2Addr] = d; rowLatch[8] = d; }   /* OAM2 has all 8 bits */
            else { oamMem[oamAddr] = ((oamAddr & 3) == 2) ? uint8_t(d & 0xE3) : d; rowLatch[oamAddr & 7] = oamMem[oamAddr]; }
            oamBus = d;
            // the write data is what the sprite fetch latches see
            if (rendering && h >= 257 && h <= 320) fetchStepLatch(d);
        }
        outputPclk1();
    }

    // ----------------------------------------------------------- background
    bool fetchDot() const { return (h >= 1 && h <= 256) || (h >= 321 && h <= 336); }

    bool vIncremented = false;
    uint16_t vIncMask = 0;
    void incCoarseX() {
        vIncremented = true; vIncMask |= 0x041F;
        if ((v & 0x1F) == 31) { v &= ~0x1F; v ^= 0x0400; }
        else v++;
    }
    bool yWrapPend = false;
    void incY() {
        vIncremented = true; vIncMask |= 0x7BE0;
        if ((v & 0x7000) != 0x7000) { v += 0x1000; return; }
        v &= ~0x7000;
        int y = (v >> 5) & 31;
        // 29 -> 30 with the nametable toggle at this pclk1; coarse Y is
        // cleared at the next pclk0 (netlist: vpos_29_to_30_transition)
        if (y == 29) { y = 30; v ^= 0x0800; yWrapPend = true; }
        else if (y == 31) y = 0;
        else y++;
        v = uint16_t((v & ~0x03E0) | (y << 5));
    }

    // The shifters' clock enable is the rendering flag sampled one dot
    // earlier (latched at pclk0): enabling during dot h first shifts at h+2,
    // disabling during dot h still shifts at h+1.
    bool bgShiftEn = false;
    template <int Z = 0> void backgroundPclk0() {
        facts<Z>();
        bool shEn = bgShiftEn && inVisibleOrPre();
        bgShiftEn = rendering;
        if (shEn && ((h >= 2 && h <= 257) || (h >= 322 && h <= 337))) {
            // serial-in: 0 into the low plane, 1 into the high plane (netlist)
            bgLo = uint16_t(bgLo << 1); bgHi = uint16_t((bgHi << 1) | 1);
            atLo = uint16_t((atLo << 1) | atLatchLo); atHi = uint16_t((atHi << 1) | atLatchHi);
            if ((h & 7) == 1) {
                bgLo = uint16_t((bgLo & 0xFF00) | ptLo); bgHi = uint16_t((bgHi & 0xFF00) | ptHi);
                atBits = uint8_t((atByte >> (((v >> 4) & 4) | atXBit)) & 3);
                atLatchLo = atBits & 1; atLatchHi = (atBits >> 1) & 1;
            }
        }
        if (!renderActive()) { ale = false; return; }
    }

    // Fetch kind started by the ALE at the dot after hp (hp even).
    enum Fetch { kNone, kNT, kAT, kPTL, kPTH, kSPL, kSPH };
    int fetchKind = kNone;
    bool busRewrite = false;           // ppuBusWrite() repeats the current /WR pulse with new data
    bool hiAddrOnly = false;           // ppuBusAddress() for a PA8-13 change without ALE
    bool hiChanged = false;            // PA8-13 changed in this step (not yet reported)
    uint8_t adOut = 0;
    uint16_t fetchAddress(bool set = true) {
        int saved = fetchKind;
        uint16_t a = fetchAddressK();
        if (!set) fetchKind = saved;
        return a;
    }
    uint16_t fetchAddressK() {
        int step = hp & 6;
        uint16_t nt = uint16_t(0x2000 | (v & 0x0FFF));
        // the second dummy NT fetch (dot 339) is not latched: the pattern
        // fetch address on dot 0 uses the byte read on dot 337
        if (hp >= 336 && hp < 340) { fetchKind = hp < 338 ? kNT : kNone; return nt; }
        if (hp >= 256 && hp < 320) {
            if (step < 4) { fetchKind = kNone; return nt; }   // the tile latch takes OAM data here
            fetchKind = step == 4 ? kSPL : kSPH;
            return spritePatternAddr(step == 6);
        }
        switch (step) {
        case 0: fetchKind = kNT; return nt;
        case 2: fetchKind = kAT; return uint16_t(0x23C0 | (v & 0x0C00) | ((v >> 4) & 0x38) | ((v >> 2) & 7));
        case 4: fetchKind = kPTL; return uint16_t((bgTable ? 0x1000 : 0) | (ntByte << 4) | ((v >> 12) & 7));
        default: fetchKind = kPTH; return uint16_t((bgTable ? 0x1000 : 0) | (ntByte << 4) | 8 | ((v >> 12) & 7));
        }
    }
    // data of the fetch started on the previous dot, latched at pclk1
    template <int Z = 0> void fetchLatch() {
        facts<Z>();
        // the strobe is gated by the rendering flag as sampled at this dot's pclk0
        if (!(hp & 1)) return;
        if (!bgShiftEn || !(vp < 240 || vp == 261)) { fetchKind = kNone; return; }
        // if a $2007 ALE is still high the PPU itself drives the address onto AD
        uint8_t d = busData;
        if (edgeOff) { d = adOut; edgeOff = false; }
        if (fetchKind == kNone) {
            // rendering was switched on after this fetch's ALE: the latch
            // strobe still comes from the dot decoder and takes the bus as is
            int sh = hp; hp = hp - 1; fetchAddressK(); hp = sh;
        }
        lastLatchKind = fetchKind; lastLatchPend = true;
        switch (fetchKind) {
        case kNT: ntByte = d; break;
        case kAT: atByte = d; break;
        case kPTL: ptLo = d; break;
        case kPTH: ptHi = d; break;
        case kSPL: slotLoad(false, d); break;
        case kSPH: slotLoad(true, d); break;
        default: break;
        }
        fetchKind = kNone;
    }

    uint8_t atByte = 0xFF, atXBit = 0;
    int lastLatchKind = 0; bool lastLatchPend = false;   // fetch latch transparent in this pclk1
    int8_t incRenderOld = -1;
    bool atLate = false;               // rendering came on in this pclk0
    bool edgeOff = false, edgeOffRow = false, edgeOffSpr = false;
    bool renP0 = false;                // rendering at the end of this dot's pclk0
    template <int Z = 0> void backgroundPclk1() {
        facts<Z>();
        renP0 = rendering;
        fetchLatch<Z>();
        edgeOff = false;
        bool incOn = incRenderOld >= 0 ? (incRenderOld && inVisibleOrPre()) : renderActive();
        incRenderOld = -1;
        // the Y increment of dot 256 comes from the PLA term hpos == 255 and
        // rendering, sampled when the pclk1 of dot 255 ends (netlist): rendering
        // switched on during dot 256 does not increment Y, switched off during
        // it still does (AccuracyCoin Frozen OAM2 Increment)
        bool incY256 = h == 256 && (renPla & 1) && renP0;
        // likewise t -> v of dot 257, from the same sample
        bool copyX = h == 257 && (renPla & 2);
        if (!incOn) {
            if (incY256) incY();
            if (copyX) { vCopyMask = 0x041F; v = uint16_t((v & ~0x041F) | (t & 0x041F)); }
            return;
        }
        // the attribute quadrant: the X half is taken from v just before the
        // coarse X increment that ends the tile, the Y half from v when the
        // shifter latches reload (next pclk0)
        if ((h & 7) == 0 && ((h >= 8 && h <= 256) || (h >= 328 && h <= 336)))
            atXBit = uint8_t(v & 2);
        if (h >= 1 && h <= 256 && (h & 7) == 0 && h != 256) incCoarseX();
        if ((h >= 321 && h <= 336) && (h & 7) == 0) incCoarseX();
        if (h == 256) { incCoarseX(); if (incY256) incY(); }
        if (h == 257) { vCopyMask = 0x041F; v = uint16_t((v & ~0x041F) | (t & 0x041F)); }
        if (vline == 261 && rendering && h >= 280 && h <= 304) { vCopyMask = 0x7BE0; v = uint16_t((v & ~0x7BE0) | (t & 0x7BE0)); }
    }

    // -------------------------------------------------------------- sprites
    int sprHeight() const { return sprSize16 ? 16 : 8; }
    bool yInRange(uint8_t y) const {
        int diff = vline - y;
        return diff >= 0 && diff < sprHeight();
    }

    // Sprite pattern address for the slot being fetched (Y/tile read from
    // secondary OAM at the start of the 8-dot slot).
    uint16_t spritePatternAddr(bool hiPlane) const {
        int row = rowBuf;
        if (fetchAttr & 0x80) row = ~row;
        uint16_t a;
        if (sprSize16) a = uint16_t(((ntByte & 1) << 12) | ((ntByte & 0xFE) << 4) | ((row & 8) << 1) | (row & 7));
        else a = uint16_t((sprTable ? 0x1000 : 0) | (ntByte << 4) | (row & 7));
        return uint16_t(a | (hiPlane ? 8 : 0));
    }
    bool sprYInRange(uint8_t y) const {
        // netlist: upper bits of (scanline - y) zero, and not (y >= 128 && scanline < 128)
        int vl = vline & 0xFF;
        int diff = (vl - y) & 0xFF;
        return diff < sprHeight() && !(y >= 128 && vl < 128);
    }
    void slotLoad(bool hi, uint8_t d) {
        int idx = ((h - 257) >> 3) & 7;
        if (!fetchInRange) d = 0;
        if (fetchAttr & 0x40) { d = uint8_t(((d * 0x0802u & 0x22110u) | (d * 0x8020u & 0x88440u)) * 0x10101u >> 16); }
        if (hi) slotHi[idx] = d; else slotLo[idx] = d;
    }

    // ---- secondary OAM pointer (spr_ptr) and the evaluation state machine
    // Phases (visible lines, rendering): odd dot pclk1: spr_d <- OAM[spr_addr];
    // even dot pclk0: spr_ptr bit 5 set (secondary access); even pclk1: OAM2 write
    // (or read when the end/overflow flag is set); next odd pclk0: increments.
    bool ptrHi = false;
    bool ptrOvf = false;               // spr_ptr overflowed: ptr frozen, OAM2 read instead of written
    bool endFlag = false;              // end_of_oam_or_sec_oam_overflow: spr_addr wrapped or
                                       // sprite overflow found; evaluation only bumps spr_addr by 4
    bool ptrLowFromOff = false;        // secondary-access bit cleared by rendering being off
    int pendAddrInc = 0;               // spr_addr increment decided at even pclk1
    bool pendPlain = false;            // ... is the plain +1 of a copy
    bool evalBump = false;             // the step loaded at the last odd pclk0 was not a plain +1
    bool pendOvf = false;
    bool pendPtrInc = false;
    bool fetchInRange = false;

    void ptrIncrement() {
        if (ptrOvf) return;
        if (oam2Addr == 31) { oam2Addr = 0; ptrOvf = true; }
        else oam2Addr++;
    }
    void addrIncrement(int n) {
        int a = oamAddr + n;
        oamAddr = uint8_t(a);
        if (a > 0xFF) endFlag = true;
    }

    uint8_t clr339 = 0;                // the dot 339 clear on its way (bit 0: spr_ptr, bit 1: endFlag)
    void clearPtr() { oam2Addr = 0; ptrOvf = false; }
    template <int Z = 0> void spritePclk0() {
        facts<Z>();
        // spr_ptr (and its overflow freeze) is cleared from the PLA term
        // hpos == 63/255/339 and rendering, sampled at those dots: the clear
        // lands at dots 65/257 and dot 0 of the next line (dot 1 if dot 340 was
        // skipped; not on the pre-render line) whatever rendering is by then (AccuracyCoin Frozen OAM2
        // Increment, netlist).
        bool clr = false;
        if (__builtin_expect((clr339 != 0) | (hp == 339) | (h == 65) | (h == 257), 0)) clr = clearTerms();
        // The increments come from equally delayed terms (and, in the
        // evaluation, from the copy sequencer, which runs on by itself), so one
        // still happens right after rendering goes off, and the first is
        // missing right after it comes on (netlist).
        bool inc = pendPtrInc;
        if (unsigned(h - 65) < 192) {}   // evaluation: the copy sequencer only
        else if (h <= 64) inc |= (renPla & 2) && (h & 1) && h >= 3;
        else if (h <= 321 && ((h - 257) & 7) <= 3)
            // (this term switches while spr_ptr is open: old or new value will do)
            inc |= ((renPla & 2) && h >= 258) || ((renPla & 1) && h <= 320);
        pendPtrInc = false;
        spritePclk0Rest<Z>();
        if (inc && !clr) ptrIncrement();
    }
    [[gnu::noinline]] bool clearTerms() {
        const bool end339 = clr339 & 1;
        if (clr339 & 2) endFlag = false;   // (one dot later than spr_ptr)
        clr339 = uint8_t((clr339 << 1) & 2) | (hp == 339 && (renPla & 1) ? 1 : 0);
        const bool clr = ((h == 65 || h == 257) && (renPla & 2)) || end339;
        if (clr) { clearPtr(); if (h == 65) endFlag = false; }
        return clr;
    }
    template <int Z = 0> [[gnu::always_inline]] void spritePclk0Rest() {
        facts<Z>();
        if (!rendering || !inVisibleOrPre()) {
            // rendering switched off after an evaluation step was decided: the
            // spr_addr_next load still happens, but only as the plain +1
            // (the row copy below happened before it, when the flag fell)
            const int rowBefore = oamAddr >> 3;
            if (pendAddrInc && vline < 240 && h >= 66 && h <= 257 && (h & 1)) addrIncrement(1);
            pendAddrInc = 0; pendOvf = false;
            if (ptrHi && !rendering && inVisibleOrPre() && !(kEdgeRow && edgeOffRow)) {
                // rendering switched off while the secondary row was selected:
                // that row is copied onto the row at spr_addr
                int src = oam2Addr, dst = (h >= 258 && h <= 321) ? 0 : rowBefore;
                if (src != dst) { loadRow(src); storeRow(dst); }
            }
            ptrHi = false; ptrLowFromOff = true; edgeOffRow = false; return;
        }
        bool vis = vline < 240;
        if (h == 0) {
            return;
        }
        if (h >= 1 && h <= 64) {
            if (h & 1) ptrHi = !vis;
            else ptrHi = true;
            return;
        }
        if (h >= 65 && h <= 256) {
            if (h == 65) { endFlag = false; pendAddrInc = 0; pendOvf = false; spr0Next = false; }
            if (!vis) { ptrHi = true; return; }
            if (h & 1) {
                evalIncNow = h != 65;   // spr_addr_next is loaded at this edge (none decided yet at 65)
                evalBump = h != 65 && !pendPlain;
                if (pendAddrInc) addrIncrement(pendAddrInc);
                if (pendOvf) sprOvf = true;
                pendAddrInc = 0; pendOvf = false;
                ptrHi = false;
            } else {
                ptrHi = true;
            }
            return;
        }
        ptrHi = true;
        if (h >= 257 && h <= 320) {
            if (h == firstHoldH) {
                // the held first-byte latch opens at this pclk0 (the pattern
                // address lines follow it during this read)
                uint8_t d = oam2[oam2Addr];
                if (!(stepLatched & 1)) { fetchY = d; stepLatched |= 1; }
                if (!(stepLatched & 2)) { ntByte = d; stepLatched |= 2; }
            }
            if (h == 257) {
                spr0Cur = spr0Next;
                // the increment decided at dot 256 still lands (cleared again at pclk1)
                evalBump = vis && !pendPlain;
                if (vis && pendAddrInc) addrIncrement(pendAddrInc);
                if (!vis && oamAddr) { oamAddr = 0; rowChanged(); }   // pre-render: the clear already acts at pclk0
                if (vis && pendOvf) sprOvf = true;
                pendAddrInc = 0; pendOvf = false;
            }
            int step = (h - 257) & 7;
            // the in-range result (live: Y, scanline, sprite size) is latched
            // when the tile-read pclk1 ends
            if (step == 2) fetchInRange = sprYInRange(fetchY);
            return;
        }
        // the X down-counters load from the X latches at dot 339 only
        if (h == 339) for (int i = 0; i < 8; i++) if (slot[i].xFresh || kXLoad339) { slotX[i] = slot[i].xl; slot[i].xFresh = false; }
    }

    uint8_t stepLatched = 0;
    int firstHoldH = -1;               // first-byte latching held off up to this dot           // fetch steps of this slot whose latch was strobed
    void fetchStepLatch(uint8_t d) { fetchStepLatch(d, d); }
    void fetchStepLatch(uint8_t d, uint8_t dStep) {
        int k = (h - 257) & 7;
        if (h < firstHoldH) {
            // rendering came back at (or inside) the pclk1 of an odd step:
            // the Y/tile latches only take the bus two steps later
            stepLatched |= uint8_t(1 << k);
        } else {
            // a slot whose first steps ran with rendering off: the Y and tile
            // latches take the first byte read after rendering returns
            // (the in-range register latches at the step-2 pclk0 only: past
            // it, it keeps its old value)
            if (k >= 1 && !(stepLatched & 1)) { fetchY = d; if (k < 2) fetchInRange = sprYInRange(d); stepLatched |= 1; }
            if (k >= 2 && !(stepLatched & 2)) { ntByte = d; stepLatched |= 2; }
            stepLatched |= uint8_t(1 << k);
        }
        d = dStep;
        switch (k) {
        case 0: fetchY = d; fetchInRange = sprYInRange(d); break;
        case 1: ntByte = d; break;
        case 2: fetchAttr = d; slot[(h - 257) >> 3].attr = d; break;
        case 3: slot[(h - 257) >> 3].xl = d; slot[(h - 257) >> 3].xFresh = true; break;
        default: break;
        }
    }
    template <int Z = 0> void spritePclk1() {
        facts<Z>();
        // a write that switched rendering off right at this pclk1's edge is
        // too late for the evaluation step of this pclk1 (netlist race outcome)
        bool late = false, ren = rendering;
        if (__builtin_expect(edgeOffSpr, 0)) { late = !rendering; ren = true; edgeOffSpr = false; }
        // a copy once started runs through its four steps, rendering or not
        if (__builtin_expect((copyCount <= 0) & !late, 1)) {}
        else if (copyCount > 0 && !(h & 1) && !(ren && !late && vline < 240 && h >= 66 && h <= 256)) { copyCount--; pendPtrInc = true; if (ptrOvf) endFlag = true; }
        else if (late && vline < 240 && h >= 66 && h <= 256 && !(h & 1) && (renPla & 1) && sprYInRange(oamBus) && !endFlag) {
            if (ptrOvf) endFlag = true;
            copyCount = 3; pendPtrInc = true;
        }
        if (!ren || !inVisibleOrPre()) return;
        bool vis = vline < 240;
        if (h == 0) {
            // the secondary-access bit is set at this edge: if it was clear
            // (rendering was off), the row at spr_addr is copied onto row spr_ptr
            if (!ptrHi) {
                int src = oamAddr >> 3, dst = oam2Addr;
                if (src != dst) { loadRow(src); storeRow(dst); }
                ptrHi = true;
                rowConnect();
            }
            oamBus = oam2[oam2Addr];
            ptrLowFromOff = false;
            return;
        }
        if (ptrLowFromOff) {
            // rendering came back: the secondary-access bit set at this pclk0
            // copies the row at spr_addr onto row spr_ptr, as at dot 0
            ptrLowFromOff = false;
            if (ptrHi) {
                int src = oamAddr >> 3, dst = oam2Addr;
                if (src != dst) { loadRow(src); storeRow(dst); }
                rowConnect();
            }
        }
        if (h >= 1 && h <= 64) {
            oamBus = 0xFF;
            // the fetch in-range register also latches at the start of the
            // clear (from spr_d = FF): out of range until the next fetch
            if (h == 3) fetchInRange = sprYInRange(0xFF);
            // (the first step after rendering was switched on writes nothing)
            if (vis && !late && !(h & 1) && (renPla & 2)) { oam2[oam2Addr] = 0xFF; rowLatch[8] = 0xFF; }
            return;
        }
        if (h >= 65 && h <= 256) {
            if (!vis) { oamBus = oam2[oam2Addr]; return; }
            if (h & 1) {
                // (primary access is a delayed term as well: not yet if
                // rendering just came on)
                if (!(renPla & 1)) ptrHi = true;
                oamBus = ptrHi ? oam2[oam2Addr] : oamMem[oamAddr];
                return;
            }
            // even dot: secondary OAM access + increment decision
            if (!(renPla & 1)) {   // rendering came on too late for this step
                if (copyCount > 0) { copyCount--; pendPtrInc = true; if (ptrOvf) endFlag = true; }
                oamBus = oam2[oam2Addr]; return;
            }
            uint8_t d = oamBus;
            if (late) {
                // only the plain +1 is left of this step; nothing is written
                pendAddrInc = 1; pendPlain = true;
                if (h == 66 && sprYInRange(d)) spr0Next = true;
                return;
            }
            pendPlain = false;
            if (!ptrOvf && !endFlag) oam2[oam2Addr] = d;
            else oamBus = oam2[oam2Addr];
            if (copyCount > 0) {
                pendPtrInc = true; copyCount--;
                if (ptrOvf && !endFlag) { pendOvf = true; endFlag = true; }
                // the range comparator also sees the last (X) byte: in range it
                // is a plain +1, otherwise +1 with m cleared (always so for an
                // overflow: the comparator is blocked by then)
                if (copyCount > 0 || (oamAddr & 3) == 3 || (sprYInRange(d) && !endFlag)) { pendAddrInc = 1; pendPlain = true; }
                else pendAddrInc = (oamAddr & ~3) - oamAddr;   // may be 0 or negative
            } else if (sprYInRange(d) && !endFlag) {
                if (ptrOvf) { pendOvf = true; endFlag = true; }   // flag visible from the next pclk0
                if (h == 66) spr0Next = true;
                // the copy always takes four steps: +1, +1, +1 (with carry into
                // n), then the last step clears m (or carries if m == 3)
                pendAddrInc = 1; pendPlain = true; pendPtrInc = true; copyCount = 3;
            } else if (endFlag) {
                pendAddrInc = ((oamAddr + 4) & 0x1FC) - oamAddr;   // n + 1, m cleared
            } else if (ptrOvf && sprYInRange(oamBus)) {
                // secondary OAM full: both n and m are bumped (m without carry).
                // That happens because the byte read back from secondary OAM
                // (normally the first found sprite's Y) is itself in range when
                // the increment loads; if it is not, the step is a normal one
                int na = ((oamAddr + 4) & 0x1FC) | ((oamAddr + 1) & 3);
                if (na > 0xFF) na = 0x100;     // n wraps: m is cleared as well (netlist)
                else pendPlain = true;         // (the low bits count already)
                pendAddrInc = na - oamAddr;
            } else {
                pendAddrInc = ((oamAddr + 4) & 0xFC) - oamAddr;
                if (pendAddrInc <= 0) pendAddrInc += 0x100;
            }
            return;
        }
        if (h >= 257 && h <= 320) {
            if (oamAddr) { oamAddr = 0; rowChanged(); }   // (copies a row only if rendering just went off)
            uint8_t d = oam2[oam2Addr];
            oamBus = d;
            fetchStepLatch(d);
            return;
        }
        oamBus = oam2[oam2Addr];
    }

    // ---------------------------------------------------------------- output
    // Netlist pipeline: pal_ptr is latched at pclk0 of dot h, the palette is
    // read during pclk1 (pal_d_out), then +pal_d_out (pclk1), ++ (pclk0 h+1),
    // +++ (pclk1 h+1). The board samples at the end of each dot, pixel x = h-4.
    uint8_t palPtr = 0, palOut1 = 0, palOut2 = 0, palOut3 = 0;
    int lastH = 0, lastV = 0;
    template <int Z = 0> void emitPixel() {
        factsBefore<Z>();
        // called at pclk0 before the counters advance: palOut3 is the value at the end of dot h
        int x = h - 4;
        if (vline < 240 && x >= 0 && x < 256) fb[vline * 256 + x] = uint16_t(palOut3 | (emphS << 6));
    }
    // two-dot delay between the shifters and pal_ptr. Entries carry the raw
    // (ungated) background pixel, the sprite pixel and its priority: the
    // background enable / left-column clip gate (++++do_bg_render_ops) acts
    // on pixel_color right before pal_ptr, so it is applied when the entry
    // leaves the delay line.
    uint32_t pixD1 = 0, pixD2 = 0;
    uint8_t pixFinal(uint32_t e) const {
        uint8_t bg = uint8_t(e & 0x0F), sp = uint8_t((e >> 8) & 0x1F);
        bool front = (e >> 16) & 1; int cx = int((e >> 20) & 0x1FF);
        if (!(bgGateEn && (bgGateClip || cx >= 8))) bg = 0;
        if (sp && (!(bg & 3) || front)) return sp;
        return bg;
    }
    bool s0Pend1 = false, s0Pend2 = false;
    template <int Z = 0> void outputPclk0() {
        facts<Z>();
        s0Pend2 = s0Pend1; s0Pend1 = false;
        // greyscale gates the palette output latch, transparent through the
        // whole pclk1: the value at the end of pclk1 counts
        palOut2 = mono ? uint8_t(palOut1 & 0x30) : palOut1;
        // the pixel / backdrop switch in front of pal_ptr follows the flag as
        // it was at the end of the dot before last
        uint8_t px = pixelMux<Z>();
        bool on = renderActive();
        if (__builtin_expect(on && (renPla & 2), 1)) { palPtr = pixFinal(pixD2); pixD2 = pixD1; pixD1 = px; return; }
        palPtr = (renPla & 2) ? pixFinal(pixD2) : uint8_t(!on ? px : (v & 0x3F00) == 0x3F00 ? v & 0x1F : 0);
        pixD2 = pixD1; pixD1 = on ? px : 0;
    }
    void outputPclk1() {
        if (s0Pend2) { spr0Hit = true; s0Pend2 = false; }
        palOut3 = palOut2;
        palOut1 = pal[palIndex(palPtr)];
    }
    // Sprite side of the pixel multiplexer: pclk0 of dot h (pixel x = h-1).
    // The background fine-x multiplexer is transparent during pclk1 and latched
    // when it ends (so even the stale-data phase of a $2005 write that ends in
    // that pclk1 affects pixel h-1).
    bool pixOn = false; uint8_t pixSp = 0; bool pixFront = false, pixS0 = false; int pixCx = 0;
    template <int Z = 0> uint8_t pixelMux() {
        facts<Z>();
        pixOn = false;
        if (!renderActive()) {
            // the sprite X counters keep counting with rendering off (the
            // shifters do not)
            if (vline < 240 && h >= 1 && h <= 256)
                _mm_storel_epi64(reinterpret_cast<__m128i*>(slotX),
                                 _mm_subs_epu8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(slotX)), _mm_set1_epi8(1)));
            if ((v & 0x3F00) == 0x3F00) return uint8_t(v & 0x1F);
            return 0;
        }
        if (vline >= 240 || vline == 261) return 0;
        int cx = h - 1;
        if (cx < 0 || cx > 255) return 0;
        uint8_t sp = 0; bool front = false; bool s0 = false;
        // All 8 units at once. A unit whose counter is 0 outputs bit 7 of its
        // shifters and shifts; the others count down. Lowest opaque unit wins.
        const __m128i X = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(slotX));
        const __m128i L = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(slotLo));
        const __m128i H = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(slotHi));
        const __m128i run = _mm_cmpeq_epi8(X, _mm_setzero_si128());
        const __m128i Lr = _mm_and_si128(L, run), Hr = _mm_and_si128(H, run);
        const int opaque = _mm_movemask_epi8(_mm_or_si128(Lr, Hr)) & 0xFF;
        if (opaque && sprEnable && (sprClipShow || cx >= 8)) {
            const int i = __builtin_ctz(unsigned(opaque));
            sp = uint8_t(0x10 | ((slot[i].attr & 3) << 2) | (slotLo[i] >> 7) | ((slotHi[i] >> 7) << 1));
            front = !(slot[i].attr & 0x20); s0 = i == 0 && spr0Cur;
        }
        _mm_storel_epi64(reinterpret_cast<__m128i*>(slotX), _mm_subs_epu8(X, _mm_set1_epi8(1)));
        _mm_storel_epi64(reinterpret_cast<__m128i*>(slotLo), _mm_add_epi8(L, Lr));   // x + x = x << 1
        _mm_storel_epi64(reinterpret_cast<__m128i*>(slotHi), _mm_add_epi8(H, Hr));
        pixOn = true; pixSp = sp; pixFront = front; pixS0 = s0; pixCx = cx;
        return 0;
    }
    uint32_t bgMux() {
        int cx = pixCx;
        int bit = 15 - fineX;
        uint8_t raw = uint8_t(((bgLo >> bit) & 1) | (((bgHi >> bit) & 1) << 1));
        if (raw) raw |= uint8_t((((atLo >> (7 - fineX)) & 1) | (((atHi >> (7 - fineX)) & 1) << 1)) << 2);
        bool bgOn = bgEnable && (bgClipShow || cx >= 8);
        if (pixS0 && bgOn && (raw & 3) && cx != 255) s0Pend1 = true;   // flag set at pclk1 of the next dot
        return uint32_t(raw) | (uint32_t(pixSp) << 8) | (uint32_t(pixFront) << 16) | (uint32_t(cx) << 20);
    }
};

// ======================================================================= API
Ppu2C02::Ppu2C02(Nes& nes) : d_(new Impl(nes)) {}
Ppu2C02::~Ppu2C02() { delete d_; }

void Ppu2C02::powerOn() {
    Nes& n = d_->nes;
    delete d_;
    d_ = new Impl(n);
    Impl& s = *d_;
    // Palette RAM as the RP2C02G netlist powers up.
    for (int i = 0; i < 32; i++) s.pal[i] = 0;
    for (int i = 0; i < 16; i++) s.pal[i] = 0x3F;
    s.resetFlag = resetWired_;
    s.region = region_;
    for (int i = 0; i < lead_; i++) masterTick();
}

void Ppu2C02::reset() {
    if (!resetWired_) return;          // Famicom: /RES tied high
    Impl& s = *d_;
    s.leaveFast();
    s.resetFlag = true;
    s.nmiEnable = s.sprSize16 = s.bgTable = s.sprTable = s.inc32 = s.slave = false;
    s.mono = s.bgClipShow = s.sprClipShow = s.bgEnable = s.sprEnable = false;
    s.emph = 0; s.rendering = false; s.bgShiftEn = false;
    s.w = false; s.fineX = 0; s.t = 0;
    s.readBuf = 0;
}

static constexpr bool kCeDelay = false;   // (experiment: /CE rising one tick late)

void Ppu2C02::masterTick() {
    Impl& s = *d_;
    s.busPrev = s.nes.openBus();
    if (s.credit > 0) { s.credit--; return; }
    s.leaveFast();
    s.tick();
}

void Ppu2C02::advance(int n) {
    Impl& s = *d_;
    s.busPrev = s.nes.openBus();
    s.advance(n);
}

uint8_t Ppu2C02::read(uint16_t addr) {
    Impl& s = *d_;
    s.leaveFast();
    for (int i = kAccessTick; i < 5; i++) s.tick();
    int reg = addr & 7;
    s.ceFall(reg, true, 0);
    for (int i = 0; i < 7; i++) s.tick();
    uint8_t val = s.readValue();
    // the I/O latch follows what the PPU drove
    if (reg == 2) s.ioSet(val, 0xE0);
    else if (reg == 4 || reg == 7) s.ioSet(val, 0xFF);
    if (reg == 7) {
        if ((s.v & 0x3F00) == 0x3F00) { /* buffer filled from nametable below */ }
    }
    if (kCeDelay) { s.tick(); s.credit++; }
    s.ceRise();
    s.credit += 12 - kAccessTick;
    return val;
}

void Ppu2C02::write(uint16_t addr, uint8_t v) {
    Impl& s = *d_;
    s.leaveFast();
    for (int i = kAccessTick; i < 5; i++) s.tick();
    int reg = addr & 7;
    s.ceFall(reg, false, s.busPrev);
    s.tick();
    s.applyWrite(reg, v);
    for (int i = 0; i < 6; i++) s.tick();
    if (kCeDelay) { s.tick(); s.credit++; }
    s.ceRise();
    s.credit += 12 - kAccessTick;
}

bool Ppu2C02::nmiLine() const { return d_->vbl && d_->nmiEnable; }
uint64_t Ppu2C02::tickNumber() const { return d_->tickCount; }
int Ppu2C02::steadyAhead() const {
    const Impl& s = *d_;
    if (s.credit > 0 || s.settle > 0 || (s.intHist != 0 && s.intHist != ~0ull)) return 0;
    if (nmiLine() != (s.intHist != 0)) return 0;
    // next event: vblank flag set (line 241 dot 1), cleared (261 dot 1) or the
    // end of the frame; a dot or two of margin, and one for the skipped dot
    const int now = s.vline * 341 + s.h;
    const int ev = now < 241 * 341 ? 241 * 341 : now < 241 * 341 + 4 ? now : now < 261 * 341 ? 261 * 341 : now < 261 * 341 + 4 ? now : 262 * 341;
    return std::max(0, (ev - now - 4) * 4);
}
uint64_t Ppu2C02::nmiHistory() const { return (d_->intHist & ~1ull) | uint64_t(nmiLine()); }
const uint16_t* Ppu2C02::frame() const { return d_->fb; }
uint64_t Ppu2C02::frames() const { return d_->frameCount; }
int Ppu2C02::scanline() const { return d_->lineNo(); }
int Ppu2C02::dot() const { return d_->h; }

uint8_t Ppu2C02::oam(int i) const { return i < 256 ? d_->oamMem[i & 255] : d_->oam2[(i - 256) & 31]; }
void Ppu2C02::setOam(int i, uint8_t v) { if (i < 256) d_->oamMem[i & 255] = v; else d_->oam2[(i - 256) & 31] = v; }
uint8_t Ppu2C02::palette(int i) const { return d_->pal[Impl::palIndex(i)]; }
void Ppu2C02::setOamAddr(uint8_t a) { d_->oamAddr = a; }
void Ppu2C02::setPalette(int i, uint8_t v) { d_->pal[Impl::palIndex(i)] = v & 0x3F; }
void Ppu2C02::setIoDecay(bool on) { d_->decayOn = on; }
void Ppu2C02::setBusPrev(uint8_t v) { d_->busPrev = v; }

Ppu2C02::Debug Ppu2C02::debug() const {
    const Impl& s = *d_;
    Debug r{};
    r.v = s.v; r.t = s.t; r.x = s.fineX; r.w = s.w;
    r.oamAddr = s.oamAddr; r.oam2Addr = s.oam2Addr; r.oamBus = s.oamBus;
    r.vbl = s.vbl; r.spr0 = s.spr0Hit; r.ovf = s.sprOvf; r.resetFlag = s.resetFlag;
    r.ioLatch = s.ioLatch; r.readBuf = s.readBuf; r.busRewrite = s.busRewrite; r.hiAddrOnly = s.hiAddrOnly;
    r.ctrl = uint8_t((s.t >> 10 & 3) | (s.inc32 << 2) | (s.sprTable << 3) | (s.bgTable << 4) | (s.sprSize16 << 5) | (s.slave << 6) | (s.nmiEnable << 7));
    r.mask = uint8_t(s.mono | (s.bgClipShow << 1) | (s.sprClipShow << 2) | (s.bgEnable << 3) | (s.sprEnable << 4) | (s.emph << 5));
    r.phase = s.q; r.palPtr = s.palPtr; r.bgLo = s.bgLo; r.bgHi = s.bgHi;
    r.ticks = s.tickCount;
    return r;
}

} // namespace fast
