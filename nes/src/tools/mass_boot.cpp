// Mass boot test for the fast core: loads every ROM of one or more folders,
// runs it for a number of frames (pressing Start now and then so games leave
// their title screens) and classifies the result.
//
//   mass_boot [options] <dir-or-file>...
//     --out DIR        results folder (default results/mass_boot)
//     --name NAME      TSV base name (default "boot")
//     --frames N       frames for cartridges (default 600)
//     --fds-frames N   frames for FDS disks (default 1500)
//     --threads N      worker threads (default 6)
//     --bios FILE      FDS BIOS (default bios/disksys.rom)
//     --filter SUBSTR  only files whose name contains SUBSTR
//     --thumbs all|fail|none   thumbnails (default fail)
//     --no-auto-insert FDS: no automatic disk side changes
//     --buttons HEX    pad bits pressed periodically (default 08 = Start; 01 = A)
//     --list FILE      read ROM paths (UTF-8, one per line) from FILE
//   Input devices (default: one standard controller on port 1, as before):
//     --input auto     devices from the NES 2.0 header / title list (frontend defaults)
//     --port1 ID / --port2 ID / --exp ID   attach a device by id (see --devices)
//     --tape           attach the Family BASIC Data Recorder
//     --tape-in FILE   ... and play this WAV from frame 0
//     --tape-out FILE  ... and record from frame 0, saved as WAV at the end
//     --hold SPEC      scripted input, repeatable: FROM-TO:ITEM[+ITEM...] with
//                      ITEM = pad=HEX | pad2=HEX | key=VK(hex)[,VK...] | text=STRING
//                      | mouse=X,Y[,L][,R] | move=DX,DY | mic | barcode=DIGITS
//                      (barcode: scanned once at FROM by the Barcode Battler)
//                      text= types STRING on the keyboard, one key per 6 frames
//                      starting at FROM (TO is ignored); '\n' = RETURN.
//     --devices        list device ids and exit
//     --full-thumbs    256x240 thumbnails instead of 128x120
//
// Status per game (first match wins):
//   load    the image could not be loaded (bad header, unsupported mapper)
//   jam     the CPU executed a KIL opcode (long run of $FFFF reads)
//   hang    for the last 2 s: no NMI/IRQ taken and the PC stayed inside a
//           small window (a stuck polling loop)
//   blank   the last frames are a single flat color
//   static  the picture never changed after the first second
//   ok      everything else
// Output: <out>/<name>.tsv (one row per game), <out>/thumbs/*.png (128x120)
// for games that are not "ok".
#define _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING
#include <windows.h>
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../common/palette.h"
#include "../common/png.h"
#include "../fast/cpu2a03.h"
#include "../fast/fds.h"
#include "../fast/input.h"
#include "../fast/input_devices.h"
#include "../fast/mappers_api.h"
#include "../fast/nes.h"

namespace fs = std::filesystem;

struct Result {
    std::string name, status, detail;
    int mapper = -1, submapper = 0;
    bool fds = false;
    int frames = 0, distinct = 0, lastChange = -1, colors = 0, fdsSide = -1;
    uint64_t nmis = 0, irqs = 0;
    uint16_t pc = 0;
    uint32_t hash = 0;
    double secs = 0;
};

static std::string narrowPath(const fs::path& p) {
    // Cart::load takes a narrow path (ANSI code page). Fall back to the 8.3
    // short name for names the code page cannot represent.
    std::wstring w = p.wstring();
    bool ascii = std::all_of(w.begin(), w.end(), [](wchar_t c) { return c < 128; });
    if (ascii) return std::string(w.begin(), w.end());
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetShortPathNameW(w.c_str(), buf, MAX_PATH * 2);
    std::wstring s = n ? std::wstring(buf, n) : w;
    return std::string(s.begin(), s.end());
}

static std::string utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

static uint32_t fnv(const uint16_t* f) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 256 * 240; i++) { h ^= f[i]; h *= 16777619u; }
    return h;
}

static int colorCount(const uint16_t* f) {
    std::set<uint16_t> s;
    for (int i = 0; i < 256 * 240 && s.size() < 64; i++) s.insert(f[i] & 0x1FF);
    return int(s.size());
}

static void writeThumb(const std::string& path, const uint16_t* f, bool full = false) {
    const int s = full ? 1 : 2, w = 256 / s, h = 240 / s;
    std::vector<uint32_t> px(size_t(w) * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) px[size_t(y) * w + x] = common::pixelToRgb(f[(y * s) * 256 + x * s]);
    common::writePng(path, px.data(), w, h);
}

struct HoldItem {
    int from = 0, to = 0;
    std::string what;           // one ITEM
};

struct Options {
    std::string out = "results/mass_boot", name = "boot", bios = "bios/disksys.rom", filter, thumbs = "fail";
    int frames = 600, fdsFrames = 1500, threads = 6;
    bool fdsAuto = true, fdsManual = true;
    uint8_t buttons = 0x08;
    bool autoInput = false, tape = false, fullThumbs = false;
    std::string port1, port2, exp, tapeIn, tapeOut;
    std::string lockOn, barcode;      // --lockon FILE (Game Genie/PAR/68/188 slot), --barcode FRAME:DIGITS
    std::vector<HoldItem> holds;
};

// Virtual-key code for a character typed on the Family BASIC keyboard
// (US-layout PC keys as mapped by the frontend). Sets shift for shifted symbols.
static int vkForChar(char c, bool& shift) {
    shift = false;
    if (c >= 'a' && c <= 'z') return c - 32;
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c;
    switch (c) {
    case ' ': return fast::vk::Space;
    case '\n': return fast::vk::Return;
    case '-': return fast::vk::OemMinus;
    case ',': return fast::vk::OemComma;
    case '.': return fast::vk::OemPeriod;
    case '/': return fast::vk::Oem2;
    case ';': return fast::vk::Oem1;
    case ':': return fast::vk::Oem7;
    case '[': return fast::vk::Oem4;
    case ']': return fast::vk::Oem6;
    case '@': return fast::vk::Oem3;
    case '^': return fast::vk::OemPlus;
    // Shift XORs codes $2C-$3B with $10 on the Family BASIC keyboard.
    case '"': shift = true; return '2';
    case '!': shift = true; return '1';
    case '#': shift = true; return '3';
    case '$': shift = true; return '4';
    case '%': shift = true; return '5';
    case '&': shift = true; return '6';
    case '\'': shift = true; return '7';
    case '(': shift = true; return '8';
    case ')': shift = true; return '9';
    case '=': shift = true; return fast::vk::OemMinus;
    case '+': shift = true; return fast::vk::Oem1;
    case '*': shift = true; return fast::vk::Oem7;
    case '<': shift = true; return fast::vk::OemComma;
    case '>': shift = true; return fast::vk::OemPeriod;
    case '?': shift = true; return fast::vk::Oem2;
    }
    return -1;
}

static void applyHold(const HoldItem& h, int f, fast::HostInput& in) {
    const std::string& w = h.what;
    auto val = [&](const char* k) { return w.compare(0, strlen(k), k) == 0 ? w.substr(strlen(k)) : std::string(); };
    if (w.rfind("text=", 0) == 0) {
        std::string raw = val("text="), t;
        for (size_t i = 0; i < raw.size(); i++) {
            if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == 'n') { t += '\n'; i++; }
            else t += raw[i];
        }
        int rel = f - h.from;
        if (rel < 0 || rel / 6 >= int(t.size()) || rel % 6 >= 3) return;   // 3 frames down, 3 up
        char c = t[size_t(rel / 6)];
        bool sh;
        int k = vkForChar(c, sh);
        if (k >= 0) in.keys[size_t(k)] = true;
        if (sh) in.keys[fast::vk::LShift] = true;
        return;
    }
    if (f < h.from || f > h.to) return;
    if (w.rfind("pad=", 0) == 0) in.pad[0] |= uint8_t(strtoul(val("pad=").c_str(), nullptr, 16));
    else if (w.rfind("pad2=", 0) == 0) in.pad[1] |= uint8_t(strtoul(val("pad2=").c_str(), nullptr, 16));
    else if (w.rfind("key=", 0) == 0) {
        std::string v = val("key=");
        for (size_t p = 0; p < v.size();) {
            size_t q = v.find(',', p);
            if (q == std::string::npos) q = v.size();
            in.keys[strtoul(v.substr(p, q - p).c_str(), nullptr, 16) & 255] = true;
            p = q + 1;
        }
    } else if (w.rfind("mouse=", 0) == 0) {
        int x = 0, y = 0; char b1 = 0, b2 = 0;
        sscanf(val("mouse=").c_str(), "%d,%d,%c,%c", &x, &y, &b1, &b2);
        in.mouseX = x; in.mouseY = y; in.mouseOn = true;
        in.mouseL |= b1 == 'L' || b2 == 'L';
        in.mouseR |= b1 == 'R' || b2 == 'R';
    } else if (w.rfind("move=", 0) == 0) {
        int dx = 0, dy = 0;
        sscanf(val("move=").c_str(), "%d,%d", &dx, &dy);
        in.mouseDx += dx; in.mouseDy += dy;
    } else if (w == "mic") in.mic = true;
}

static Result runOne(const fs::path& file, const Options& o, const std::vector<uint8_t>& bios) {
    Result r;
    r.name = utf8(file.filename().wstring());
    auto t0 = std::chrono::steady_clock::now();
    common::Cart cart;
    std::string err;
    if (!cart.load(narrowPath(file), &err)) { r.status = "load"; r.detail = err; return r; }
    r.mapper = cart.mapper; r.submapper = cart.submapper; r.fds = cart.isFds;
    auto nes = std::make_unique<fast::Nes>();
    if (cart.isFds) nes->setFdsBios(bios);
    if (!nes->loadCart(cart, &err)) { r.status = "load"; r.detail = err; return r; }
    if (auto* f = dynamic_cast<fast::FdsMapper*>(nes->mapper())) f->autoInsert = o.fdsAuto;
    if (!o.lockOn.empty()) {
        common::Cart lc;
        auto* x = dynamic_cast<fast::CartExtensions*>(nes->mapper());
        if (!lc.load(o.lockOn, &err) || !x || !x->setLockOnCart(&lc, &err)) { r.status = "load"; r.detail = "lock-on: " + err; return r; }
    }
    const bool famicom = fast::Nes::consoleForFile(r.name, cart.isFds) == fast::Nes::Console::Famicom;
    // Input: legacy single pad unless devices were asked for.
    fast::InputConfig ic;
    ic.famicom = famicom;
    ic.port[1] = fast::PortDev::None;
    if (o.autoInput) ic = fast::defaultInputFor(cart.header, cart.nes2, r.name, famicom);
    if (!o.port1.empty()) fast::parsePortDev(o.port1, ic.port[0]);
    if (!o.port2.empty()) fast::parsePortDev(o.port2, ic.port[1]);
    if (!o.exp.empty()) fast::parseExpDev(o.exp, ic.exp);
    if (o.tape || !o.tapeIn.empty() || !o.tapeOut.empty()) ic.dataRecorder = true;
    auto bus = std::make_unique<fast::InputBus>(*nes);
    bus->configure(ic);
    if (!o.tapeIn.empty()) {
        std::ifstream tf(fs::u8path(o.tapeIn), std::ios::binary);
        std::vector<uint8_t> w((std::istreambuf_iterator<char>(tf)), {});
        std::string terr;
        if (!bus->tape().loadWav(w, &terr)) r.detail += "tape: " + terr;
    }
    if (o.autoInput || !o.port1.empty() || !o.port2.empty() || !o.exp.empty()) {
        r.detail = std::string("in=") + fast::portDevId(ic.port[0]) + "/" + fast::portDevId(ic.port[1]) +
                   (ic.exp != fast::ExpDev::None ? std::string("+") + fast::expDevId(ic.exp) : "") +
                   (ic.dataRecorder ? "+tape" : "");
    }
    nes->setAudioRate(8000);

    // Bus watcher: KIL detection (runs of $FFFF reads), interrupt vector
    // fetches and a PC window sampled every 256 CPU cycles.
    uint64_t ffffRun = 0, nmis = 0, irqs = 0, cyc = 0;
    bool jammed = false;
    // $2000 writes with NMI enable: early (inside the PPU warm-up after power
    // on, ~29658 CPU cycles, where the 2C02 ignores them) vs later.
    bool nmiOnEarly = false, ctrlLate = false;
    uint16_t pcMin = 0xFFFF, pcMax = 0;
    fast::Nes* np = nes.get();
    nes->onCpuCycle = [&](const common::CpuCycleTrace& t) {
        if (t.read) {
            if (t.addr == 0xFFFF) { if (++ffffRun > 60000) jammed = true; }
            else ffffRun = 0;
            if (t.addr == 0xFFFA) nmis++;
            else if (t.addr == 0xFFFE) irqs++;
        }
        if (!t.read && (t.addr & 0xE007) == 0x2000) {
            if (cyc < 29658) { if (t.data & 0x80) nmiOnEarly = true; }
            else ctrlLate = true;
        }
        if ((++cyc & 255) == 0) {
            uint16_t pc = np->cpu().pc();
            pcMin = std::min(pcMin, pc); pcMax = std::max(pcMax, pc);
        }
    };
    nes->setConsole(fast::Nes::consoleForFile(r.name, cart.isFds));
    nes->powerOn(0);
    if (!o.tapeIn.empty()) bus->tape().play();
    if (!o.tapeOut.empty()) bus->tape().record();

    const int frames = cart.isFds ? o.fdsFrames : o.frames;
    const int startFirst = cart.isFds ? 600 : 150;     // Start pressed for 5 frames every 2 s
    const int hangWindow = 120;
    uint32_t prevHash = 0;
    std::set<uint32_t> hashes;
    uint64_t nmiAtWin = 0, irqAtWin = 0;
    int f = 0;
    bool hang = false;
    int manualSwaps = 0, firstManual = -1, src = 0, blankSide = 0;
    for (; f < frames && !jammed; f++) {
        bool press = f >= startFirst && (f - startFirst) % 120 < 5;
        fast::HostInput in;
        in.pad[0] = press ? o.buttons : 0x00;
        for (const auto& h : o.holds) {
            applyHold(h, f, in);
            if (f == h.from && h.what.rfind("barcode=", 0) == 0) {
                // the shared barcode entry: Barcode Battler if attached, else a cartridge reader (Datach)
                if (bus->barcode()) bus->barcode()->scan(h.what.substr(8));
                else if (auto* x = dynamic_cast<fast::CartExtensions*>(nes->mapper()); x && x->hasBarcodeReader())
                    x->scanBarcode(h.what.substr(8), nullptr);
            }
        }
        fast::applyClassicLayout(in);
        bus->setHost(in);
        // the shared microphone state also feeds cartridge microphones (Karaoke Studio, 515/517)
        if (auto* x = dynamic_cast<fast::CartExtensions*>(nes->mapper()); x && x->hasMicrophone()) x->setMicrophone(in.mic ? 1.0f : 0.0f);
        if (!o.barcode.empty() && f == atoi(o.barcode.c_str()))
            if (auto* x = dynamic_cast<fast::CartExtensions*>(nes->mapper()))
                x->scanBarcode(o.barcode.substr(o.barcode.find(':') + 1), nullptr);
        if (f % hangWindow == 0) {
            // Evaluate the previous window.
            if (f >= 2 * hangWindow && nmis == nmiAtWin && irqs == irqAtWin && pcMax >= pcMin && pcMax - pcMin < 48)
                hang = true;
            else hang = false;
            // FDS programs that wait for the user to change disks (copy tools)
            // without IRQs/NMIs: act as the user, as the frontend would -
            // eject and put in the next disk side (a blank 2-sided disk is
            // added as copy destination) - and see whether the program reacts.
            auto* fdm = dynamic_cast<fast::FdsMapper*>(nes->mapper());
            if (hang && fdm && o.fdsManual && manualSwaps < 4 && colorCount(nes->frame()) >= 2) {
                // source again, then the blank destination, source, destination
                if (manualSwaps == 0) { src = std::max(fdm->currentSide(), 0); blankSide = fdm->addBlankDisk(2); }
                fdm->switchSide((manualSwaps & 1) ? blankSide : src);
                if (manualSwaps == 0) firstManual = f;
                manualSwaps++;
                hang = false;
            }
            nmiAtWin = nmis; irqAtWin = irqs; pcMin = 0xFFFF; pcMax = 0;
        }
        nes->runFrame();
        if (f >= 60 && (f % 10 == 0 || f == frames - 1)) {
            uint32_t h = fnv(nes->frame());
            hashes.insert(h);
            if (h != prevHash) r.lastChange = f;
            prevHash = h;
        }
    }
    // Final window (if the run ended on a full window).
    if (!jammed && f % hangWindow == 0 && f >= 2 * hangWindow)
        hang = nmis == nmiAtWin && irqs == irqAtWin && pcMax >= pcMin && pcMax - pcMin < 48;

    if (!o.tapeOut.empty()) {
        bus->tape().stop();
        auto w = bus->tape().saveWav();
        std::ofstream tf(fs::u8path(o.tapeOut), std::ios::binary);
        tf.write(reinterpret_cast<const char*>(w.data()), std::streamsize(w.size()));
    }
    r.frames = f;
    r.nmis = nmis; r.irqs = irqs;
    r.pc = nes->cpu().pc();
    r.hash = fnv(nes->frame());
    r.distinct = int(hashes.size());
    r.colors = colorCount(nes->frame());
    int autoInserts = 0;
    if (auto* fm = dynamic_cast<fast::FdsMapper*>(nes->mapper())) { r.fdsSide = fm->currentSide(); autoInserts = fm->autoInsertCount(); }
    if (manualSwaps) {
        char b[96];
        snprintf(b, sizeof b, "manual disk changes=%d%s", manualSwaps, r.lastChange > firstManual + 30 ? " (program reacted)" : "");
        r.detail = r.detail.empty() ? std::string(b) : r.detail + "; " + b;
    }
    bool warmup = nmiOnEarly && !ctrlLate && nmis == 0;
    if (jammed) { r.status = "jam"; char b[64]; snprintf(b, sizeof b, "KIL near PC=%04X frame %d", r.pc, f); r.detail = r.detail.empty() ? std::string(b) : b + std::string("; ") + r.detail; }
    else if (hang) { r.status = "hang"; char b[64]; snprintf(b, sizeof b, "no IRQ/NMI, PC=%04X", r.pc); r.detail = r.detail.empty() ? std::string(b) : b + std::string("; ") + r.detail; }
    else if (r.colors <= 1 && r.lastChange < frames - 120) r.status = "blank";
    else if (r.distinct <= 1) r.status = "static";
    else r.status = "ok";
    if (warmup && (r.status == "hang" || r.status == "blank"))
        r.detail += (r.detail.empty() ? "" : "; ") + std::string("NMI enabled only during PPU warm-up");
    if (autoInserts) r.detail += (r.detail.empty() ? "" : "; ") + std::string("disk changes=") + std::to_string(autoInserts);
    r.secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    if (o.thumbs == "all" || (o.thumbs == "fail" && r.status != "ok")) {
        std::string base = r.name.substr(0, r.name.rfind('.'));
        for (char& c : base) if (c == '\\' || c == '/' || c == ':' || (unsigned char)c >= 128) c = '_';
        writeThumb(o.out + "/thumbs/" + base + ".png", nes->frame(), o.fullThumbs);
    }
    return r;
}

int main(int argc, char** argv) {
    Options o;
    std::vector<fs::path> inputs;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--out") o.out = next();
        else if (a == "--name") o.name = next();
        else if (a == "--frames") o.frames = atoi(next().c_str());
        else if (a == "--fds-frames") o.fdsFrames = atoi(next().c_str());
        else if (a == "--threads") o.threads = std::max(1, atoi(next().c_str()));
        else if (a == "--bios") o.bios = next();
        else if (a == "--filter") o.filter = next();
        else if (a == "--thumbs") o.thumbs = next();
        else if (a == "--no-auto-insert") o.fdsAuto = false;
        else if (a == "--no-manual-swap") o.fdsManual = false;
        else if (a == "--input") o.autoInput = next() == "auto";
        else if (a == "--port1") o.port1 = next();
        else if (a == "--port2") o.port2 = next();
        else if (a == "--exp") o.exp = next();
        else if (a == "--tape") o.tape = true;
        else if (a == "--full-thumbs") o.fullThumbs = true;
        else if (a == "--lockon") o.lockOn = next();
        else if (a == "--barcode") o.barcode = next();
        else if (a == "--tape-in") o.tapeIn = next();
        else if (a == "--tape-out") o.tapeOut = next();
        else if (a == "--hold") {
            std::string spec = next();
            size_t colon = spec.find(':'), dash = spec.find('-');
            if (colon == std::string::npos) { fprintf(stderr, "bad --hold %s\n", spec.c_str()); return 2; }
            std::string range = spec.substr(0, colon), items = spec.substr(colon + 1);
            HoldItem h;
            h.from = atoi(range.c_str());
            h.to = dash != std::string::npos && dash < colon ? atoi(range.c_str() + dash + 1) : h.from;
            for (size_t p = 0; p <= items.size();) {
                size_t q = items.find('+', p);
                if (items.compare(p, 5, "text=") == 0) q = std::string::npos;   // text may contain '+'
                if (q == std::string::npos) q = items.size();
                h.what = items.substr(p, q - p);
                if (!h.what.empty()) o.holds.push_back(h);
                p = q + 1;
            }
        }
        else if (a == "--devices") {
            printf("port devices:");
            for (int d = 0; d < int(fast::PortDev::Count); d++) printf(" %s", fast::portDevId(fast::PortDev(d)));
            printf("\nexpansion devices:");
            for (int d = 0; d < int(fast::ExpDev::Count); d++) printf(" %s", fast::expDevId(fast::ExpDev(d)));
            printf("\n");
            return 0;
        }
        else if (a == "--buttons" && i + 1 < argc) o.buttons = uint8_t(strtoul(argv[++i], nullptr, 16));
        else if (a == "--list") {
            // one UTF-8 path per line
            std::ifstream lf(fs::u8path(next()));
            std::string line;
            while (std::getline(lf, line)) {
                while (!line.empty() && (line.back() == 13 || line.back() == 10)) line.pop_back();
                if (!line.empty()) inputs.push_back(fs::u8path(line));
            }
        }
        else inputs.push_back(fs::u8path(a));
    }
    std::vector<fs::path> files;
    for (auto& in : inputs) {
        if (fs::is_directory(in)) {
            for (auto& e : fs::directory_iterator(in)) {
                auto ext = e.path().extension().wstring();
                for (auto& c : ext) c = wchar_t(towlower(c));
                if (ext == L".nes" || ext == L".fds") files.push_back(e.path());
            }
        } else files.push_back(in);
    }
    if (!o.filter.empty())
        files.erase(std::remove_if(files.begin(), files.end(), [&](const fs::path& p) {
            return utf8(p.filename().wstring()).find(o.filter) == std::string::npos; }), files.end());
    std::sort(files.begin(), files.end());
    if (files.empty()) { fprintf(stderr, "no ROMs\n"); return 2; }

    std::vector<uint8_t> bios;
    { std::ifstream bf(o.bios, std::ios::binary); bios.assign(std::istreambuf_iterator<char>(bf), {}); }
    fs::create_directories(fs::u8path(o.out + "/thumbs"));
    common::crc32Png(nullptr, 0);   // build the PNG CRC table before the threads start

    std::vector<Result> results(files.size());
    std::atomic<size_t> next{0};
    std::mutex mu;
    size_t done = 0;
    auto t0 = std::chrono::steady_clock::now();
    auto worker = [&]() {
        for (;;) {
            size_t i = next++;
            if (i >= files.size()) return;
            Result r = runOne(files[i], o, bios);
            std::lock_guard<std::mutex> lk(mu);
            results[i] = r;
            done++;
            printf("[%zu/%zu] %-6s %5.1fs  %s %s\n", done, files.size(), r.status.c_str(), r.secs, r.name.c_str(), r.detail.c_str());
            fflush(stdout);
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < o.threads; t++) th.emplace_back(worker);
    for (auto& t : th) t.join();

    std::string tsv = o.out + "/" + o.name + ".tsv";
    FILE* out = _wfopen(fs::u8path(tsv).wstring().c_str(), L"wb");
    if (!out) { fprintf(stderr, "cannot write %s\n", tsv.c_str()); return 1; }
    fprintf(out, "name\tstatus\tmapper\tsub\tfds_side\tframes\tdistinct\tlast_change\tcolors\tnmis\tirqs\tpc\thash\tsecs\tdetail\n");
    std::map<std::string, int> counts;
    for (auto& r : results) {
        counts[r.status]++;
        fprintf(out, "%s\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%llu\t%llu\t%04X\t%08X\t%.2f\t%s\n", r.name.c_str(), r.status.c_str(),
                r.mapper, r.submapper, r.fdsSide, r.frames, r.distinct, r.lastChange, r.colors,
                (unsigned long long)r.nmis, (unsigned long long)r.irqs, r.pc, r.hash, r.secs, r.detail.c_str());
    }
    fclose(out);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("done: %zu ROMs in %.0f s ->", files.size(), secs);
    for (auto& [k, v] : counts) printf(" %s=%d", k.c_str(), v);
    printf("\n");
    return 0;
}
