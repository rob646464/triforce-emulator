// Test-ROM runner for the fast core (core agent).
//   test_runner <rom> [max_frames] [--console nes|fc] [--align N] [--out file.ppm]
// Result detection:
//   * blargg $6000 protocol: $6001-$6003 = DE B0 61, $6000 = $80 running,
//     $81 reset requested (Reset is pressed ~6 frames later), < $80 = result
//     code (0 = pass); $6004.. = text.
//   * otherwise the nametable text at the end (blargg/kevtris tests use an
//     ASCII font) is printed so the caller can classify it.
// Output: "RESULT <code|-> <frames>" then "TEXT: ..." lines.
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <memory>
#include <string>

#include "../src/common/palette.h"
#include "../src/fast/cpu2a03.h"
#include "../src/fast/input.h"
#include "../src/fast/nes.h"

static uint8_t peek(fast::Nes& n, uint16_t a) {
    if (a < 0x2000) return n.ram()[a & 0x7FF];
    uint8_t v = 0;
    if (n.mapper()) n.mapper()->cpuRead(a, v);
    return v;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::string rom = argv[1], out;
    int frames = 3600, align = 0, console = 0;
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--console" && i + 1 < argc) console = !strcmp(argv[++i], "fc");
        else if (a == "--align" && i + 1 < argc) align = atoi(argv[++i]);
        else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else frames = atoi(a.c_str());
    }
    fast::Nes nes;
    std::string err;
    if (!nes.load(rom, &err)) { printf("RESULT load %s\n", err.c_str()); return 1; }
    nes.setInput(0, std::make_unique<fast::StandardPad>());
    nes.setConsole(console ? fast::Nes::Console::Famicom : fast::Nes::Console::Nes);
    if (getenv("NETLIST")) nes.setPowerOnState(fast::Nes::PowerOnState::Netlist);
    nes.powerOn(align);
    int resetAt = -1, f = 0, code = -1, lastReset = -1000, verdictSeen = 0;
    bool sigSeen = false;
    for (; f < frames; f++) {
        nes.runFrame();
        if (f == resetAt) { if (getenv("SHOWRESET")) printf("reset at %d\n", f); nes.reset(); resetAt = -1; }
        // Older tests ask for the Reset button on screen.
        if (resetAt < 0 && !sigSeen && f % 30 == 29 && f - lastReset > 90) {   // blargg $6000 tests ask via $81 (their on-screen prompt comes too early)
            std::string scr;
            for (int i = 0; i < 960; i++) { uint8_t ch = nes.ppuBusRead(uint16_t(0x2000 + i)); scr += (ch >= 0x20 && ch < 0x7F) ? char(ch) : ' '; }
            for (auto& c : scr) c = char(toupper(c));
            if (scr.find("PRESS RESET") != std::string::npos || scr.find("RESET NES") != std::string::npos) {
                // "Press reset AFTER this message disappears": the shell shows it for 2 s
                // and only then counts the reset, so wait until it is gone.
                int d = scr.find("AFTER THIS MESSAGE") != std::string::npos ? 150 : 6;
                resetAt = f + d; lastReset = f + d;
            }
            // Finished text-only tests: stop once the verdict has been stable for a while.
            bool verdict = scr.find("PASSED") != std::string::npos || scr.find("FAILED") != std::string::npos;
            if (verdict && ++verdictSeen >= 4) break;
        }
        bool sig = peek(nes, 0x6001) == 0xDE && peek(nes, 0x6002) == 0xB0 && peek(nes, 0x6003) == 0x61;
        if (!sig) continue;
        sigSeen = true;
        uint8_t st = peek(nes, 0x6000);
        if (st == 0x81 && resetAt < 0 && f - lastReset > 30) { resetAt = f + 6; lastReset = f + 6; }
        if (st < 0x80) { code = st; break; }
    }
    if (code >= 0) printf("RESULT %d %d\n", code, f);
    else printf("RESULT %s %d\n", sigSeen ? "running" : "-", f);
    if (sigSeen) {
        std::string t;
        for (uint16_t a = 0x6004; a < 0x7000; a++) { uint8_t c = peek(nes, a); if (!c) break; t += (c == '\n') ? '|' : char(c); }
        printf("TEXT6000: %s\n", t.c_str());
    }
    // Nametable text (first screen), rows joined with '|', blanks trimmed.
    std::string nt;
    for (int r = 0; r < 30; r++) {
        std::string row;
        for (int c = 0; c < 32; c++) {
            uint8_t ch = nes.ppuBusRead(uint16_t(0x2000 + r * 32 + c));
            row += (ch >= 0x20 && ch < 0x7F) ? char(ch) : ' ';
        }
        size_t e = row.find_last_not_of(' ');
        if (e == std::string::npos) continue;
        size_t b = row.find_first_not_of(' ');
        nt += row.substr(b, e - b + 1) + "|";
    }
    printf("TEXTNT: %s\n", nt.c_str());
    printf("ZP F0-F8: %02X %02X %02X %02X %02X %02X %02X %02X %02X\n", nes.ram()[0xF0], nes.ram()[0xF1], nes.ram()[0xF2],
           nes.ram()[0xF3], nes.ram()[0xF4], nes.ram()[0xF5], nes.ram()[0xF6], nes.ram()[0xF7], nes.ram()[0xF8]);
    if (!out.empty()) common::writePpm(out, nes.frame());
    return 0;
}
