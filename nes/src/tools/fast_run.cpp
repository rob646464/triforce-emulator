// Headless runner for the fast core.
//   fast_run <rom> [frames] [--press frame:hexbuttons]... [--out file.ppm] [--align N] [--pc N]
// (--pc N prints the CPU PC every N frames to stderr; --dump addr:len (hex)
// also prints that range of CPU RAM; --stop-when addr (hex) stops after the
// first frame in which that RAM byte holds an AccuracyCoin result: low
// bits 01 = pass, 10 = fail; --blargg stops when a blargg-protocol test
// finishes and prints its $6000 status and $6004 text.)
// Runs `frames` frames (default 60) with a standard controller on port 1,
// prints CPU RAM $0400-$04FF as a hex dump and writes the last frame as PPM.
// Buttons: bit0=A 1=B 2=Select 3=Start 4=Up 5=Down 6=Left 7=Right.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>

#include "../common/palette.h"
#include "../fast/input.h"
#include "../fast/cpu2a03.h"
#include "../fast/nes.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: fast_run <rom> [frames] [--press frame:hexbuttons]... [--out file.ppm] [--align N]\n");
        return 2;
    }
    std::string rom = argv[1], out = "fast_run.ppm", wav;
    int frames = 60, align = 0, pcEvery = 0;
    unsigned dumpAddr = 0, dumpLen = 0, stopAddr = 0;
    bool blargg = false;
    int console = -1;   // --console nes|fc (default: from the file name)
    int region = 0;
    std::map<int, uint8_t> presses;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--press") && i + 1 < argc) {
            int f; unsigned b;
            if (sscanf(argv[++i], "%d:%x", &f, &b) == 2) presses[f] = uint8_t(b);
        } else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--align") && i + 1 < argc) align = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--pc") && i + 1 < argc) pcEvery = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--stop-when") && i + 1 < argc) stopAddr = unsigned(strtoul(argv[++i], nullptr, 16));
        else if (!strcmp(argv[i], "--blargg")) blargg = true;
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) wav = argv[++i];   // 48 kHz float mono
        else if (!strcmp(argv[i], "--console") && i + 1 < argc) { ++i; console = !strcmp(argv[i], "fc") ? 1 : 0; }
        else if (!strcmp(argv[i], "--region") && i + 1 < argc) { ++i; region = !strcmp(argv[i], "pal") ? 2 : !strcmp(argv[i], "dendy") ? 3 : 1; }
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) sscanf(argv[++i], "%x:%x", &dumpAddr, &dumpLen);
        else frames = atoi(argv[i]);
    }

    fast::Nes nes;
    std::string err;
    if (!nes.load(rom, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    auto padOwner = std::make_unique<fast::StandardPad>();
    fast::StandardPad* pad = padOwner.get();
    nes.setInput(0, std::move(padOwner));
    nes.setRegion(fast::Nes::Region(region));
    nes.setConsole(console < 0 ? fast::Nes::consoleForFile(rom, false)
                               : console ? fast::Nes::Console::Famicom : fast::Nes::Console::Nes);
    nes.powerOn(align);

    auto t0 = std::chrono::steady_clock::now();
    for (int f = 0; f < frames; f++) {
        auto it = presses.find(f);
        if (it != presses.end()) pad->setButtons(it->second);
        nes.runFrame();
        if (stopAddr && stopAddr < 0x800 && ((nes.ram()[stopAddr] & 3) == 1 || (nes.ram()[stopAddr] & 3) == 2)) { frames = f + 1; break; }
        // blargg protocol: $6001-$6003 = DE B0 61 once valid, $6000 < $80 when done
        if (blargg && (f & 15) == 15) {
            uint8_t sig[3] = {nes.cpuRead(0x6001), nes.cpuRead(0x6002), nes.cpuRead(0x6003)};
            if (sig[0] == 0xDE && sig[1] == 0xB0 && sig[2] == 0x61 && nes.cpuRead(0x6000) < 0x80) { frames = f + 1; break; }
        }
        if (pcEvery && f % pcEvery == 0) fprintf(stderr, "frame %d PC=%04X\n", f, nes.cpu().pc());
    }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    const uint8_t* ram = nes.ram();
    for (int row = 0; row < 16; row++) {
        printf("%04X:", 0x400 + row * 16);
        for (int c = 0; c < 16; c++) printf(" %02X", ram[0x400 + row * 16 + c]);
        printf("\n");
    }
    for (unsigned a = dumpAddr; a < dumpAddr + dumpLen && a < 0x800; a += 16) {
        printf("%04X:", a);
        for (unsigned c = 0; c < 16 && a + c < dumpAddr + dumpLen; c++) printf(" %02X", ram[a + c]);
        printf("\n");
    }
    if (blargg) {
        // Reads through the CPU bus (after the run, so their side effects are moot).
        std::string text;
        for (uint16_t a = 0x6004; a < 0x7000; a++) { uint8_t c = nes.cpuRead(a); if (!c) break; text += char(c); }
        printf("blargg status %02X\n%s\n", nes.cpuRead(0x6000), text.c_str());
    }
    if (!wav.empty()) if (FILE* f = fopen(wav.c_str(), "wb")) {
        const auto& a = nes.audioBuffer(); const uint32_t n = uint32_t(a.size() * 4), rate = 48000;
        const uint32_t h[11] = {0x46464952, n + 36, 0x45564157, 0x20746d66, 16, 0x00010003, rate, rate * 4, 0x00200004, 0x61746164, n};
        fwrite(h, 4, 11, f); fwrite(a.data(), 4, a.size(), f); fclose(f);
    }
    if (!common::writePpm(out, nes.frame())) fprintf(stderr, "cannot write %s\n", out.c_str());
    fprintf(stderr, "%d frames, %llu CPU cycles, %.2f s (%.1f fps)\n", frames,
            (unsigned long long)nes.cpuCycles(), secs, secs > 0 ? frames / secs : 0.0);
    return 0;
}
