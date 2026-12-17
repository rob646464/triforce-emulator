// nes.exe: Win32 frontend for the fast core.
//
// Threads:
//   * UI thread    - window, menus, mouse (Zapper), drag & drop, painting.
//   * emu thread   - runs frames, paced by the waveOut queue (audio is the clock),
//                    hands each finished frame to the render thread.
//   * render thread- NTSC/CRT filtering at the window size (double-buffered), so a
//                    slow filter only drops displayed frames, never stalls emulation.
// All access to the Nes object is serialised by g.emuMutex.
//
// Command line: nes.exe [rom] [--zapper] [--port1 ID] [--port2 ID] [--exp ID] [--tape]
//   (device ids as listed by mass_boot --devices; they override the automatic
//   per-game choice for this session)
//
// Input: see fast::inputHelpText() (Input > Controls help). Devices are chosen
// per game automatically (NES 2.0 default expansion device, then a title list);
// a manual choice in the Input menu is remembered per game in nes.ini
// ([input] section, keyed by file name).
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <commdlg.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../common/palette.h"
#include "../fast/fds.h"
#include "../fast/input.h"
#include "../fast/input_devices.h"
#include "../fast/mappers_api.h"
#include "../fast/nes.h"
#include "../video/crt.h"
#include "../video/ntsc.h"
#include "controls.h"
#include "gamepads.h"
#include "library.h"

namespace {

enum Filter { kFilterNone = 0, kFilterRf = 1, kFilterComposite = 2, kFilterRgb = 3 };

enum MenuId {
    ID_OPEN = 100, ID_RESET, ID_POWER, ID_EXIT,
    ID_FDS_EJECT = 200, ID_FDS_SIDE, ID_FDS_NEXTDISK, ID_FDS_AUTO,
    ID_INPUT_AUTO = 300, ID_INPUT_INFO, ID_TAPE_ATTACH, ID_TAPE_INSERT, ID_TAPE_PLAY, ID_TAPE_RECORD,
    ID_TAPE_STOP, ID_TAPE_EJECT, ID_BARCODE, ID_KBMODE, ID_MOUSE_CAPTURE, ID_PC_MIC, ID_INPUT_HELP, ID_CONTROLS,
    ID_TF_BANK = 330,                                  // +0..3
    ID_PORT1_BASE = 340, ID_PORT2_BASE = 360,          // + PortDev
    ID_EXP_BASE = 1000,                                // + ExpDev
    ID_SCALE1 = 400, ID_SCALE2, ID_SCALE3, ID_SCALE4,
    ID_FILTER_NONE = 500, ID_FILTER_RF, ID_FILTER_COMPOSITE, ID_FILTER_RGB, ID_COMB,
    ID_LIBRARY = 600, ID_IMPORT, ID_RESCAN, ID_CLEAR_LIBRARY,
    ID_SORT_BASE = 700,
    ID_CONSOLE_AUTO = 800, ID_CONSOLE_NES, ID_CONSOLE_FAMICOM, ID_CONSOLE_PAL, ID_CONSOLE_DENDY,
    ID_CART_LOCKON = 900, ID_CART_LOCKON_REMOVE, ID_CART_DIP, ID_FDS_ADDDISK, ID_FDS_BLANK,
    ID_FDS_SIDE_BASE = 950, ID_FDS_SIDE_LAST = 999,
};

constexpr int kAudioRate = 48000;

struct App {
    HWND hwnd = nullptr;
    HMENU menu = nullptr;
    std::wstring exeDir, iniPath;

    // ---- emulation state (guarded by emuMutex)
    std::mutex emuMutex;
    fast::Nes nes;
    bool loaded = false;
    std::wstring romPath;
    // Declared after `nes`: destroyed first (its port devices point back at it).
    std::unique_ptr<fast::InputBus> bus;
    fast::InputConfig inputCfg;
    std::string inputHow;            // why the automatic choice was made
    bool inputOverride = false;      // manual choice for this game
    int lastFdsSide = 0;
    uint64_t lastFrameMc = 0;
    int phase = 0;

    // ---- input from the UI thread
    std::atomic<int> aimX{0}, aimY{0};
    std::atomic<bool> aimOn{false}, trigger{false}, rightButton{false};
    std::atomic<int> relX{0}, relY{0};             // raw mouse motion while captured
    std::atomic<bool> mouseCaptured{false};
    std::atomic<bool> keyboardMode{false};         // PC keyboard -> Famicom keyboard
    std::atomic<bool> micLevel{false};             // PC microphone above threshold
    pads::Manager pads;                            // PC game controllers
    controls::Config controls;                     // key / controller bindings (emuMutex)
    std::atomic<bool> controlsOpen{false};         // controls window open: no input to the game
    uint64_t inputFrame = 0;

    // ---- settings
    std::atomic<int> filter{kFilterComposite};
    std::atomic<bool> comb{false};
    std::atomic<bool> fdsAuto{true};   // automatic FDS disk side changes
    int console = 0;                   // 0 auto (by file name), 1 NES, 2 Famicom
    int scale = 3;
    bool pcMic = false;                // PC microphone drives the Famicom mic
    int turboFileBank = 0;
    // Command-line device overrides (this session only).
    bool cmdInput = false;
    fast::InputConfig cmdCfg;
    std::string cmdPort1, cmdPort2, cmdExp;
    bool cmdTape = false;
    std::wstring tapePath;             // last inserted / recording tape file

    // ---- frame hand-off emu -> render
    std::mutex frameMutex;
    std::condition_variable frameCv;
    bool frameReady = false;
    std::vector<uint16_t> pendingFb = std::vector<uint16_t>(256 * 240, 0x0F);
    std::vector<float> pendingAudio;
    int pendingPhase = 0;

    // ---- display buffer render -> UI
    std::mutex displayMutex;
    std::vector<uint32_t> display;
    int displayW = 0, displayH = 0;
    bool displayIsRaw = true;     // 256x240 sharp pixels
    std::atomic<int> clientW{768}, clientH{720};

    std::atomic<bool> running{true};

    // ---- game library (UI thread); emulation pauses while it is shown
    lib::LibraryView library;
    std::atomic<bool> showLibrary{false};
    HMENU sortMenu = nullptr;

    // ---- audio
    HWAVEOUT wave = nullptr;
    HANDLE waveEvent = nullptr;
    struct Buf { WAVEHDR hdr{}; std::vector<int16_t> data; bool queued = false; };
    std::vector<Buf> bufs;
};

App g;

// ------------------------------------------------------------------ helpers
std::wstring dirOf(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"." : p.substr(0, s);
}

// Narrow path the C++ runtime can open (ACP; 8.3 short name for others).
std::string narrowPath(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(size_t(std::max(n, 1)), '\0');
    BOOL lossy = FALSE;
    WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, s.data(), n, nullptr, &lossy);
    s.resize(strlen(s.c_str()));
    if (lossy) {
        wchar_t shortp[MAX_PATH];
        if (GetShortPathNameW(w.c_str(), shortp, MAX_PATH)) return narrowPath(shortp);
    }
    return s;
}

std::wstring widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(size_t(std::max(n, 1)), L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, w.data(), n);
    w.resize(wcslen(w.c_str()));
    return w;
}

bool readFile(const std::wstring& path, std::vector<uint8_t>& out) {
    std::ifstream f(narrowPath(path), std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

bool writeFile(const std::wstring& path, const std::vector<uint8_t>& d) {
    std::ofstream f(narrowPath(path), std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
    return bool(f);
}

void loadSettings() {
    const wchar_t* ini = g.iniPath.c_str();
    g.filter = std::clamp<int>(GetPrivateProfileIntW(L"nes", L"filter", kFilterComposite, ini), 0, 3);
    g.comb = GetPrivateProfileIntW(L"nes", L"comb", 0, ini) != 0;
    g.fdsAuto = GetPrivateProfileIntW(L"nes", L"fds_auto", 1, ini) != 0;
    g.console = std::clamp<int>(GetPrivateProfileIntW(L"nes", L"console", 0, ini), 0, 4);
    g.scale = std::clamp<int>(GetPrivateProfileIntW(L"nes", L"scale", 3, ini), 1, 4);
    g.pcMic = GetPrivateProfileIntW(L"input", L"pc_mic", 0, ini) != 0;
    g.turboFileBank = std::clamp<int>(GetPrivateProfileIntW(L"input", L"turbofile_bank", 0, ini), 0, 3);
    g.controls.load(g.iniPath);
}

void saveSettings() {
    const wchar_t* ini = g.iniPath.c_str();
    WritePrivateProfileStringW(L"nes", L"filter", std::to_wstring(g.filter.load()).c_str(), ini);
    WritePrivateProfileStringW(L"nes", L"comb", g.comb ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"nes", L"fds_auto", g.fdsAuto ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"nes", L"console", std::to_wstring(g.console).c_str(), ini);
    WritePrivateProfileStringW(L"nes", L"scale", std::to_wstring(g.scale).c_str(), ini);
    WritePrivateProfileStringW(L"input", L"pc_mic", g.pcMic ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"input", L"turbofile_bank", std::to_wstring(g.turboFileBank).c_str(), ini);
}

video::CrtSettings crtPreset(int f) {
    return f == kFilterRf ? video::presetRf() : f == kFilterRgb ? video::presetRgb() : video::presetComposite();
}

// ------------------------------------------------------------------ audio
void audioOpen() {
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 1;
    wf.nSamplesPerSec = kAudioRate;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 2;
    wf.nAvgBytesPerSec = kAudioRate * 2;
    g.waveEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (waveOutOpen(&g.wave, WAVE_MAPPER, &wf, DWORD_PTR(g.waveEvent), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        g.wave = nullptr;
        return;
    }
    g.bufs.resize(16);
}

void audioClose() {
    if (!g.wave) return;
    waveOutReset(g.wave);
    for (auto& b : g.bufs)
        if (b.queued) waveOutUnprepareHeader(g.wave, &b.hdr, sizeof(WAVEHDR));
    waveOutClose(g.wave);
    g.wave = nullptr;
}

// Samples submitted but not yet played.
size_t audioQueued() {
    size_t n = 0;
    for (auto& b : g.bufs) {
        if (!b.queued) continue;
        if (b.hdr.dwFlags & WHDR_DONE) {
            waveOutUnprepareHeader(g.wave, &b.hdr, sizeof(WAVEHDR));
            b.queued = false;
        } else n += b.data.size();
    }
    return n;
}

void audioSubmit(const std::vector<float>& s) {
    if (!g.wave || s.empty()) return;
    audioQueued();
    for (auto& b : g.bufs) {
        if (b.queued) continue;
        b.data.resize(s.size());
        for (size_t i = 0; i < s.size(); i++) {
            float v = std::clamp(s[i] * 1.2f, -1.0f, 1.0f);
            b.data[i] = int16_t(std::lrint(v * 32767.0f));
        }
        b.hdr = WAVEHDR{};
        b.hdr.lpData = reinterpret_cast<LPSTR>(b.data.data());
        b.hdr.dwBufferLength = DWORD(b.data.size() * 2);
        waveOutPrepareHeader(g.wave, &b.hdr, sizeof(WAVEHDR));
        waveOutWrite(g.wave, &b.hdr, sizeof(WAVEHDR));
        b.queued = true;
        return;
    }
    // All buffers busy: drop (only happens if the device stalls).
}

void setLibraryVisible(bool on);

// ------------------------------------------------------------------ ROM handling (caller holds emuMutex)
std::wstring savePath() { return g.romPath + L".sav"; }

void flushStorage();
// FDS disk images added with FDS > Insert another disk image (index = image - 1);
// an empty path is a blank disk, saved as <rom>.blank<N>.fds.
std::vector<std::wstring> g_extraDisks;
std::wstring extraDiskSavePath(size_t image) {
    const std::wstring& src = g_extraDisks[image - 1];
    return src.empty() ? g.romPath + L".blank" + std::to_wstring(image) + L".fds" : src + L".sav";
}
void writeSave() {
    flushStorage();
    if (!g.loaded || !g.nes.mapper()) return;
    if (auto* s = g.nes.mapper()->saveRam()) writeFile(savePath(), *s);
    if (auto* f = dynamic_cast<fast::FdsMapper*>(g.nes.mapper()))
        for (int i = 1; i < f->diskImageCount() && size_t(i) <= g_extraDisks.size(); i++)
            if (f->diskImageDirty(i)) writeFile(extraDiskSavePath(size_t(i)), f->exportDiskImage(i));
}

// ------------------------------------------------------------------ input devices (caller holds emuMutex)
std::string utf8Name(const std::wstring& path);
std::wstring romFileName() {
    size_t s = g.romPath.find_last_of(L"\\/");
    return s == std::wstring::npos ? g.romPath : g.romPath.substr(s + 1);
}

// Per-game manual choice: [input] <file name>=p1,p2,exp,tape
bool loadOverride(fast::InputConfig& c) {
    if (g.romPath.empty()) return false;
    wchar_t buf[256] = L"";
    GetPrivateProfileStringW(L"input", romFileName().c_str(), L"", buf, 256, g.iniPath.c_str());
    std::wstring v = buf;
    if (v.empty()) return false;
    std::string a(v.begin(), v.end());
    std::vector<std::string> f;
    for (size_t p = 0; p <= a.size();) {
        size_t q = a.find(',', p);
        if (q == std::string::npos) q = a.size();
        f.push_back(a.substr(p, q - p));
        p = q + 1;
    }
    if (f.size() < 4) return false;
    fast::parsePortDev(f[0], c.port[0]);
    fast::parsePortDev(f[1], c.port[1]);
    fast::parseExpDev(f[2], c.exp);
    c.dataRecorder = f[3] == "1";
    return true;
}

void saveOverride(const fast::InputConfig* c) {
    if (g.romPath.empty()) return;
    if (!c) { WritePrivateProfileStringW(L"input", romFileName().c_str(), nullptr, g.iniPath.c_str()); return; }
    std::string v = std::string(fast::portDevId(c->port[0])) + "," + fast::portDevId(c->port[1]) + "," +
                    fast::expDevId(c->exp) + "," + (c->dataRecorder ? "1" : "0");
    WritePrivateProfileStringW(L"input", romFileName().c_str(), std::wstring(v.begin(), v.end()).c_str(), g.iniPath.c_str());
}

bool isKeyboard(fast::ExpDev e) { return e == fast::ExpDev::FamilyKeyboard || e == fast::ExpDev::SuborKeyboard; }
bool usesRelativeMouse(const fast::InputConfig& c) {
    return c.exp == fast::ExpDev::HoriTrack;
}
bool usesPointer(const fast::InputConfig& c) {
    using E = fast::ExpDev; using P = fast::PortDev;
    for (P p : c.port) if (p == P::Zapper || p == P::ArkanoidNes) return true;
    return c.exp == E::FamicomZapper || c.exp == E::BandaiHyperShot || c.exp == E::ArkanoidFc ||
           c.exp == E::ArkanoidFc2 || c.exp == E::OekaKids || c.exp == E::Pachinko;
}

std::wstring storagePath(const wchar_t* name) { return g.exeDir + L"\\" + name; }

// Persistent peripheral storage (Turbo File, Battle Box): one file each next to nes.exe.
void flushStorage() {
    if (!g.bus) return;
    if (g.bus->turboFile().dirty()) { writeFile(storagePath(L"turbofile.bin"), g.bus->turboFile().data()); g.bus->turboFile().clearDirty(); }
    if (g.bus->battleBox().dirty()) { writeFile(storagePath(L"battlebox.bin"), g.bus->battleBox().data()); g.bus->battleBox().clearDirty(); }
}

void setupPorts() {
    if (!g.bus) {
        g.bus = std::make_unique<fast::InputBus>(g.nes);
        std::vector<uint8_t> d;
        if (readFile(storagePath(L"turbofile.bin"), d) && d.size() == g.bus->turboFile().data().size()) g.bus->turboFile().data() = d;
        if (readFile(storagePath(L"battlebox.bin"), d) && d.size() == g.bus->battleBox().data().size()) g.bus->battleBox().data() = d;
    }
    const bool famicom = g.nes.console() == fast::Nes::Console::Famicom;
    const common::Cart& cart = g.nes.cart();
    fast::InputConfig c = fast::defaultInputFor(cart.header, cart.nes2 && !cart.isFds, utf8Name(g.romPath), famicom, &g.inputHow);
    g.inputOverride = loadOverride(c);
    if (g.cmdInput) {
        if (!g.cmdPort1.empty()) fast::parsePortDev(g.cmdPort1, c.port[0]);
        if (!g.cmdPort2.empty()) fast::parsePortDev(g.cmdPort2, c.port[1]);
        if (!g.cmdExp.empty()) fast::parseExpDev(g.cmdExp, c.exp);
        if (g.cmdTape) c.dataRecorder = true;
    }
    c.famicom = famicom;
    bool wasKeyboard = isKeyboard(g.inputCfg.exp);
    g.inputCfg = c;
    g.bus->turboFile().setBank(g.turboFileBank);
    g.bus->configure(c);
    if (isKeyboard(c.exp) != wasKeyboard) g.keyboardMode = isKeyboard(c.exp);
}

// Apply a manual change of the device configuration (UI thread).
void setInputConfig(const fast::InputConfig& c, bool manual) {
    {
        std::lock_guard<std::mutex> lk(g.emuMutex);
        if (manual) saveOverride(&c); else saveOverride(nullptr);
        if (g.loaded) setupPorts();
        else g.inputCfg = c;
    }
    if (!usesRelativeMouse(g.inputCfg) && g.mouseCaptured) { g.mouseCaptured = false; ClipCursor(nullptr); }
}

void startFrameClock() {
    g.lastFrameMc = g.nes.masterClock();
    g.phase = 0;
    g.nes.audioBuffer().clear();
}

// File name only, UTF-8 (narrowPath may return an 8.3 short name without the region tag).
std::string utf8Name(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    int n = WideCharToMultiByte(CP_UTF8, 0, name.c_str(), int(name.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(std::max(n, 0)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, name.c_str(), int(name.size()), out.data(), n, nullptr, nullptr);
    return out;
}

void applyConsole() {
    using C = fast::Nes::Console;
    using R = fast::Nes::Region;
    // (images without an NES 2.0 header: by name)
    const bool nes2 = g.nes.cart().nes2, europe = utf8Name(g.romPath).find("(Europe") != std::string::npos;
    g.nes.setRegion(g.console == 3 ? R::Pal : g.console == 4 ? R::Dendy : g.console ? R::Ntsc : !nes2 && europe ? R::Pal : R::Auto);
    C c = g.console == 1 || g.console == 3 ? C::Nes : g.console == 2 || g.console == 4 ? C::Famicom
        : fast::Nes::consoleForFile(utf8Name(g.romPath), g.nes.mapper() && dynamic_cast<fast::FdsMapper*>(g.nes.mapper()));
    g.nes.setConsole(c);
}

bool openRom(const std::wstring& path, std::wstring* errOut) {
    std::lock_guard<std::mutex> lk(g.emuMutex);
    writeSave();
    common::Cart cart;
    std::string err;
    if (!cart.load(narrowPath(path), &err)) { *errOut = widen(err); return false; }
    std::wstring sav = path + L".sav";
    std::vector<uint8_t> savData;
    bool haveSave = readFile(sav, savData);
    if (cart.isFds) {
        // FDS BIOS: <exe>/bios/disksys.rom or <exe>/disksys.rom
        std::vector<uint8_t> bios;
        if (!readFile(g.exeDir + L"\\bios\\disksys.rom", bios) && !readFile(g.exeDir + L"\\disksys.rom", bios)) bios.clear();
        if (bios.size() != 8192) {
            *errOut = L"This is a Famicom Disk System image, which needs the FDS BIOS.\n\n"
                      L"Put the 8 KiB BIOS file 'disksys.rom' in\n  " + g.exeDir + L"\\bios\\\nor next to nes.exe.";
            return false;
        }
        g.nes.setFdsBios(bios);
        // A saved (written-to) disk image replaces the original sides.
        if (haveSave && savData.size() == cart.fdsSides.size() * size_t(fast::fdsdisk::kSideSize)) {
            for (size_t s = 0; s < cart.fdsSides.size(); s++) {
                std::vector<uint8_t> side(savData.begin() + long(s * fast::fdsdisk::kSideSize),
                                          savData.begin() + long((s + 1) * fast::fdsdisk::kSideSize));
                if (!fast::fdsdisk::savedSideTruncated(side, cart.fdsSides[s])) cart.fdsSides[s] = std::move(side);
            }
        }
    }
    g.loaded = false;
    if (!g.nes.loadCart(cart, &err)) { *errOut = widen(err); return false; }
    if (!cart.isFds && haveSave) {
        if (auto* s = g.nes.mapper()->saveRam())
            std::copy_n(savData.begin(), std::min(savData.size(), s->size()), s->begin());
    }
    g.romPath = path;
    g_extraDisks.clear();
    g.nes.setAudioRate(kAudioRate);
    applyConsole();
    setupPorts();
    g.nes.powerOn();
    g.bus->out(0);
    startFrameClock();
    g.lastFdsSide = 0;
    if (auto* f = dynamic_cast<fast::FdsMapper*>(g.nes.mapper())) f->autoInsert = g.fdsAuto;
    g.loaded = true;
    return true;
}

void refreshCartMenu();
void refreshFdsSides();
void uiOpenRom(const std::wstring& path) {
    std::wstring err;
    if (!openRom(path, &err)) {
        MessageBoxW(g.hwnd, err.c_str(), L"Cannot open ROM", MB_ICONERROR);
        return;
    }
    refreshCartMenu();
    refreshFdsSides();
    setLibraryVisible(false);
}

fast::FdsMapper* fds() { return g.loaded ? dynamic_cast<fast::FdsMapper*>(g.nes.mapper()) : nullptr; }

// ------------------------------------------------------------------ host input
// PC microphone: 8 kHz mono, 50 ms buffers; "loud" when the peak of the
// latest buffer exceeds ~10% of full scale.
struct PcMic {
    HWAVEIN in = nullptr;
    struct Buf { WAVEHDR hdr{}; std::vector<int16_t> d = std::vector<int16_t>(400); };
    Buf bufs[4];
    bool open() {
        if (in) return true;
        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = 1; wf.nSamplesPerSec = 8000;
        wf.wBitsPerSample = 16; wf.nBlockAlign = 2; wf.nAvgBytesPerSec = 16000;
        if (waveInOpen(&in, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { in = nullptr; return false; }
        for (auto& b : bufs) {
            b.hdr = WAVEHDR{};
            b.hdr.lpData = reinterpret_cast<LPSTR>(b.d.data());
            b.hdr.dwBufferLength = DWORD(b.d.size() * 2);
            waveInPrepareHeader(in, &b.hdr, sizeof b.hdr);
            waveInAddBuffer(in, &b.hdr, sizeof b.hdr);
        }
        waveInStart(in);
        return true;
    }
    void close() {
        if (!in) return;
        waveInReset(in);
        for (auto& b : bufs) waveInUnprepareHeader(in, &b.hdr, sizeof b.hdr);
        waveInClose(in);
        in = nullptr;
    }
    // Returns -1 if no new data, else whether the latest buffer was loud.
    int poll() {
        if (!in) return -1;
        int loud = -1;
        for (auto& b : bufs) {
            if (!(b.hdr.dwFlags & WHDR_DONE)) continue;
            int peak = 0;
            for (DWORD i = 0; i < b.hdr.dwBytesRecorded / 2; i++) peak = std::max(peak, std::abs(int(b.d[i])));
            loud = peak > 3300;
            b.hdr.dwFlags &= ~WHDR_DONE;
            waveInAddBuffer(in, &b.hdr, sizeof b.hdr);
        }
        return loud;
    }
};

fast::HostInput gatherInput() {
    fast::HostInput h;
    g.pads.poll();
    const bool focus = GetForegroundWindow() == g.hwnd;
    const bool kbMode = g.keyboardMode && isKeyboard(g.inputCfg.exp);
    if (focus) {
        for (int k = 1; k < 256; k++) if (GetAsyncKeyState(k) & 0x8000) h.keys[size_t(k)] = true;
        // Lock keys report their toggle in the low bit, not as a press: use the physical state only.
    }
    // Keyboard bindings are off in Famicom keyboard mode (the keys go to the keyboard).
    std::bitset<256> bindKeys = focus && !kbMode ? h.keys : std::bitset<256>();
    controls::Output o = controls::evaluate(g.controls, g.pads, bindKeys, g.inputFrame++);
    if (g.controlsOpen) o = controls::Output();
    for (int i = 0; i < 4; i++) {
        uint8_t pd = o.pad[i];
        if ((pd & 0x30) == 0x30) pd &= ~0x30;   // no opposite directions on a real pad
        if ((pd & 0xC0) == 0xC0) pd &= ~0xC0;
        h.pad[size_t(i)] = pd;
    }
    h.btn = o.btn;
    // Keys for the Famicom keyboard only in keyboard mode; F11/F12 never reach the game.
    if (isKeyboard(g.inputCfg.exp) && !kbMode) h.keys.reset();
    h.keys[VK_F11] = h.keys[VK_F12] = false;
    h.mic = o.mic || g.micLevel;
    h.mouseX = g.aimX; h.mouseY = g.aimY; h.mouseOn = g.aimOn;
    h.mouseL = g.trigger; h.mouseR = g.rightButton;
    h.mouseDx = g.relX.exchange(0);
    h.mouseDy = g.relY.exchange(0);
    return h;
}

// ------------------------------------------------------------------ emulation thread
void emuThread() {
    PcMic mic;
    LARGE_INTEGER freq, t0;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    double nextFrame = 0, frameRate = 60.0988;
    const size_t targetQueue = size_t(kAudioRate / 60.0988 * 3);   // ~3 frames of latency
    std::vector<float> frameAudio;
    while (g.running) {
        bool ran = false;
        {
            std::lock_guard<std::mutex> lk(g.emuMutex);
            if (g.loaded && !g.showLibrary) {
                if (g.pcMic && g.inputCfg.famicom) {
                    if (mic.open()) { int l = mic.poll(); if (l >= 0) g.micLevel = l != 0; }
                } else if (mic.in) { mic.close(); g.micLevel = false; }
                fast::HostInput hin = gatherInput();
                if (g.bus) g.bus->setHost(hin);
                if (auto* x = dynamic_cast<fast::CartExtensions*>(g.nes.mapper()))
                    if (x->hasMicrophone()) x->setMicrophone(hin.mic ? 1.f : 0.f);
                g.nes.runFrame();
                frameRate = g.nes.frameRate();
                frameAudio.swap(g.nes.audioBuffer());
                g.nes.audioBuffer().clear();
                int phase = g.phase;
                uint64_t mc = g.nes.masterClock();
                g.phase = int((g.phase + (2 * (mc - g.lastFrameMc)) % 12) % 12);
                g.lastFrameMc = mc;
                {
                    std::lock_guard<std::mutex> fl(g.frameMutex);
                    std::copy_n(g.nes.frame(), 256 * 240, g.pendingFb.begin());
                    g.pendingAudio = frameAudio;
                    g.pendingPhase = phase;
                    g.frameReady = true;
                }
                g.frameCv.notify_one();
                ran = true;
            }
        }
        if (!ran) { Sleep(10); continue; }
        // Write Turbo File / Battle Box changes every few seconds.
        static int flushCount = 0;
        if (++flushCount >= 300) { flushCount = 0; std::lock_guard<std::mutex> lk(g.emuMutex); flushStorage(); }
        // Pace: audio clock if available, else the performance counter.
        if (g.wave) {
            audioSubmit(frameAudio);
            while (g.running && audioQueued() > targetQueue) WaitForSingleObject(g.waveEvent, 4);
        } else {
            nextFrame += 1.0 / frameRate;
            for (;;) {
                LARGE_INTEGER t; QueryPerformanceCounter(&t);
                double now = double(t.QuadPart - t0.QuadPart) / double(freq.QuadPart);
                if (now >= nextFrame) { if (now - nextFrame > 0.2) nextFrame = now; break; }
                double ms = (nextFrame - now) * 1000.0;
                Sleep(ms > 2 ? DWORD(ms - 1) : 0);
            }
        }
    }
    mic.close();
}

// ------------------------------------------------------------------ render thread
void renderThread() {
    video::NtscCodec codec;
    video::CrtDisplay crt;
    video::DecodedFrame dec;
    std::vector<uint16_t> fb(256 * 240);
    std::vector<float> audio;
    std::vector<uint32_t> out;
    while (g.running) {
        int phase;
        {
            std::unique_lock<std::mutex> lk(g.frameMutex);
            g.frameCv.wait(lk, [] { return g.frameReady || !g.running; });
            if (!g.running) break;
            fb.swap(g.pendingFb);
            audio.swap(g.pendingAudio);
            phase = g.pendingPhase;
            g.frameReady = false;
            if (g.pendingFb.size() != fb.size()) g.pendingFb.resize(fb.size());
        }
        int f = g.filter;
        int w = std::max(1, g.clientW.load()), h = std::max(1, g.clientH.load());
        bool raw = f == kFilterNone;
        if (raw) {
            w = 256; h = 240;
            out.resize(size_t(w) * h);
            for (int i = 0; i < w * h; i++) out[i] = common::pixelToRgb(fb[size_t(i)]);
        } else {
            out.resize(size_t(w) * h);
            if (f == kFilterRgb) {
                video::CrtDisplay::fromRgb(fb.data(), dec);
            } else {
                video::NtscSettings ns;
                ns.rf = f == kFilterRf;
                ns.combFilter = g.comb;
                codec.process(fb.data(), phase, audio.data(), audio.size(), ns, dec);
            }
            crt.render(dec, crtPreset(f), out.data(), w, h);
        }
        {
            std::lock_guard<std::mutex> lk(g.displayMutex);
            g.display.swap(out);
            g.displayW = w; g.displayH = h; g.displayIsRaw = raw;
        }
        InvalidateRect(g.hwnd, nullptr, FALSE);
    }
}

// ------------------------------------------------------------------ geometry
// Picture rectangle of the sharp-pixel view inside the client area.
RECT rawRect(int cw, int ch) {
    int w = cw, h = cw * 240 / 256;
    if (h > ch) { h = ch; w = ch * 256 / 240; }
    RECT r{(cw - w) / 2, (ch - h) / 2, 0, 0};
    r.right = r.left + w; r.bottom = r.top + h;
    return r;
}

// Client pixel -> NES pixel, following the picture geometry of the active filter.
bool clientToNes(int px, int py, int& x, int& y) {
    int cw = g.clientW, ch = g.clientH;
    int f = g.filter;
    double fx, fy;
    if (f == kFilterNone) {
        RECT r = rawRect(cw, ch);
        if (px < r.left || px >= r.right || py < r.top || py >= r.bottom) return false;
        fx = double(px - r.left) * 256.0 / double(r.right - r.left);
        fy = double(py - r.top) * 240.0 / double(r.bottom - r.top);
    } else {
        // Inverse of CrtDisplay's mapping: 4:3 tube, barrel distortion, overscan.
        video::CrtSettings s = crtPreset(f);
        int tw = cw, th = ch;
        if (tw * 3 > th * 4) tw = th * 4 / 3; else th = tw * 3 / 4;
        int ox = (cw - tw) / 2, oy = (ch - th) / 2;
        double nx = ((px + 0.5 - ox) / tw) * 2 - 1, ny = ((py + 0.5 - oy) / th) * 2 - 1;
        double r2 = nx * nx * 0.75 + ny * ny * 0.5;
        double sx = nx * (1 + s.curvature * r2 * 1.33), sy = ny * (1 + s.curvature * r2);
        if (std::fabs(sx) > 1 || std::fabs(sy) > 1) return false;
        fx = 128.0 + sx * s.visibleDots * 0.5;
        fy = (120.0 - s.visibleLines * 0.5) + (sy + 1) * 0.5 * s.visibleLines;
    }
    x = int(std::floor(fx)); y = int(std::floor(fy));
    return x >= 0 && x < 256 && y >= 0 && y < 240;
}

void resizeForScale() {
    int w = g.filter == kFilterNone ? 256 * g.scale : 320 * g.scale;
    int h = 240 * g.scale;
    RECT r{0, 0, w, h};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, TRUE);
    SetWindowPos(g.hwnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
}

void updateMenuChecks() {
    for (int i = 0; i < 4; i++) CheckMenuItem(g.menu, ID_SCALE1 + i, MF_BYCOMMAND | (g.scale == i + 1 ? MF_CHECKED : MF_UNCHECKED));
    for (int i = 0; i < 4; i++) CheckMenuItem(g.menu, ID_FILTER_NONE + i, MF_BYCOMMAND | (g.filter == i ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(g.menu, ID_COMB, MF_BYCOMMAND | (g.comb ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(g.menu, ID_FDS_AUTO, MF_BYCOMMAND | (g.fdsAuto ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuRadioItem(g.menu, ID_CONSOLE_AUTO, ID_CONSOLE_DENDY, ID_CONSOLE_AUTO + g.console, MF_BYCOMMAND);
    EnableMenuItem(g.menu, ID_COMB, MF_BYCOMMAND | ((g.filter == kFilterRf || g.filter == kFilterComposite) ? MF_ENABLED : MF_GRAYED));
    {
        const fast::InputConfig& c = g.inputCfg;
        CheckMenuItem(g.menu, ID_INPUT_AUTO, MF_BYCOMMAND | (g.inputOverride ? MF_UNCHECKED : MF_CHECKED));
        for (int d = 0; d < int(fast::PortDev::Count); d++) {
            CheckMenuItem(g.menu, UINT(ID_PORT1_BASE + d), MF_BYCOMMAND | (int(c.port[0]) == d ? MF_CHECKED : MF_UNCHECKED));
            CheckMenuItem(g.menu, UINT(ID_PORT2_BASE + d), MF_BYCOMMAND | (int(c.port[1]) == d ? MF_CHECKED : MF_UNCHECKED));
        }
        for (int d = 0; d < int(fast::ExpDev::Count); d++)
            CheckMenuItem(g.menu, UINT(ID_EXP_BASE + d), MF_BYCOMMAND | (int(c.exp) == d ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(g.menu, ID_TAPE_ATTACH, MF_BYCOMMAND | (c.dataRecorder ? MF_CHECKED : MF_UNCHECKED));
        UINT tapeOn = MF_BYCOMMAND | (c.dataRecorder ? MF_ENABLED : MF_GRAYED);
        for (int id : {ID_TAPE_INSERT, ID_TAPE_PLAY, ID_TAPE_RECORD, ID_TAPE_STOP, ID_TAPE_EJECT}) EnableMenuItem(g.menu, UINT(id), tapeOn);
        for (int b = 0; b < 4; b++) CheckMenuItem(g.menu, UINT(ID_TF_BANK + b), MF_BYCOMMAND | (g.turboFileBank == b ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(g.menu, ID_KBMODE, MF_BYCOMMAND | (g.keyboardMode ? MF_CHECKED : MF_UNCHECKED));
        EnableMenuItem(g.menu, ID_KBMODE, MF_BYCOMMAND | (isKeyboard(c.exp) ? MF_ENABLED : MF_GRAYED));
        CheckMenuItem(g.menu, ID_MOUSE_CAPTURE, MF_BYCOMMAND | (g.mouseCaptured ? MF_CHECKED : MF_UNCHECKED));
        EnableMenuItem(g.menu, ID_MOUSE_CAPTURE, MF_BYCOMMAND | (usesRelativeMouse(c) ? MF_ENABLED : MF_GRAYED));
        CheckMenuItem(g.menu, ID_PC_MIC, MF_BYCOMMAND | (g.pcMic ? MF_CHECKED : MF_UNCHECKED));
        std::wstring info = L"Detected: " + widen(g.inputHow);
        ModifyMenuW(g.menu, ID_INPUT_INFO, MF_BYCOMMAND | MF_STRING | MF_GRAYED, ID_INPUT_INFO, info.c_str());
    }
    CheckMenuItem(g.menu, ID_LIBRARY, MF_BYCOMMAND | (g.showLibrary ? MF_CHECKED : MF_UNCHECKED));
    for (int i = 0; i < int(lib::Sort::Count); i++)
        CheckMenuItem(g.menu, ID_SORT_BASE + i, MF_BYCOMMAND | (int(g.library.sort()) == i ? MF_CHECKED : MF_UNCHECKED));
}

HMENU g_fdsSides = nullptr;
fast::CartExtensions* cartExt() { return g.loaded ? dynamic_cast<fast::CartExtensions*>(g.nes.mapper()) : nullptr; }

// Rebuilds FDS > Insert side: one entry per side of every inserted disk image.
void refreshFdsSides() {
    if (!g_fdsSides) return;
    while (GetMenuItemCount(g_fdsSides) > 0) DeleteMenu(g_fdsSides, 0, MF_BYPOSITION);
    auto* f = g.loaded ? dynamic_cast<fast::FdsMapper*>(g.nes.mapper()) : nullptr;
    if (!f) { AppendMenuW(g_fdsSides, MF_STRING | MF_GRAYED, 0, L"(no disk system game loaded)"); return; }
    int cur = f->currentSide();
    for (int i = 0; i < f->sideCount() && ID_FDS_SIDE_BASE + i <= ID_FDS_SIDE_LAST; i++) {
        int img = f->diskImageOfSide(i), first = i;
        while (first > 0 && f->diskImageOfSide(first - 1) == img) first--;
        int k = i - first;
        std::wstring label = L"Disk " + std::to_wstring(img + 1) + L" side " + std::wstring(1, wchar_t(L'A' + (k & 1)));
        if (k >= 2) label = L"Disk " + std::to_wstring(img + 1) + L"." + std::to_wstring(k / 2 + 1) + L" side " + std::wstring(1, wchar_t(L'A' + (k & 1)));
        AppendMenuW(g_fdsSides, MF_STRING | (i == cur ? MF_CHECKED : 0), UINT_PTR(ID_FDS_SIDE_BASE + i), label.c_str());
    }
}

void refreshCartMenu() {
    auto* x = cartExt();
    bool slot = x && x->hasLockOnSlot();
    std::wstring name = L"&Insert cartridge into slot...";
    if (slot) {
        std::string n = x->lockOnSlotName();
        name = L"&Insert " + std::wstring(n.begin(), n.end()) + L"...";
    }
    ModifyMenuW(g.menu, ID_CART_LOCKON, MF_BYCOMMAND | MF_STRING, ID_CART_LOCKON, name.c_str());
    EnableMenuItem(g.menu, ID_CART_LOCKON, MF_BYCOMMAND | (slot ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(g.menu, ID_CART_LOCKON_REMOVE, MF_BYCOMMAND | (slot && x->lockOnInserted() ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(g.menu, ID_CART_DIP, MF_BYCOMMAND | (x && x->dipSwitchCount() > 0 ? MF_ENABLED : MF_GRAYED));
    bool isFds = g.loaded && dynamic_cast<fast::FdsMapper*>(g.nes.mapper());
    EnableMenuItem(g.menu, ID_FDS_ADDDISK, MF_BYCOMMAND | (isFds ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(g.menu, ID_FDS_BLANK, MF_BYCOMMAND | (isFds ? MF_ENABLED : MF_GRAYED));
}

HMENU buildMenu() {
    HMENU bar = CreateMenu();
    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, ID_OPEN, L"&Open ROM/FDS...\tCtrl+O");
    AppendMenuW(file, MF_STRING, ID_IMPORT, L"&Import ROM folder...");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, ID_RESET, L"&Reset\tCtrl+R");
    AppendMenuW(file, MF_STRING, ID_POWER, L"&Power cycle\tCtrl+P");
    HMENU cons = CreatePopupMenu();
    AppendMenuW(cons, MF_STRING, ID_CONSOLE_AUTO, L"&Automatic (by game)");
    AppendMenuW(cons, MF_STRING, ID_CONSOLE_NES, L"&NES (USA)");
    AppendMenuW(cons, MF_STRING, ID_CONSOLE_FAMICOM, L"&Famicom");
    AppendMenuW(cons, MF_STRING, ID_CONSOLE_PAL, L"NES (&Europe, 50 Hz)");
    AppendMenuW(cons, MF_STRING, ID_CONSOLE_DENDY, L"&Dendy (50 Hz)");
    AppendMenuW(file, MF_POPUP, UINT_PTR(cons), L"&Console");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, ID_EXIT, L"E&xit");
    AppendMenuW(bar, MF_POPUP, UINT_PTR(file), L"&File");
    HMENU fdsm = CreatePopupMenu();
    AppendMenuW(fdsm, MF_STRING, ID_FDS_EJECT, L"&Eject / Insert disk\tF5");
    AppendMenuW(fdsm, MF_STRING, ID_FDS_SIDE, L"&Switch side (A/B)\tF6");
    AppendMenuW(fdsm, MF_STRING, ID_FDS_NEXTDISK, L"&Next disk\tF7");
    AppendMenuW(fdsm, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fdsm, MF_STRING, ID_FDS_AUTO, L"&Automatic disk changes");
    AppendMenuW(fdsm, MF_SEPARATOR, 0, nullptr);
    g_fdsSides = CreatePopupMenu();
    AppendMenuW(fdsm, MF_POPUP, UINT_PTR(g_fdsSides), L"Insert &side");
    AppendMenuW(fdsm, MF_STRING, ID_FDS_ADDDISK, L"Insert &another disk image...");
    AppendMenuW(fdsm, MF_STRING, ID_FDS_BLANK, L"Insert &blank disk");
    AppendMenuW(bar, MF_POPUP, UINT_PTR(fdsm), L"F&DS");
    HMENU cartm = CreatePopupMenu();
    AppendMenuW(cartm, MF_STRING, ID_CART_LOCKON, L"&Insert cartridge into slot...");
    AppendMenuW(cartm, MF_STRING, ID_CART_LOCKON_REMOVE, L"&Remove cartridge from slot");
    AppendMenuW(cartm, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(cartm, MF_STRING, ID_CART_DIP, L"&DIP switches / timer...");
    AppendMenuW(bar, MF_POPUP, UINT_PTR(cartm), L"&Cartridge");
    // Input menu. Cartridge-side controls (Datach barcodes, lock-on base carts,
    // Karaoke Studio mic) slot in here: the barcode entry is shared and the
    // microphone key/PC mic state is available as HostInput::mic.
    HMENU input = CreatePopupMenu();
    AppendMenuW(input, MF_STRING, ID_INPUT_AUTO, L"&Automatic for this game");
    AppendMenuW(input, MF_STRING | MF_GRAYED, ID_INPUT_INFO, L"Detected: -");
    AppendMenuW(input, MF_SEPARATOR, 0, nullptr);
    HMENU p1 = CreatePopupMenu(), p2 = CreatePopupMenu(), ex = CreatePopupMenu();
    for (int d = 0; d < int(fast::PortDev::Count); d++) {
        std::wstring n = widen(fast::portDevName(fast::PortDev(d)));
        AppendMenuW(p1, MF_STRING, UINT_PTR(ID_PORT1_BASE + d), n.c_str());
        AppendMenuW(p2, MF_STRING, UINT_PTR(ID_PORT2_BASE + d), n.c_str());
    }
    for (int d = 0; d < int(fast::ExpDev::Count); d++) {
        std::wstring n = widen(fast::expDevName(fast::ExpDev(d)));
        AppendMenuW(ex, MF_STRING, UINT_PTR(ID_EXP_BASE + d), n.c_str());
    }
    AppendMenuW(input, MF_POPUP, UINT_PTR(p1), L"Port &1");
    AppendMenuW(input, MF_POPUP, UINT_PTR(p2), L"Port &2");
    AppendMenuW(input, MF_POPUP, UINT_PTR(ex), L"&Expansion port");
    AppendMenuW(input, MF_STRING, ID_TAPE_ATTACH, L"&Data Recorder connected");
    HMENU tape = CreatePopupMenu();
    AppendMenuW(tape, MF_STRING, ID_TAPE_INSERT, L"&Insert tape (WAV)...");
    AppendMenuW(tape, MF_STRING, ID_TAPE_PLAY, L"&Play\tCtrl+F9");
    AppendMenuW(tape, MF_STRING, ID_TAPE_RECORD, L"&Record to new WAV...");
    AppendMenuW(tape, MF_STRING, ID_TAPE_STOP, L"&Stop\tCtrl+F10");
    AppendMenuW(tape, MF_STRING, ID_TAPE_EJECT, L"&Eject");
    AppendMenuW(input, MF_POPUP, UINT_PTR(tape), L"&Tape");
    AppendMenuW(input, MF_STRING, ID_BARCODE, L"Scan &barcode...\tCtrl+B");
    HMENU tf = CreatePopupMenu();
    for (int b = 0; b < 4; b++) AppendMenuW(tf, MF_STRING, UINT_PTR(ID_TF_BANK + b), (L"Bank " + std::to_wstring(b + 1)).c_str());
    AppendMenuW(input, MF_POPUP, UINT_PTR(tf), L"Turbo &File bank");
    AppendMenuW(input, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(input, MF_STRING, ID_KBMODE, L"&Keyboard mode (PC keys -> Famicom keyboard)\tF11");
    AppendMenuW(input, MF_STRING, ID_MOUSE_CAPTURE, L"&Capture mouse\tF12");
    AppendMenuW(input, MF_STRING, ID_PC_MIC, L"PC &microphone as Famicom mic");
    AppendMenuW(input, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(input, MF_STRING, ID_CONTROLS, L"Configure c&ontrols...	Ctrl+K");
    AppendMenuW(input, MF_STRING, ID_INPUT_HELP, L"Controls &help...");
    AppendMenuW(bar, MF_POPUP, UINT_PTR(input), L"&Input");
    HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, ID_SCALE1, L"Scale &1x");
    AppendMenuW(view, MF_STRING, ID_SCALE2, L"Scale &2x");
    AppendMenuW(view, MF_STRING, ID_SCALE3, L"Scale &3x");
    AppendMenuW(view, MF_STRING, ID_SCALE4, L"Scale &4x");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, ID_FILTER_NONE, L"Filter: &None (sharp pixels)");
    AppendMenuW(view, MF_STRING, ID_FILTER_RF, L"Filter: &RF");
    AppendMenuW(view, MF_STRING, ID_FILTER_COMPOSITE, L"Filter: &Composite");
    AppendMenuW(view, MF_STRING, ID_FILTER_RGB, L"Filter: R&GB");
    AppendMenuW(view, MF_STRING, ID_COMB, L"Co&mb filter");
    AppendMenuW(bar, MF_POPUP, UINT_PTR(view), L"&View");
    HMENU libm = CreatePopupMenu();
    AppendMenuW(libm, MF_STRING, ID_LIBRARY, L"Show &library\tEsc");
    AppendMenuW(libm, MF_SEPARATOR, 0, nullptr);
    g.sortMenu = CreatePopupMenu();
    for (int i = 0; i < int(lib::Sort::Count); i++)
        AppendMenuW(g.sortMenu, MF_STRING, ID_SORT_BASE + i, lib::sortName(lib::Sort(i)));
    AppendMenuW(libm, MF_POPUP, UINT_PTR(g.sortMenu), L"&Sort by\tTab");
    AppendMenuW(libm, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(libm, MF_STRING, ID_IMPORT, L"&Import ROM folder...");
    AppendMenuW(libm, MF_STRING, ID_RESCAN, L"&Rescan folders");
    AppendMenuW(libm, MF_STRING, ID_CLEAR_LIBRARY, L"&Forget imported folders");
    AppendMenuW(bar, MF_POPUP, UINT_PTR(libm), L"&Library");
    return bar;
}

void fdsCommand(int id) {
    std::lock_guard<std::mutex> lk(g.emuMutex);
    fast::FdsMapper* f = fds();
    if (!f) return;
    int cur = f->currentSide();
    if (cur >= 0) g.lastFdsSide = cur;
    int n = f->sideCount();
    switch (id) {
    case ID_FDS_EJECT:
        if (cur >= 0) f->eject(); else f->insert(g.lastFdsSide);
        break;
    case ID_FDS_SIDE: {
        int t = g.lastFdsSide ^ 1;
        if (t >= n) t = g.lastFdsSide;
        f->switchSide(t);
        g.lastFdsSide = t;
        break;
    }
    case ID_FDS_NEXTDISK: {
        int t = (g.lastFdsSide / 2 + 1) * 2;
        if (t >= n) t = 0;
        f->switchSide(t);
        g.lastFdsSide = t;
        break;
    }
    }
}

// ------------------------------------------------------------------ small text prompt (no resource file)
struct PromptData { const wchar_t* title; const wchar_t* text; std::wstring value; };

INT_PTR CALLBACK promptProc(HWND d, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_INITDIALOG: {
        auto* pd = reinterpret_cast<PromptData*>(lp);
        SetWindowLongPtrW(d, DWLP_USER, LONG_PTR(pd));
        SetWindowTextW(d, pd->title);
        SetDlgItemTextW(d, 100, pd->text);
        SetDlgItemTextW(d, 101, pd->value.c_str());
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            auto* pd = reinterpret_cast<PromptData*>(GetWindowLongPtrW(d, DWLP_USER));
            wchar_t buf[128] = L"";
            GetDlgItemTextW(d, 101, buf, 128);
            pd->value = buf;
            EndDialog(d, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) { EndDialog(d, IDCANCEL); return TRUE; }
        break;
    }
    return FALSE;
}

bool promptText(const wchar_t* title, const wchar_t* text, std::wstring& value) {
    // In-memory DLGTEMPLATE: static text, edit box, OK, Cancel.
    std::vector<WORD> t;
    auto align = [&]() { if (t.size() & 1) t.push_back(0); };
    auto dword = [&](DWORD v) { t.push_back(LOWORD(v)); t.push_back(HIWORD(v)); };
    auto str = [&](const wchar_t* s) { while (*s) t.push_back(WORD(*s++)); t.push_back(0); };
    auto item = [&](DWORD style, short x, short y, short cx, short cy, WORD id, WORD cls) {
        align();
        dword(style | WS_CHILD | WS_VISIBLE); dword(0);
        t.push_back(WORD(x)); t.push_back(WORD(y)); t.push_back(WORD(cx)); t.push_back(WORD(cy)); t.push_back(id);
        t.push_back(0xFFFF); t.push_back(cls); t.push_back(0); t.push_back(0);
    };
    dword(DS_MODALFRAME | DS_CENTER | DS_SETFONT | WS_POPUP | WS_CAPTION | WS_SYSMENU); dword(0);
    t.push_back(4); t.push_back(0); t.push_back(0); t.push_back(220); t.push_back(62);
    t.push_back(0); t.push_back(0); t.push_back(0);      // no menu, default class, empty title
    t.push_back(9); str(L"Segoe UI");
    item(SS_LEFT, 7, 7, 206, 10, 100, 0x0082);
    item(ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 7, 20, 206, 13, 101, 0x0081);
    item(BS_DEFPUSHBUTTON | WS_TABSTOP, 106, 40, 50, 14, IDOK, 0x0080);
    item(BS_PUSHBUTTON | WS_TABSTOP, 163, 40, 50, 14, IDCANCEL, 0x0080);
    // Button captions are set after creation (empty here).
    PromptData pd{title, text, value};
    HINSTANCE inst = GetModuleHandleW(nullptr);
    INT_PTR r = DialogBoxIndirectParamW(inst, reinterpret_cast<LPCDLGTEMPLATEW>(t.data()), g.hwnd,
        [](HWND d, UINT msg, WPARAM wp, LPARAM lp) -> INT_PTR {
            if (msg == WM_INITDIALOG) { SetDlgItemTextW(d, IDOK, L"OK"); SetDlgItemTextW(d, IDCANCEL, L"Cancel"); }
            return promptProc(d, msg, wp, lp);
        }, LPARAM(&pd));
    if (r != IDOK) return false;
    value = pd.value;
    return true;
}

std::wstring pickWav(bool save) {
    wchar_t file[MAX_PATH] = L"";
    OPENFILENAMEW of{};
    of.lStructSize = sizeof of;
    of.hwndOwner = g.hwnd;
    of.lpstrFilter = L"Tape images (*.wav)\0*.wav\0All files\0*.*\0";
    of.lpstrFile = file;
    of.nMaxFile = MAX_PATH;
    of.lpstrDefExt = L"wav";
    if (save) {
        of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        return GetSaveFileNameW(&of) ? std::wstring(file) : std::wstring();
    }
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    return GetOpenFileNameW(&of) ? std::wstring(file) : std::wstring();
}

void updateTitle();

// Stops the tape; a finished recording is written to g.tapePath.
void tapeStop() {
    std::lock_guard<std::mutex> lk(g.emuMutex);
    if (!g.bus) return;
    auto& t = g.bus->tape();
    bool wasRecording = t.state() == fast::DataRecorder::State::Recording;
    t.stop();
    if (wasRecording && !g.tapePath.empty() && !writeFile(g.tapePath, t.saveWav()))
        MessageBoxW(g.hwnd, (L"Cannot write " + g.tapePath).c_str(), L"Tape", MB_ICONERROR);
}

void tapeCommand(int id) {
    if (!g.bus) return;
    switch (id) {
    case ID_TAPE_INSERT: {
        std::wstring f = pickWav(false);
        if (f.empty()) return;
        tapeStop();
        std::vector<uint8_t> d;
        std::string err;
        std::lock_guard<std::mutex> lk(g.emuMutex);
        if (!readFile(f, d) || !g.bus->tape().loadWav(d, &err)) {
            MessageBoxW(g.hwnd, (L"Cannot load the tape: " + widen(err)).c_str(), L"Tape", MB_ICONERROR);
            return;
        }
        g.tapePath = f;
        break;
    }
    case ID_TAPE_PLAY: { tapeStop(); std::lock_guard<std::mutex> lk(g.emuMutex); g.bus->tape().play(); break; }
    case ID_TAPE_RECORD: {
        std::wstring f = pickWav(true);
        if (f.empty()) return;
        tapeStop();
        std::lock_guard<std::mutex> lk(g.emuMutex);
        g.tapePath = f;
        g.bus->tape().record();
        break;
    }
    case ID_TAPE_STOP: tapeStop(); break;
    case ID_TAPE_EJECT: {
        tapeStop();
        std::lock_guard<std::mutex> lk(g.emuMutex);
        g.bus->tape().insertBlank();
        g.tapePath.clear();
        break;
    }
    }
    updateTitle();
}

// Barcode entry: Barcode Battler II on the expansion port. (The Datach
// cartridge reader will be routed from here as well.)
std::wstring pickCartFile(const wchar_t* title, const wchar_t* filter) {
    wchar_t file[MAX_PATH] = L"";
    OPENFILENAMEW of{};
    of.lStructSize = sizeof of;
    of.hwndOwner = g.hwnd;
    of.lpstrTitle = title;
    of.lpstrFilter = filter;
    of.lpstrFile = file;
    of.nMaxFile = MAX_PATH;
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    return GetOpenFileNameW(&of) ? std::wstring(file) : std::wstring();
}

// Loads an iNES/FDS image, or a raw ROM dump (sub-cassettes) as PRG data.
bool loadAnyCart(const std::wstring& path, common::Cart& c, std::string* err) {
    std::vector<uint8_t> d;
    if (!readFile(path, d)) { *err = "cannot read the file"; return false; }
    bool ines = d.size() >= 16 && d[0] == 'N' && d[1] == 'E' && d[2] == 'S' && d[3] == 0x1A;
    size_t dot = path.find_last_of(L'.');
    std::wstring ext = dot == std::wstring::npos ? L"" : path.substr(dot);
    for (auto& ch : ext) ch = wchar_t(towlower(ch));
    if (ines || ext == L".fds") return c.load(narrowPath(path), err);
    c = common::Cart{};
    c.prg = std::move(d);
    return true;
}

void cartCommand(int id) {
    if (id == ID_CART_LOCKON) {
        std::wstring path = pickCartFile(L"Insert cartridge into slot",
            L"Cartridges (*.nes;*.bin;*.rom)\0*.nes;*.bin;*.rom\0All files\0*.*\0");
        if (path.empty()) return;
        common::Cart c;
        std::string err;
        std::lock_guard<std::mutex> lk(g.emuMutex);
        auto* x = cartExt();
        if (!x || !loadAnyCart(path, c, &err) || !x->setLockOnCart(&c, &err)) {
            MessageBoxW(g.hwnd, std::wstring(err.begin(), err.end()).c_str(), L"Insert cartridge", MB_ICONWARNING);
            return;
        }
        g.nes.reset();     // Game Genie / PAR start the inserted game from reset
    } else if (id == ID_CART_LOCKON_REMOVE) {
        std::lock_guard<std::mutex> lk(g.emuMutex);
        if (auto* x = cartExt()) { x->setLockOnCart(nullptr, nullptr); g.nes.reset(); }
    } else if (id == ID_CART_DIP) {
        int count = 0, value = 0;
        double t = -1;
        {
            std::lock_guard<std::mutex> lk(g.emuMutex);
            auto* x = cartExt();
            if (!x || !x->dipSwitchCount()) return;
            count = x->dipSwitchCount(); value = x->dipSwitches(); t = x->timerSeconds();
        }
        std::wstring text = L"DIP switches as a number 0-" + std::to_wstring((1 << count) - 1) +
            L".\nNWC / Campus Challenge timer = (16 + value) x 18.7 s (default 4 = 6 min 15 s).";
        if (t >= 0) text += L"\nTimer running: " + std::to_wstring(int(t)) + L" s.";
        std::wstring v = std::to_wstring(value);
        if (!promptText(L"DIP switches", text.c_str(), v)) return;
        int nv = _wtoi(v.c_str());
        if (nv < 0 || nv >= (1 << count)) { MessageBoxW(g.hwnd, L"Value out of range.", L"DIP switches", MB_ICONWARNING); return; }
        std::lock_guard<std::mutex> lk(g.emuMutex);
        if (auto* x = cartExt()) x->setDipSwitches(nv);
    } else if (id == ID_FDS_ADDDISK || id == ID_FDS_BLANK) {
        std::wstring path;
        if (id == ID_FDS_ADDDISK) {
            path = pickCartFile(L"Insert another disk image", L"Disk images (*.fds)\0*.fds\0All files\0*.*\0");
            if (path.empty()) return;
        }
        common::Cart c;
        std::string err;
        if (id == ID_FDS_ADDDISK) {
            if (!c.load(narrowPath(path), &err) || !c.isFds) {
                MessageBoxW(g.hwnd, L"That is not a disk image.", L"FDS", MB_ICONWARNING);
                return;
            }
            std::vector<uint8_t> sav;     // written-to copy from an earlier session
            if (readFile(path + L".sav", sav) && sav.size() == c.fdsSides.size() * size_t(fast::fdsdisk::kSideSize))
                for (size_t k = 0; k < c.fdsSides.size(); k++) {
                    std::vector<uint8_t> s(sav.begin() + long(k * fast::fdsdisk::kSideSize),
                                           sav.begin() + long((k + 1) * fast::fdsdisk::kSideSize));
                    if (!fast::fdsdisk::savedSideTruncated(s, c.fdsSides[k])) c.fdsSides[k] = std::move(s);
                }
        }
        std::lock_guard<std::mutex> lk(g.emuMutex);
        auto* f = fds();
        if (!f) return;
        int side = id == ID_FDS_ADDDISK ? f->addDiskImage(c, &err) : f->addBlankDisk(2);
        if (side < 0) { MessageBoxW(g.hwnd, std::wstring(err.begin(), err.end()).c_str(), L"FDS", MB_ICONWARNING); return; }
        g_extraDisks.push_back(path);
        f->switchSide(side);
        g.lastFdsSide = side;
    }
    refreshCartMenu();
    refreshFdsSides();
}

void barcodeCommand() {
    std::wstring v;
    if (!promptText(L"Scan barcode", L"Barcode digits (EAN-13 or EAN-8; shorter codes are zero-padded):", v)) return;
    std::string d(v.begin(), v.end());
    std::lock_guard<std::mutex> lk(g.emuMutex);
    if (g.bus && g.bus->barcode()) {
        if (!g.bus->barcode()->scan(d)) MessageBoxW(g.hwnd, L"Enter 1 to 13 digits.", L"Barcode", MB_ICONWARNING);
        return;
    }
    if (auto* x = cartExt(); x && x->hasBarcodeReader()) {
        std::string err;
        if (!x->scanBarcode(d, &err)) MessageBoxW(g.hwnd, std::wstring(err.begin(), err.end()).c_str(), L"Barcode", MB_ICONWARNING);
        return;
    }
    MessageBoxW(g.hwnd, L"No barcode reader is connected.\nSelect Input > Expansion port > Barcode Battler II,\nor load a Datach game.",
                L"Barcode", MB_ICONINFORMATION);
}

void setMouseCapture(bool on) {
    if (on == g.mouseCaptured) return;
    g.mouseCaptured = on;
    if (on) {
        RECT r; GetClientRect(g.hwnd, &r);
        MapWindowPoints(g.hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
        ClipCursor(&r);
        while (ShowCursor(FALSE) >= 0) {}
    } else {
        ClipCursor(nullptr);
        while (ShowCursor(TRUE) < 0) {}
    }
    g.relX = 0; g.relY = 0;
    updateMenuChecks();
    updateTitle();
}

void updateTitle() {
    std::wstring title = L"nes";
    if (g.showLibrary) title += L" \u2014 Library";
    else if (g.loaded) {
        title += L" \u2014 " + romFileName();
        if (g.keyboardMode && isKeyboard(g.inputCfg.exp)) title += L"  [keyboard mode: F11 to leave]";
        if (g.mouseCaptured) title += L"  [mouse captured: F12 to release]";
        if (g.bus && g.inputCfg.dataRecorder) {
            auto st = g.bus->tape().state();
            if (st != fast::DataRecorder::State::Stopped) {
                wchar_t b[64];
                swprintf(b, 64, L"  [tape %s %.0f s]", st == fast::DataRecorder::State::Playing ? L"playing" : L"recording",
                         g.bus->tape().positionSeconds());
                title += b;
            }
        }
    }
    SetWindowTextW(g.hwnd, title.c_str());
}

void setLibraryVisible(bool on) {
    g.showLibrary = on;
    if (!on) g.aimOn = false;
    if (on) setMouseCapture(false);
    updateTitle();
    updateMenuChecks();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

std::wstring pickFolder() {
    std::wstring out;
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return out;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Import a folder of NES / FDS games");
    if (SUCCEEDED(dlg->Show(g.hwnd))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = p; CoTaskMemFree(p); }
            item->Release();
        }
    }
    dlg->Release();
    return out;
}

void onCommand(int id) {
    if (id >= ID_PORT1_BASE && id < ID_PORT2_BASE + int(fast::PortDev::Count) &&
        (id < ID_PORT1_BASE + int(fast::PortDev::Count) || id >= ID_PORT2_BASE)) {
        fast::InputConfig c = g.inputCfg;
        int port = id >= ID_PORT2_BASE ? 1 : 0;
        c.port[port] = fast::PortDev(id - (port ? ID_PORT2_BASE : ID_PORT1_BASE));
        setInputConfig(c, true); updateMenuChecks(); updateTitle();
        return;
    }
    if (id >= ID_EXP_BASE && id < ID_EXP_BASE + int(fast::ExpDev::Count)) {
        fast::InputConfig c = g.inputCfg;
        c.exp = fast::ExpDev(id - ID_EXP_BASE);
        setInputConfig(c, true); updateMenuChecks(); updateTitle();
        return;
    }
    if (id >= ID_TF_BANK && id < ID_TF_BANK + 4) {
        g.turboFileBank = id - ID_TF_BANK;
        { std::lock_guard<std::mutex> lk(g.emuMutex); if (g.bus) g.bus->turboFile().setBank(g.turboFileBank); }
        updateMenuChecks(); saveSettings();
        return;
    }
    if (id >= ID_SORT_BASE && id < ID_SORT_BASE + int(lib::Sort::Count)) {
        g.library.setSort(lib::Sort(id - ID_SORT_BASE));
        updateMenuChecks();
        return;
    }
    switch (id) {
    case ID_OPEN: {
        wchar_t file[MAX_PATH] = L"";
        OPENFILENAMEW of{};
        of.lStructSize = sizeof of;
        of.hwndOwner = g.hwnd;
        of.lpstrFilter = L"NES / FDS images (*.nes;*.fds)\0*.nes;*.fds\0All files\0*.*\0";
        of.lpstrFile = file;
        of.nMaxFile = MAX_PATH;
        of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameW(&of)) uiOpenRom(file);
        break;
    }
    case ID_RESET: { std::lock_guard<std::mutex> lk(g.emuMutex); if (g.loaded) g.nes.reset(); break; }
    case ID_POWER: {
        std::lock_guard<std::mutex> lk(g.emuMutex);
        if (g.loaded) { writeSave(); g.nes.powerOn(); g.bus->out(0); startFrameClock(); }
        break;
    }
    case ID_EXIT: DestroyWindow(g.hwnd); break;
    default:
        if (id >= ID_FDS_SIDE_BASE && id <= ID_FDS_SIDE_LAST) {
            {
                std::lock_guard<std::mutex> lk(g.emuMutex);
                if (auto* f = fds(); f && id - ID_FDS_SIDE_BASE < f->sideCount()) {
                    f->switchSide(id - ID_FDS_SIDE_BASE);
                    g.lastFdsSide = id - ID_FDS_SIDE_BASE;
                }
            }
            refreshFdsSides();
        }
        break;
    case ID_CONSOLE_AUTO: case ID_CONSOLE_NES: case ID_CONSOLE_FAMICOM: case ID_CONSOLE_PAL: case ID_CONSOLE_DENDY: {
        std::lock_guard<std::mutex> lk(g.emuMutex);
        g.console = id - ID_CONSOLE_AUTO;
        if (g.loaded) { writeSave(); applyConsole(); setupPorts(); g.nes.powerOn(); g.bus->out(0); startFrameClock(); }
        updateMenuChecks(); saveSettings();
        break;
    }
    case ID_FDS_EJECT: case ID_FDS_SIDE: case ID_FDS_NEXTDISK: fdsCommand(id); refreshFdsSides(); break;
    case ID_INPUT_AUTO: setInputConfig(g.inputCfg, false); updateMenuChecks(); updateTitle(); break;
    case ID_TAPE_ATTACH: {
        fast::InputConfig c = g.inputCfg;
        c.dataRecorder = !c.dataRecorder;
        if (!c.dataRecorder) tapeStop();
        setInputConfig(c, true); updateMenuChecks();
        break;
    }
    case ID_TAPE_INSERT: case ID_TAPE_PLAY: case ID_TAPE_RECORD: case ID_TAPE_STOP: case ID_TAPE_EJECT:
        tapeCommand(id); break;
    case ID_BARCODE: barcodeCommand(); break;
    case ID_CART_LOCKON: case ID_CART_LOCKON_REMOVE: case ID_CART_DIP:
    case ID_FDS_ADDDISK: case ID_FDS_BLANK: cartCommand(id); break;
    case ID_KBMODE: g.keyboardMode = !g.keyboardMode; updateMenuChecks(); updateTitle(); break;
    case ID_MOUSE_CAPTURE: setMouseCapture(!g.mouseCaptured); break;
    case ID_PC_MIC: g.pcMic = !g.pcMic; updateMenuChecks(); saveSettings(); break;
    case ID_CONTROLS: {
        controls::Config c;
        { std::lock_guard<std::mutex> lk(g.emuMutex); c = g.controls; }
        g.controlsOpen = true;
        if (controls::showDialog(g.hwnd, c, g.pads)) {
            { std::lock_guard<std::mutex> lk(g.emuMutex); g.controls = c; }
            c.save(g.iniPath);
        }
        g.controlsOpen = false;
        break;
    }
    case ID_INPUT_HELP: MessageBoxW(g.hwnd, widen(fast::inputHelpText()).c_str(), L"Controls", MB_OK); break;
    case ID_SCALE1: case ID_SCALE2: case ID_SCALE3: case ID_SCALE4:
        g.scale = id - ID_SCALE1 + 1; resizeForScale(); updateMenuChecks(); saveSettings(); break;
    case ID_FILTER_NONE: case ID_FILTER_RF: case ID_FILTER_COMPOSITE: case ID_FILTER_RGB: {
        bool wasRaw = g.filter == kFilterNone;
        g.filter = id - ID_FILTER_NONE;
        if (wasRaw != (g.filter == kFilterNone)) resizeForScale();
        updateMenuChecks(); saveSettings();
        break;
    }
    case ID_COMB: g.comb = !g.comb; updateMenuChecks(); saveSettings(); break;
    case ID_FDS_AUTO: {
        g.fdsAuto = !g.fdsAuto;
        {
            std::lock_guard<std::mutex> lk(g.emuMutex);
            if (auto* f = fds()) f->autoInsert = g.fdsAuto;
        }
        updateMenuChecks(); saveSettings();
        break;
    }
    case ID_LIBRARY: setLibraryVisible(!g.showLibrary || !g.loaded); break;
    case ID_IMPORT: {
        std::wstring dir = pickFolder();
        if (!dir.empty()) { g.library.addFolder(dir); setLibraryVisible(true); }
        break;
    }
    case ID_RESCAN: g.library.rescan(); setLibraryVisible(true); break;
    case ID_CLEAR_LIBRARY:
        if (MessageBoxW(g.hwnd, L"Remove all imported folders from the library?\n(Your ROM files are not touched.)", L"Library",
                        MB_OKCANCEL | MB_ICONQUESTION) == IDOK)
            g.library.clearFolders();
        break;
    }
}

void paint(HDC dc) {
    RECT cr; GetClientRect(g.hwnd, &cr);
    int cw = cr.right, ch = cr.bottom;
    if (g.showLibrary) { g.library.paint(dc, cw, ch); return; }
    std::lock_guard<std::mutex> lk(g.displayMutex);
    if (g.display.empty()) { FillRect(dc, &cr, HBRUSH(GetStockObject(BLACK_BRUSH))); return; }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = g.displayW;
    bi.bmiHeader.biHeight = -g.displayH;          // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    RECT r = g.displayIsRaw ? rawRect(cw, ch) : RECT{0, 0, cw, ch};
    // Black bars around the picture.
    HBRUSH black = HBRUSH(GetStockObject(BLACK_BRUSH));
    RECT b;
    b = {0, 0, cw, r.top}; FillRect(dc, &b, black);
    b = {0, r.bottom, cw, ch}; FillRect(dc, &b, black);
    b = {0, r.top, r.left, r.bottom}; FillRect(dc, &b, black);
    b = {r.right, r.top, cw, r.bottom}; FillRect(dc, &b, black);
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, 0, 0, g.displayW, g.displayH,
                  g.display.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
}

void updateAim(LPARAM lp) {
    int x, y;
    bool on = clientToNes(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), x, y);
    g.aimX = x; g.aimY = y; g.aimOn = on;
}

LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COMMAND: onCommand(LOWORD(wp)); return 0;
    case WM_SIZE:
        g.clientW = std::max(1, int(LOWORD(lp)));
        g.clientH = std::max(1, int(HIWORD(lp)));
        g.library.onSize(g.clientW, g.clientH);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        paint(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_DEVICECHANGE: g.pads.deviceChange(); break;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(g.mouseCaptured ? nullptr : LoadCursor(nullptr, g.showLibrary || !usesPointer(g.inputCfg) ? IDC_ARROW : IDC_CROSS));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        if (g.showLibrary) { g.library.onMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0; }
        updateAim(lp);
        return 0;
    }
    case WM_MOUSELEAVE: g.aimOn = false; g.library.onMouseLeave(); return 0;
    case WM_MOUSEWHEEL: if (g.showLibrary) g.library.onWheel(GET_WHEEL_DELTA_WPARAM(wp)); return 0;
    case WM_INPUT: {
        RAWINPUT ri;
        UINT sz = sizeof ri;
        if (GetRawInputData(HRAWINPUT(lp), RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
            ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) && g.mouseCaptured) {
            g.relX += ri.data.mouse.lLastX;
            g.relY += ri.data.mouse.lLastY;
        }
        break;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) { setMouseCapture(false); g.trigger = false; g.rightButton = false; }
        break;
    case WM_LBUTTONDBLCLK:
        if (g.showLibrary) { g.library.onDoubleClick(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0; }
        [[fallthrough]];
    case WM_LBUTTONDOWN:
        if (g.showLibrary) { g.library.onMouseDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0; }
        if (!g.mouseCaptured && usesRelativeMouse(g.inputCfg) && g.loaded) { setMouseCapture(true); return 0; }
        SetCapture(h); updateAim(lp); g.trigger = true; return 0;
    case WM_LBUTTONUP:
        if (g.showLibrary) { g.library.onMouseUp(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0; }
        ReleaseCapture(); g.trigger = false; return 0;
    case WM_RBUTTONDOWN: if (!g.showLibrary) g.rightButton = true; return 0;
    case WM_RBUTTONUP: g.rightButton = false; return 0;
    case WM_CHAR:
        if (g.showLibrary) g.library.onChar(wchar_t(wp));
        return 0;
    case WM_SYSKEYDOWN: case WM_SYSKEYUP: case WM_SYSCHAR:
        // In keyboard mode Alt is GRPH: keep it from opening the menu bar.
        if (g.keyboardMode && isKeyboard(g.inputCfg.exp) && !g.showLibrary && wp != VK_F4) return 0;
        break;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_KEYMENU && lp == 0 && g.keyboardMode && isKeyboard(g.inputCfg.exp) && !g.showLibrary) return 0;
        break;
    case WM_TIMER:
        if (g.bus && g.inputCfg.dataRecorder && g.bus->tape().state() != fast::DataRecorder::State::Stopped) updateTitle();
        return 0;
    case WM_KEYDOWN: {
        bool ctrl = GetKeyState(VK_CONTROL) & 0x8000;
        if (wp == VK_F11 && !g.showLibrary) { onCommand(ID_KBMODE); return 0; }
        if (wp == VK_F12 && !g.showLibrary) { if (usesRelativeMouse(g.inputCfg)) setMouseCapture(!g.mouseCaptured); return 0; }
        // In keyboard mode every other key belongs to the Famicom keyboard.
        if (g.keyboardMode && isKeyboard(g.inputCfg.exp) && !g.showLibrary) return 0;
        if (ctrl && wp == 'B') { onCommand(ID_BARCODE); return 0; }
        if (ctrl && wp == 'K') { onCommand(ID_CONTROLS); return 0; }
        if (ctrl && wp == VK_F9) { onCommand(ID_TAPE_PLAY); return 0; }
        if (ctrl && wp == VK_F10) { onCommand(ID_TAPE_STOP); return 0; }
        if (ctrl && wp == 'L') { onCommand(ID_LIBRARY); return 0; }
        if (g.showLibrary && !ctrl && g.library.onKey(wp)) return 0;
        if (wp == VK_ESCAPE) { setLibraryVisible(!g.showLibrary || !g.loaded); return 0; }
        if (ctrl && wp == 'O') onCommand(ID_OPEN);
        else if (ctrl && wp == 'R') onCommand(ID_RESET);
        else if (ctrl && wp == 'P') onCommand(ID_POWER);
        else if (wp == VK_F5) onCommand(ID_FDS_EJECT);
        else if (wp == VK_F6) onCommand(ID_FDS_SIDE);
        else if (wp == VK_F7) onCommand(ID_FDS_NEXTDISK);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP d = HDROP(wp);
        wchar_t path[MAX_PATH];
        if (DragQueryFileW(d, 0, path, MAX_PATH)) {
            DWORD attr = GetFileAttributesW(path);
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
                UINT n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0);
                for (UINT i = 0; i < n; i++)
                    if (DragQueryFileW(d, i, path, MAX_PATH) && (GetFileAttributesW(path) & FILE_ATTRIBUTE_DIRECTORY))
                        g.library.addFolder(path);
                setLibraryVisible(true);
            } else uiOpenRom(path);
        }
        DragFinish(d);
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g.exeDir = dirOf(exe);
    g.iniPath = g.exeDir + L"\\nes.ini";
    loadSettings();

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring romArg;
    for (int i = 1; i < argc; i++) {
        std::wstring a = argv[i];
        auto nextArg = [&]() { return i + 1 < argc ? std::wstring(argv[++i]) : std::wstring(); };
        auto narrow = [](const std::wstring& w) { return std::string(w.begin(), w.end()); };
        if (a == L"--zapper") { g.cmdInput = true; g.cmdPort2 = "zapper"; }
        else if (a == L"--port1") { g.cmdInput = true; g.cmdPort1 = narrow(nextArg()); }
        else if (a == L"--port2") { g.cmdInput = true; g.cmdPort2 = narrow(nextArg()); }
        else if (a == L"--exp") { g.cmdInput = true; g.cmdExp = narrow(nextArg()); }
        else if (a == L"--tape") { g.cmdInput = true; g.cmdTape = true; }
        else if (!a.empty() && a[0] != L'-') romArg = a;
    }
    LocalFree(argv);

    WNDCLASSW wc{};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.style = CS_DBLCLKS;
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"NesHybridWindow";
    RegisterClassW(&wc);
    g.menu = buildMenu();
    g.hwnd = CreateWindowW(wc.lpszClassName, L"nes", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 800, 760,
                           nullptr, g.menu, inst, nullptr);
    DragAcceptFiles(g.hwnd, TRUE);
    g.pads.setWindow(g.hwnd);
    {
        RAWINPUTDEVICE rid{0x01, 0x02, 0, g.hwnd};   // mouse, for Hori Track motion
        RegisterRawInputDevices(&rid, 1, sizeof rid);
    }
    SetTimer(g.hwnd, 1, 500, nullptr);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        // Library data: <exe>/assets, or the project's assets/ when run from the build tree.
        std::wstring assets;
        for (const wchar_t* rel : {L"\\assets", L"\\..\\assets", L"\\..\\..\\assets"}) {
            std::wstring c = g.exeDir + rel;
            if (GetFileAttributesW((c + L"\\library\\nes.tsv").c_str()) != INVALID_FILE_ATTRIBUTES) { assets = c; break; }
        }
        if (assets.empty()) assets = g.exeDir + L"\\assets";
        g.library.init(g.hwnd, assets, g.iniPath);
        g.library.onLaunch = [](const std::wstring& p) { uiOpenRom(p); };
        g.library.onSortMenu = [](int x, int y) {
            POINT pt{x, y};
            ClientToScreen(g.hwnd, &pt);
            updateMenuChecks();
            TrackPopupMenu(g.sortMenu, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, g.hwnd, nullptr);
        };
    }
    resizeForScale();
    updateMenuChecks();
    ShowWindow(g.hwnd, show);
    timeBeginPeriod(1);
    audioOpen();

    if (!romArg.empty()) uiOpenRom(romArg);
    else setLibraryVisible(true);

    std::thread emu(emuThread), render(renderThread);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    g.running = false;
    g.frameCv.notify_all();
    emu.join();
    render.join();
    tapeStop();
    ClipCursor(nullptr);
    {
        std::lock_guard<std::mutex> lk(g.emuMutex);
        writeSave();
    }
    saveSettings();
    g.library.shutdown();
    audioClose();
    CoUninitialize();
    timeEndPeriod(1);
    return 0;
}
