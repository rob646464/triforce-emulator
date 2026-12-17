// Debug probe for the fast core (core agent).
//   core_probe <rom> [frames] [--console nes|fc] [--align N] [--press f:hex]
//     [--pcs F0:F1]        print every instruction (PC A X Y P S line dot) in frames F0..F1
//     [--writes LO:HI]     print CPU writes in the address range (all frames, or --from/--to)
//     [--reads LO:HI]      print CPU reads in the address range
//     [--from F] [--to F]  frame window for --writes/--reads
//     [--oam] [--ram] [--ppu ADDR:LEN] [--out file.ppm] [--fill 00|ff|rand]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../src/common/palette.h"
#include "../src/fast/cpu2a03.h"
#include "../src/fast/input.h"
#include "../src/fast/nes.h"
#include "../src/fast/ppu2c02.h"


// ---- tiny 6502 disassembler (official + common unofficial mnemonics)
static const char* kMn[256] = {
"BRK","ORA","KIL","SLO","NOP","ORA","ASL","SLO","PHP","ORA","ASL","ANC","NOP","ORA","ASL","SLO",
"BPL","ORA","KIL","SLO","NOP","ORA","ASL","SLO","CLC","ORA","NOP","SLO","NOP","ORA","ASL","SLO",
"JSR","AND","KIL","RLA","BIT","AND","ROL","RLA","PLP","AND","ROL","ANC","BIT","AND","ROL","RLA",
"BMI","AND","KIL","RLA","NOP","AND","ROL","RLA","SEC","AND","NOP","RLA","NOP","AND","ROL","RLA",
"RTI","EOR","KIL","SRE","NOP","EOR","LSR","SRE","PHA","EOR","LSR","ALR","JMP","EOR","LSR","SRE",
"BVC","EOR","KIL","SRE","NOP","EOR","LSR","SRE","CLI","EOR","NOP","SRE","NOP","EOR","LSR","SRE",
"RTS","ADC","KIL","RRA","NOP","ADC","ROR","RRA","PLA","ADC","ROR","ARR","JMP","ADC","ROR","RRA",
"BVS","ADC","KIL","RRA","NOP","ADC","ROR","RRA","SEI","ADC","NOP","RRA","NOP","ADC","ROR","RRA",
"NOP","STA","NOP","SAX","STY","STA","STX","SAX","DEY","NOP","TXA","ANE","STY","STA","STX","SAX",
"BCC","STA","KIL","SHA","STY","STA","STX","SAX","TYA","STA","TXS","SHS","SHY","STA","SHX","SHA",
"LDY","LDA","LDX","LAX","LDY","LDA","LDX","LAX","TAY","LDA","TAX","LXA","LDY","LDA","LDX","LAX",
"BCS","LDA","KIL","LAX","LDY","LDA","LDX","LAX","CLV","LDA","TSX","LAS","LDY","LDA","LDX","LAX",
"CPY","CMP","NOP","DCP","CPY","CMP","DEC","DCP","INY","CMP","DEX","SBX","CPY","CMP","DEC","DCP",
"BNE","CMP","KIL","DCP","NOP","CMP","DEC","DCP","CLD","CMP","NOP","DCP","NOP","CMP","DEC","DCP",
"CPX","SBC","NOP","ISC","CPX","SBC","INC","ISC","INX","SBC","NOP","SBC","CPX","SBC","INC","ISC",
"BEQ","SBC","KIL","ISC","NOP","SBC","INC","ISC","SED","SBC","NOP","ISC","NOP","SBC","INC","ISC"};
// modes: 0 imp,1 imm,2 zp,3 zpx,4 zpy,5 izx,6 izy,7 abs,8 abx,9 aby,10 ind,11 rel
static int mode(uint8_t o) {
    int lo = o & 0x1F;
    if (o == 0x20) return 7;
    if (o == 0x6C) return 10;
    if ((o & 0x9F) == 0x00 && o) return 0;  // 80 handled below
    switch (lo) {
    case 0x00: return (o == 0x00 || o == 0x40 || o == 0x60) ? 0 : 1;
    case 0x01: case 0x03: return 5;
    case 0x02: return (o >= 0x80) ? 1 : 0;
    case 0x04: case 0x05: case 0x06: case 0x07: return 2;
    case 0x08: case 0x0A: case 0x18: case 0x1A: return 0;
    case 0x09: case 0x0B: return 1;
    case 0x0C: case 0x0D: case 0x0E: case 0x0F: return 7;
    case 0x10: return 11;
    case 0x11: case 0x13: return 6;
    case 0x12: return 0;
    case 0x14: case 0x15: return 3;
    case 0x16: case 0x17: return (o == 0x96 || o == 0x97 || o == 0xB6 || o == 0xB7) ? 4 : 3;
    case 0x19: case 0x1B: return 9;
    case 0x1C: case 0x1D: return 8;
    case 0x1E: case 0x1F: return (o == 0x9E || o == 0x9F || o == 0xBE || o == 0xBF) ? 9 : 8;
    }
    return 0;
}
static uint8_t peek(fast::Nes& n, uint16_t a) {
    if (a < 0x2000) return n.ram()[a & 0x7FF];
    uint8_t v = 0;
    if (a >= 0x6000 && n.mapper()) n.mapper()->cpuRead(a, v);
    return v;
}
static std::string disasm(fast::Nes& n, uint16_t pc) {
    uint8_t o = peek(n, pc), b1 = peek(n, pc + 1), b2 = peek(n, pc + 2);
    char buf[64]; uint16_t w = uint16_t(b1 | b2 << 8);
    switch (mode(o)) {
    case 0: snprintf(buf, sizeof buf, "%s", kMn[o]); break;
    case 1: snprintf(buf, sizeof buf, "%s #$%02X", kMn[o], b1); break;
    case 2: snprintf(buf, sizeof buf, "%s $%02X", kMn[o], b1); break;
    case 3: snprintf(buf, sizeof buf, "%s $%02X,X", kMn[o], b1); break;
    case 4: snprintf(buf, sizeof buf, "%s $%02X,Y", kMn[o], b1); break;
    case 5: snprintf(buf, sizeof buf, "%s ($%02X,X)", kMn[o], b1); break;
    case 6: snprintf(buf, sizeof buf, "%s ($%02X),Y", kMn[o], b1); break;
    case 7: snprintf(buf, sizeof buf, "%s $%04X", kMn[o], w); break;
    case 8: snprintf(buf, sizeof buf, "%s $%04X,X", kMn[o], w); break;
    case 9: snprintf(buf, sizeof buf, "%s $%04X,Y", kMn[o], w); break;
    case 10: snprintf(buf, sizeof buf, "%s ($%04X)", kMn[o], w); break;
    case 11: snprintf(buf, sizeof buf, "%s $%04X", kMn[o], uint16_t(pc + 2 + int8_t(b1))); break;
    }
    return buf;
}


static void dumpFrozen(fast::Nes& nes) {
    auto& p = nes.ppu(); auto d = p.debug();
    printf("DUMP v=%04X t=%04X x=%d w=%d oamAddr=%02X oam2=%02X bus=%02X ctrl=%02X mask=%02X spr0=%d ovf=%d io=%02X\nOAM:", d.v, d.t, d.x, d.w, d.oamAddr, d.oam2Addr, d.oamBus, d.ctrl, d.mask, d.spr0, d.ovf, d.ioLatch);
    for (int i = 0; i < 288; i++) printf("%s%02X", i % 32 ? " " : "\n ", p.oam(i));
    printf("\nPAL:"); for (int i = 0; i < 32; i++) printf(" %02X", p.palette(i)); printf("\n");
}

int main(int argc, char** argv) {
    std::string rom = argv[1], out, shotPrefix;
    std::vector<int> shots;
    int frames = 60, align = 0, console = -1;
    int pc0 = -1, pc1 = -1, from = 0, to = 1 << 30;
    unsigned wlo = 1, whi = 0, rlo = 1, rhi = 0, pa = 0, pl = 0;
    bool oam = false, ramd = false, dbgEach = false;
    unsigned disA = 0, disN = 0;
    int wramFill = -1;
    std::string logPath; int logF = 0, logL = 0;
    bool netlist = false;
    int mbPress = -1;
    std::map<int, uint8_t> presses;
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        auto nx = [&]() { return argv[++i]; };
        if (a == "--console") console = !strcmp(nx(), "fc");
        else if (a == "--align") align = atoi(nx());
        else if (a == "--press") { int f; unsigned b; sscanf(nx(), "%d:%x", &f, &b); presses[f] = uint8_t(b); }
        else if (a == "--pcs") sscanf(nx(), "%d:%d", &pc0, &pc1);
        else if (a == "--writes") sscanf(nx(), "%x:%x", &wlo, &whi);
        else if (a == "--reads") sscanf(nx(), "%x:%x", &rlo, &rhi);
        else if (a == "--from") from = atoi(nx());
        else if (a == "--to") to = atoi(nx());
        else if (a == "--oam") oam = true;
        else if (a == "--ram") ramd = true;
        else if (a == "--dbg") dbgEach = true;
        else if (a == "--netlist") netlist = true;
        else if (a == "--mb") mbPress = int(strtol(nx(), nullptr, 16));   // mass_boot pattern: buttons 5 frames every 120 from 150
        else if (a == "--wram") wramFill = int(strtol(nx(), nullptr, 16));
        else if (a == "--ppulog") { logPath = nx(); sscanf(nx(), "%d:%d", &logF, &logL); }   // FILE F:LINE (diff_ppu replay)
        else if (a == "--dis") sscanf(nx(), "%x:%x", &disA, &disN);
        else if (a == "--ppu") sscanf(nx(), "%x:%x", &pa, &pl);
        else if (a == "--out") out = nx();
        else if (a == "--shots") { shotPrefix = nx(); for (char* t = strtok(nx(), ","); t; t = strtok(nullptr, ",")) shots.push_back(atoi(t)); }
        else if (a == "--script") { for (char* t = strtok(nx(), ","); t; t = strtok(nullptr, ",")) { int f0, n; unsigned b; if (sscanf(t, "%d+%d:%x", &f0, &n, &b) == 3) { presses[f0] = uint8_t(b); if (!presses.count(f0 + n)) presses[f0 + n] = 0; } } }
        else frames = atoi(a.c_str());
    }
    fast::Nes nes;
    std::string err;
    if (!nes.load(rom, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    auto padOwner = std::make_unique<fast::StandardPad>();
    fast::StandardPad* pad = padOwner.get();
    nes.setInput(0, std::move(padOwner));
    nes.setConsole(console < 0 ? fast::Nes::consoleForFile(rom, false)
                               : console ? fast::Nes::Console::Famicom : fast::Nes::Console::Nes);
    if (netlist) nes.setPowerOnState(fast::Nes::PowerOnState::Netlist);
    nes.powerOn(align);
    if (wramFill >= 0 && nes.mapper() && nes.mapper()->saveRam())
        for (auto& b : *nes.mapper()->saveRam()) b = uint8_t(wramFill);
    int f = 0;
    uint16_t curPc = 0;
    FILE* plog = logPath.empty() ? nullptr : fopen(logPath.c_str(), "w");
    int prevV = 0, prevH = 0, idle = 0; bool logging = false; uint8_t prevData = 0;
    nes.onCpuCycle = [&](const common::CpuCycleTrace& t) {
        if (plog) {
            bool ppu = t.addr >= 0x2000 && t.addr < 0x4000;
            if (!logging && logL < 0) logging = true;   // from power-on (cycle-exact)
            if (!logging && f >= logF && prevV == logL && ppu) { logging = true; fprintf(plog, "T %d %d\n", prevV, prevH); }
            else if (logging) {
                if (!ppu) idle++;
                else { if (idle) fprintf(plog, "I %d\n", idle); idle = 0; }
            }
            if (logging && ppu) {
                if (t.read) fprintf(plog, "R %d\n", t.addr & 7);
                else fprintf(plog, "W %d %02X %02X\n", t.addr & 7, t.data, prevData);
            }
            prevV = nes.ppuScanline(); prevH = nes.ppuDot(); prevData = t.data;
        }
        if (getenv("FZDUMP") && !t.read && t.addr == 0x2001 && t.data == 0 && nes.ppuScanline() == 194) dumpFrozen(nes);
        if (f < from || f > to) return;
        bool w = !t.read && t.addr >= wlo && t.addr <= whi;
        bool r = t.read && t.addr >= rlo && t.addr <= rhi;
        if (w || r)
            printf("f%d L%d H%d pc=%04X %c %04X=%02X\n", f, nes.ppuScanline(), nes.ppuDot(), curPc,
                   t.read ? 'R' : 'W', t.addr, t.data);
    };
    auto& cpu = nes.cpu();
    for (f = 0; f < frames; f++) {
        auto it = presses.find(f);
        if (it != presses.end()) pad->setButtons(it->second);
        if (mbPress >= 0) pad->setButtons(f >= 150 && (f - 150) % 120 < 5 ? uint8_t(mbPress) : 0);
        if (dbgEach) { auto d = nes.ppu().debug(); printf("f%d L%d H%d oamAddr=%02X oam2=%02X v=%04X ctrl=%02X mask=%02X PC=%04X\n", f, nes.ppuScanline(), nes.ppuDot(), d.oamAddr, d.oam2Addr, d.v, d.ctrl, d.mask, cpu.pc()); }
        for (int sf : shots) if (sf == f) common::writePpm(shotPrefix + std::to_string(f) + ".ppm", nes.frame());
        uint64_t fr = nes.frames();
        while (nes.frames() == fr) {
            curPc = cpu.pc();
            if (f >= pc0 && f <= pc1)
                printf("f%d L%d H%d %04X %-14s A=%02X X=%02X Y=%02X P=%02X S=%02X\n", f, nes.ppuScanline(),
                       nes.ppuDot(), cpu.pc(), disasm(nes, cpu.pc()).c_str(), cpu.a(), cpu.x(), cpu.y(), cpu.p(), cpu.s());
            cpu.runInstruction();
        }
    }
    if (oam)
        for (int i = 0; i < 256; i += 16) {
            printf("OAM %02X:", i);
            for (int j = 0; j < 16; j++) printf(" %02X", nes.ppu().oam(i + j));
            printf("\n");
        }
    if (ramd)
        for (int i = 0; i < 0x800; i += 16) {
            printf("%04X:", i);
            for (int j = 0; j < 16; j++) printf(" %02X", nes.ram()[i + j]);
            printf("\n");
        }
    for (unsigned a = pa; a < pa + pl; a += 16) {
        printf("PPU %04X:", a);
        for (int j = 0; j < 16; j++) printf(" %02X", a + j >= 0x3F00 ? nes.ppu().palette((a + j) & 31) : nes.ppuBusRead(uint16_t(a + j)));
        printf("\n");
    }
    for (unsigned a = disA, k = 0; k < disN; k++) {
        static const int len[12] = {1, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 2};
        printf("%04X  %s\n", a, disasm(nes, uint16_t(a)).c_str());
        a += len[mode(peek(nes, uint16_t(a)))];
    }
    auto d = nes.ppu().debug();
    printf("PPU v=%04X t=%04X x=%d ctrl=%02X mask=%02X vbl=%d s0=%d ovf=%d PC=%04X\n", d.v, d.t, d.x, d.ctrl,
           d.mask, d.vbl, d.spr0, d.ovf, cpu.pc());
    if (!out.empty()) common::writePpm(out, nes.frame());
    return 0;
}
