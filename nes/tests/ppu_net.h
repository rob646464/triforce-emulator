// Bare RP2C02G netlist harness for PPU probes and differential tests.
// Drives the 2C02 exactly like src/tlnes/board.cpp does (same init, same
// VRAM / 74LS373 / CIRAM wiring, same pin resolution), with a CPU-side model
// that reproduces the 2A03 M2 waveform: a CPU cycle is 24 master half periods
// starting after a clk0 falling edge; M2 (and so /CE for $2000-$3FFF) goes
// low at the cycle start and high after the rising edge of half period 9,
// i.e. /CE is low while the PPU processes half periods 10..24 of the cycle.
#pragma once
#define private public
#include "../src/switch/chip.h"
#undef private
#include <array>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <vector>

struct NetPpu {
    sw::Chip c;
    using N = sw::NodeId;
    N clk, res, intr, ce, rw, ale, rd, wr, ioab[3], iodb[8], ab[14], pal[6], emph[3], hpos[9], vpos[9];
    std::array<uint8_t, 0x2000> chr{};
    std::array<uint8_t, 0x800> ciram{};
    bool vertical = true, chrWritable = true;
    uint8_t ppuBus = 0, latch = 0, cpuBus = 0;
    bool clkHigh = false;
    // CPU side
    bool ceLow = false, cpuRead = true;
    uint8_t ioAddr = 0, wdata = 0;
    std::vector<int8_t> pull;
    uint64_t half = 0;
    // video
    int lastH = -1, lastV = -1;
    uint16_t pending = 0;
    std::vector<uint16_t> fb = std::vector<uint16_t>(256 * 240);
    uint64_t frames = 0;
    std::function<void(int, int, uint16_t)> onPixel;
    // VRAM bus tracing: called after each half step with ALE/RD/WR state
    bool lastAle = false, lastRd = true, lastWr = true;
    std::function<void(uint16_t addr, char kind)> onBus;  // kind 'A' ale rise, 'R' rd fall, 'W' wr fall
    uint16_t curAddr = 0;

    bool init(const std::string& path = "data/2c02.net") {
        std::string err;
        if (!c.load(path, &err)) { fprintf(stderr, "%s\n", err.c_str()); return false; }
        clk = c.node("clk0"); res = c.node("res"); intr = c.node("int"); ce = c.node("io_ce");
        rw = c.node("io_rw"); ale = c.node("ale"); rd = c.node("rd"); wr = c.node("wr");
        for (int i = 0; i < 3; i++) ioab[i] = c.node("io_ab" + std::to_string(i));
        for (int i = 0; i < 8; i++) iodb[i] = c.node("io_db" + std::to_string(i));
        for (int i = 0; i < 14; i++) ab[i] = c.node("ab" + std::to_string(i));
        for (int i = 0; i < 6; i++) pal[i] = c.node("+++pal_d" + std::to_string(i) + "_out");
        for (int i = 0; i < 3; i++) emph[i] = c.node("/emph" + std::to_string(i) + "_out");
        for (int i = 0; i < 9; i++) { hpos[i] = c.node("hpos" + std::to_string(i)); vpos[i] = c.node("vpos" + std::to_string(i)); }
        return true;
    }
    void powerOn() {
        c.powerOn();
        c.setLow(res);
        c.setLow(clk);
        c.setHigh(ce);
        c.setHigh(intr);
        for (int i = 0; i < 4; i++) c.setLow(c.node("ext" + std::to_string(i)));
        c.recalcAll();
        for (int i = 0; i < 4; i++) { c.setHigh(clk); c.setLow(clk); }
        pull.assign(c.nodeCount(), -1);
        ppuBus = latch = cpuBus = 0;
        clkHigh = false; ceLow = false; cpuRead = true;
        lastH = lastV = -1; half = 0; frames = 0;
        c.setHigh(res);
    }
    int H() const { int h = 0; for (int i = 0; i < 9; i++) h |= c.isHigh(hpos[i]) << i; return h; }
    int V() const { int v = 0; for (int i = 0; i < 9; i++) v |= c.isHigh(vpos[i]) << i; return v; }
    bool hi(const char* n) const { return c.isHigh(c.node(n)); }
    uint32_t bits(const char* p, int n) const { return c.readBits(p, n); }

    void setPin(N n, bool high, bool& changed) {
        int8_t want = high ? 1 : 0;
        if (pull[n] == want) return;
        pull[n] = want; changed = true;
        high ? c.pullHigh(n) : c.pullLow(n);
    }
    void resolve() {
        for (int iter = 0; iter < 16; iter++) {
            bool changed = false;
            // /CE rises before R/W, A0-A2 and the data change (as in Board::resolve)
            const bool ceRises = pull[ce] == 0 && !ceLow;
            setPin(ce, !ceLow, changed);
            if (ceRises) c.recalc();
            setPin(rw, cpuRead, changed);
            for (int i = 0; i < 3; i++) setPin(ioab[i], (ioAddr >> i) & 1, changed);
            if (!cpuRead) cpuBus = wdata;
            else if (ceLow) {
                uint8_t v = 0, m = 0;
                for (int i = 0; i < 8; i++) { int d = c.drivenValue(iodb[i]); if (d >= 0) { m |= 1 << i; v |= d << i; } }
                cpuBus = uint8_t((cpuBus & ~m) | (v & m));
            }
            for (int i = 0; i < 8; i++) setPin(iodb[i], (cpuBus >> i) & 1, changed);
            const bool a = c.isHigh(ale), r = c.isHigh(rd);
            uint8_t pv = 0, pm = 0;
            for (int i = 0; i < 8; i++) { int d = c.drivenValue(ab[i]); if (d >= 0) { pm |= 1 << i; pv |= d << i; } }
            int pAnd = 0xFF; uint8_t pMask = 0;
            if (pm) { pAnd &= pv | ~pm; pMask |= pm; }
            uint16_t hiA = 0;
            for (int i = 8; i < 14; i++) hiA |= uint16_t(c.isHigh(ab[i])) << i;
            uint8_t low = a ? uint8_t((ppuBus & ~pMask) | (pAnd & pMask)) : latch;
            uint16_t pa = hiA | low;
            if (!r) { pAnd &= mem(pa); pMask = 0xFF; }
            ppuBus = uint8_t((ppuBus & ~pMask) | (pAnd & pMask));
            if (a) latch = ppuBus;
            for (int i = 0; i < 8; i++) setPin(ab[i], (ppuBus >> i) & 1, changed);
            c.recalc();
            if (!changed) break;
        }
        if (!c.isHigh(wr)) {
            uint16_t hiA = 0;
            for (int i = 8; i < 14; i++) hiA |= uint16_t(c.isHigh(ab[i])) << i;
            uint16_t pa = hiA | latch;
            if (pa & 0x2000) ciram[ciIndex(pa)] = ppuBus;
            else if (chrWritable) chr[pa & 0x1FFF] = ppuBus;
        }
    }
    int ciIndex(uint16_t pa) const {
        bool a10 = vertical ? (pa >> 10) & 1 : (pa >> 11) & 1;
        return (pa & 0x3FF) | (a10 << 10);
    }
    uint8_t mem(uint16_t pa) const { return (pa & 0x2000) ? ciram[ciIndex(pa)] : chr[pa & 0x1FFF]; }

    // ---- OAM cell protection (switch-level artifact work-around) ----------
    // In the switch-level simulation the OAM bit-line equalize/precharge
    // transistors turn on (pclk0) before the row line of the selected row has
    // been pulled low, so the selected row's 4T cells get shorted to both rails
    // and are destroyed (every OAM write is lost, every read row decays to 0).
    // Real silicon deselects first. We emulate that: cells of a row that goes
    // from selected to deselected keep the value they had before the step.
    bool oamGuard = true;
    struct Cell { N n0, n1; };
    std::vector<std::pair<N, std::vector<Cell>>> rows;   // row line -> cells
    std::vector<uint8_t> rowWas, saved;
    void buildRows() {
        std::map<N, std::vector<Cell>> m;
        for (int i = 0; i < 288; i++) for (int b = 0; b < 8; b++) {
            int n0 = oamNode[i][b][0], n1 = oamNode[i][b][1];
            if (n0 < 0) continue;
            N row = c.firstPassGate(N(n0));   // gate of the first transistor to a non-rail node
            if (row == UINT32_MAX) row = 0;
            m[row].push_back({N(n0), N(n1)});
        }
        rows.assign(m.begin(), m.end());
    }
    // During a $2003 write the spr_addr latch follows the CPU data bit by bit
    // in the zero-delay simulation; the row decoder then sweeps through
    // intermediate rows and the bit lines get written into them. Real chips do
    // not do that (only the old -> new row copy is documented), so rows that
    // are selected neither before nor after such a step are restored.
    std::vector<uint8_t> allSaved; bool w2003Step = false;
    void guardBefore() {
        if (!oamGuard || rows.empty()) return;
        w2003Step = ceLow && !cpuRead && ioAddr == 3;
        if (w2003Step) {
            allSaved.clear();
            for (size_t r = 0; r < rows.size(); r++) for (auto& cl : rows[r].second) allSaved.push_back(c.isHigh(cl.n1));
        }
        rowWas.resize(rows.size());
        saved.clear();
        for (size_t r = 0; r < rows.size(); r++) {
            rowWas[r] = c.isHigh(rows[r].first);
            if (rowWas[r]) for (auto& cl : rows[r].second) saved.push_back(c.isHigh(cl.n1));
        }
    }
    void setCell(const Cell& cl, bool v) {
        // state + gated transistors, no recalc (Chip::forceState)
        c.forceState(cl.n1, v); c.forceState(cl.n0, !v);
    }
    void guardAfter() {
        if (!oamGuard || rows.empty()) return;
        if (w2003Step) {
            size_t ai = 0;
            for (size_t r = 0; r < rows.size(); r++) {
                bool now = c.isHigh(rows[r].first);
                for (auto& cl : rows[r].second) { uint8_t v = allSaved[ai++]; if (!rowWas[r] && !now && uint8_t(c.isHigh(cl.n1)) != v) setCell(cl, v); }
            }
        }
        size_t si = 0;
        for (size_t r = 0; r < rows.size(); r++) {
            if (!rowWas[r]) continue;
            bool now = c.isHigh(rows[r].first);
            for (auto& cl : rows[r].second) { uint8_t v = saved[si++]; if (!now) setCell(cl, v); }
        }
    }

    // ---- spr_addr hazard work-around (switch-level artifact) ---------------
    // The bit 4-7 incrementer of spr_addr is a pass-transistor XOR hung off the
    // static refresh loop of each bit. When the increment mode changes at the
    // start of pclk0 (e.g. right after a sprite copy ends with spr_addr low
    // nibble = C), spr_addr_N_carry_in glitches 1->0->1 within one settle in the
    // zero-delay simulation while its inverse is still high, shorting the bit's
    // latch to its own inverse and flipping it (00C -> 01C skips 4 sprites).
    // Real 2C02s evaluate sprites normally in this case, so we undo any
    // spr_addr change in a step where neither load_next, $2003 nor the dot
    // 256-319 clear is active.
    bool sprAddrGuard = true;
    uint64_t sprAddrFixes = 0;
    N saNodes[8] = {}, saLoad = 0, saW2003 = 0, saClr = 0;
    void sprAddrGuardInit() {
        for (int i = 0; i < 8; i++) saNodes[i] = c.node("spr_addr" + std::to_string(i));
        saLoad = c.node("spr_addr_load_next_value"); saW2003 = c.node("write_2003_reg");
        saClr = c.node("++hpos_eq_256_to_319_and_rendering");
    }
    uint8_t saRead() const { uint8_t v = 0; for (int i = 0; i < 8; i++) v |= uint8_t(c.isHigh(saNodes[i])) << i; return v; }
    bool saLegit() const { return c.isHigh(saLoad) || c.isHigh(saW2003) || c.isHigh(saClr); }

    void halfStep() {
        bool saOn = sprAddrGuard && saNodes[7] != 0;
        uint8_t saBefore = saOn ? saRead() : 0; bool legitBefore = saOn && saLegit();
        guardBefore();
        clkHigh = !clkHigh;
        clkHigh ? c.pullHigh(clk) : c.pullLow(clk);
        c.recalc();
        resolve();
        guardAfter();
        if (saOn && !legitBefore && !saLegit()) {
            uint8_t now = saRead();
            if (now != saBefore) {
                sprAddrFixes++;
                for (int i = 0; i < 8; i++) if (((now ^ saBefore) >> i) & 1) {
                    ((saBefore >> i) & 1) ? c.setHigh(saNodes[i]) : c.setLow(saNodes[i]);
                    c.setFloat(saNodes[i]);
                }
                if (saRead() != saBefore) fprintf(stderr, "spr_addr guard: restore %02X failed (%02X)%c", saBefore, saRead(), 10);
            }
        }
        half++;
        busEvents();
        video();
        if (onHalf) onHalf();
    }
    std::function<void()> onHalf;
    void busEvents() {
        bool a = c.isHigh(ale), r = c.isHigh(rd), w = c.isHigh(wr);
        uint16_t prevAddr = curAddr;
        if (a) { uint16_t hiA = 0; for (int i = 8; i < 14; i++) hiA |= uint16_t(c.isHigh(ab[i])) << i; curAddr = hiA | latch; }
        if (onBus) {
            if (a && (!lastAle || curAddr != prevAddr)) onBus(curAddr, 'A');   // also address changes while ALE is high
            // R/W: the address the memory sees (live A8-13 | latch)
            uint16_t live = latch; for (int i = 8; i < 14; i++) live |= uint16_t(c.isHigh(ab[i])) << i;
            if (!r && lastRd) onBus(live, 'R');
            if (!w && lastWr) onBus(live, 'W');
        }
        lastAle = a; lastRd = r; lastWr = w;
    }
    void video() {
        int h = H(), v = V();
        if (h != lastH) {
            if (lastH >= 0) {
                int x = lastH - 4, y = lastV;
                if (x >= 0 && x < 256 && y >= 0 && y < 240) {
                    fb[y * 256 + x] = pending;
                    if (onPixel) onPixel(x, y, pending);
                }
            }
            if (v == 0 && lastV != 0 && lastV >= 0) frames++;
            lastH = h; lastV = v;
        }
        uint16_t px = 0;
        for (int i = 0; i < 6; i++) px |= uint16_t(c.isHigh(pal[i])) << i;
        for (int i = 0; i < 3; i++) px |= uint16_t(!c.isHigh(emph[i])) << (6 + i);
        pending = px;
    }
    // Change CPU-side pins between half steps (as the board does right after a clk edge).
    std::function<void(bool)> onCeRise;   // called before and after an access ends
    void setCpu(bool low, bool read, uint8_t a, uint8_t d) {
        const bool rise = ceLow && !low && onCeRise;
        if (rise) onCeRise(true);
        setCpuPins(low, read, a, d);
        if (rise) onCeRise(false);
    }
    void setCpuPins(bool low, bool read, uint8_t a, uint8_t d) {
        ceLow = low; cpuRead = read; ioAddr = a & 7; wdata = d;
        guardBefore();
        resolve();
        guardAfter();
    }
    void tick() { halfStep(); halfStep(); }  // one master clock: rising then falling edge
    bool nmi() { return c.drivenValue(intr) == 0; }

    // One CPU bus cycle (12 master clocks) starting now (clk0 low, just after
    // M2 fell). Returns the value on the CPU data bus at the end of M2 for reads.
    // Write cycles reproduce the 2A03 waveform measured on its netlist: the CPU
    // drives the bus from the start of the cycle, first with the previous bus
    // value, and the new data appears after half period 12.
    // ceDelay: /CE (and the bus release) rise one half period after M2
    // falls (74LS139 decode delay) instead of exactly at the edge
    bool ceDelay = getenv("CEDLY") != nullptr, ceOwed = false; uint8_t ceOwedReg = 0;
    uint8_t cpuCycle(bool access, bool read, uint8_t reg, uint8_t data) {
        uint8_t stale = cpuBus;
        if (ceOwed) { halfStep(); setCpu(false, true, ceOwedReg, 0); ceOwed = false;
            if (access) setCpu(false, read, reg, read ? 0 : stale);
            for (int i = 0; i < 3; i++) tick(); halfStep(); }
        else {
        if (access) setCpu(false, read, reg, read ? 0 : stale);
        for (int i = 0; i < 4; i++) tick(); }
        halfStep();                              // half period 9: rising edge, M2 rises after it
        if (access) setCpu(true, read, reg, read ? 0 : stale);
        halfStep();                              // 10
        halfStep(); halfStep();                  // 11, 12
        if (access && !read) setCpu(true, read, reg, data);
        for (int i = 0; i < 6; i++) tick();      // 13..24
        uint8_t v = cpuBus;
        if (access && ceDelay) { ceOwed = true; ceOwedReg = reg; }
        else if (access) setCpu(false, true, reg, 0);   // M2 falls after half period 24; CPU releases the bus
        return v;
    }
    uint8_t read(int reg) { return cpuCycle(true, true, uint8_t(reg), 0); }
    void write(int reg, uint8_t v) { cpuCycle(true, false, uint8_t(reg), v); }
    void idle(int n = 1) { for (int i = 0; i < n; i++) cpuCycle(false, true, 0, 0); }

    // ---- savestates (in-memory or file)
    struct Snap {
        std::vector<uint8_t> state, pu, pd, ton; std::vector<int8_t> pull;
        std::array<uint8_t, 0x2000> chr; std::array<uint8_t, 0x800> ciram;
        uint8_t ppuBus, latch, cpuBus; bool clkHigh, ceLow, cpuRead; uint8_t ioAddr, wdata;
        uint64_t half, frames; int lastH, lastV; uint16_t pending; bool lastAle, lastRd, lastWr; uint16_t curAddr;
    };
    // Chip state goes through Chip::saveState/loadState (format: four
    // length-prefixed byte vectors state, pullup, pulldown, tOn).
    Snap save() const {
        std::vector<uint8_t> blob; c.saveState(blob);
        std::vector<uint8_t> v[4]; size_t o = 0;
        for (auto& x : v) { uint64_t n; memcpy(&n, blob.data() + o, 8); o += 8; x.assign(blob.begin() + o, blob.begin() + o + n); o += n; }
        return {v[0], v[1], v[2], v[3], pull, chr, ciram, ppuBus, latch, cpuBus, clkHigh, ceLow, cpuRead,
                ioAddr, wdata, half, frames, lastH, lastV, pending, lastAle, lastRd, lastWr, curAddr};
    }
    void load(const Snap& s) {
        {
            std::vector<uint8_t> blob;
            for (const auto* x : {&s.state, &s.pu, &s.pd, &s.ton}) { uint64_t n = x->size(); blob.insert(blob.end(), (const uint8_t*)&n, (const uint8_t*)&n + 8); blob.insert(blob.end(), x->begin(), x->end()); }
            const uint8_t* p = blob.data();
            if (!c.loadState(p, blob.data() + blob.size())) { fprintf(stderr, "NetPpu::load: bad chip state\n"); abort(); }
        }
        pull = s.pull; chr = s.chr; ciram = s.ciram;
        ppuBus = s.ppuBus; latch = s.latch; cpuBus = s.cpuBus; clkHigh = s.clkHigh; ceLow = s.ceLow; cpuRead = s.cpuRead;
        ioAddr = s.ioAddr; wdata = s.wdata; half = s.half; frames = s.frames; lastH = s.lastH; lastV = s.lastV;
        pending = s.pending; lastAle = s.lastAle; lastRd = s.lastRd; lastWr = s.lastWr; curAddr = s.curAddr;
        c.clearPending();
    }
    template <class V> static void wv(FILE* f, const V& v) { uint64_t n = v.size(); fwrite(&n, 8, 1, f); fwrite(v.data(), sizeof(v[0]), n, f); }
    template <class V> static bool rv(FILE* f, V& v) { uint64_t n; if (fread(&n, 8, 1, f) != 1) return false; v.resize(n); return fread(v.data(), sizeof(v[0]), n, f) == n; }
    bool saveFile(const std::string& p) const {
        FILE* f = fopen(p.c_str(), "wb"); if (!f) return false;
        Snap s = save();
        wv(f, s.state); wv(f, s.pu); wv(f, s.pd); wv(f, s.ton); wv(f, s.pull);
        fwrite(&s.chr, sizeof s.chr, 1, f); fwrite(&s.ciram, sizeof s.ciram, 1, f);
        fwrite(&s.ppuBus, 1, 1, f); fwrite(&s.latch, 1, 1, f); fwrite(&s.cpuBus, 1, 1, f); fwrite(&s.clkHigh, 1, 1, f);
        fwrite(&s.half, 8, 1, f); fwrite(&s.frames, 8, 1, f); fwrite(&s.lastH, 4, 1, f); fwrite(&s.lastV, 4, 1, f);
        fwrite(&s.pending, 2, 1, f); fwrite(&s.curAddr, 2, 1, f); fwrite(&s.lastAle, 1, 1, f); fwrite(&s.lastRd, 1, 1, f); fwrite(&s.lastWr, 1, 1, f);
        fclose(f); return true;
    }
    bool loadFile(const std::string& p) {
        FILE* f = fopen(p.c_str(), "rb"); if (!f) return false;
        Snap s = save();
        bool ok = rv(f, s.state) && rv(f, s.pu) && rv(f, s.pd) && rv(f, s.ton) && rv(f, s.pull);
        ok = ok && fread(&s.chr, sizeof s.chr, 1, f) && fread(&s.ciram, sizeof s.ciram, 1, f);
        ok = ok && fread(&s.ppuBus, 1, 1, f) && fread(&s.latch, 1, 1, f) && fread(&s.cpuBus, 1, 1, f) && fread(&s.clkHigh, 1, 1, f);
        ok = ok && fread(&s.half, 8, 1, f) && fread(&s.frames, 8, 1, f) && fread(&s.lastH, 4, 1, f) && fread(&s.lastV, 4, 1, f);
        ok = ok && fread(&s.pending, 2, 1, f) && fread(&s.curAddr, 2, 1, f) && fread(&s.lastAle, 1, 1, f) && fread(&s.lastRd, 1, 1, f) && fread(&s.lastWr, 1, 1, f);
        fclose(f);
        if (!ok) return false;
        s.ceLow = false; s.cpuRead = true; s.ioAddr = 0; s.wdata = 0;
        load(s);
        return true;
    }

    // ---- internal state helpers (node tables from Visual2C02)
    int oamNode[288][8][2];   // filled by loadTables (256 OAM + 32 secondary OAM)
    int palNode[32][6][2];
    bool tablesLoaded = false;
    bool loadTables(const std::string& dir = "third_party/netlists/2c02") {
        auto parse = [&](const std::string& file, int rows, int cols, int* out) {
            FILE* f = fopen((dir + "/" + file).c_str(), "rb"); if (!f) return false;
            std::string s; char buf[4096]; size_t n;
            while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
            fclose(f);
            size_t p = s.find('[');
            p = s.find('[', p + 1);   // first row
            int idx = 0;
            while (idx < rows * cols * 2 && p != std::string::npos) {
                // skip comments
                size_t q = p;
                while (q < s.size() && (s[q] == '[' || s[q] == ',' || s[q] == ' ' || s[q] == ']' || s[q] == '\t' || s[q] == '\r' || s[q] == '\n' || s[q] == '/')) {
                    if (s[q] == '/' && q + 1 < s.size() && s[q + 1] == '/') { while (q < s.size() && s[q] != '\n') q++; continue; }
                    if (s[q] == '/' && q + 1 < s.size() && s[q + 1] == '*') { q = s.find("*/", q) + 2; continue; }
                    q++;
                }
                char* e; long v = strtol(s.c_str() + q, &e, 10);
                if (e == s.c_str() + q) return false;
                out[idx++] = int(v);
                p = e - s.c_str();
            }
            return idx == rows * cols * 2;
        };
        tablesLoaded = parse("sprtable.js", 288, 8, &oamNode[0][0][0]) && parse("paltable.js", 32, 6, &palNode[0][0][0]);
        if (tablesLoaded) { buildRows(); sprAddrGuardInit(); }
        return tablesLoaded;
    }
    // Cell value: read from the second node of each pair (sprite_read /
    // palette_read in the reference return r1).
    int oam(int i) const {
        int v = 0;
        for (int b = 0; b < 8; b++) { int n = oamNode[i][b][1]; if (n < 0) continue; v |= c.isHigh(N(n)) << b; }
        return v;
    }
    int palette(int i) const {
        int v = 0;
        for (int b = 0; b < 6; b++) v |= c.isHigh(N(palNode[i][b][1])) << b;
        return v;
    }
    void setBit(int n1, int n2) {   // reference setBit(n1,n2): n1 high, n2 low
        if (n1 < 0 || n2 < 0) return;
        c.forceState(N(n1), true); c.forceState(N(n2), false);   // state + gated transistors
        for (uint32_t t : c.gatedTransistors(N(n1))) { c.markForRecalc(c.transistorC1(t)); c.markForRecalc(c.transistorC2(t)); }
        for (uint32_t t : c.gatedTransistors(N(n2))) { c.markForRecalc(c.transistorC1(t)); c.markForRecalc(c.transistorC2(t)); }
        c.markForRecalc(N(n1)); c.markForRecalc(N(n2));
        c.recalc();
    }
    void setOam(int i, int v) { for (int b = 0; b < 8; b++) { int n0 = oamNode[i][b][0], n1 = oamNode[i][b][1]; if (v >> b & 1) setBit(n1, n0); else setBit(n0, n1); } }
    void setPalette(int i, int v) { for (int b = 0; b < 6; b++) { int n0 = palNode[i][b][0], n1 = palNode[i][b][1]; if (v >> b & 1) setBit(n1, n0); else setBit(n0, n1); } }
};
