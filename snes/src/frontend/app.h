// State shared by the window's threads, sound output, saves and the emulation thread (see main.cpp).
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#undef near
#undef far
#include "../core/snes.h"
#include "../video/crt.h"
#include "../video/signal.h"
#include "controls.h"
#include "gamepads.h"
#include "library.h"

namespace {
using snes::Cart; using snes::Snes; using Dev = Snes::Dev;

enum Filter { kSharp, kComposite, kRgb };
constexpr int kRate = 48000, kCoreRate = 32040;

// 32,040 Hz to 48,000 Hz with a windowed sinc, so nothing is added to the sound and only the last bit of treble is lost.
class Resampler {
public:
    Resampler() {
        constexpr double pi = 3.14159265358979;
        for (int p = 0; p <= kPhases; p++) {
            double sum = 0;
            for (int i = 0; i < kTaps; i++) {
                const double x = i - (kTaps / 2 - 1) - double(p) / kPhases, w = x / (kTaps / 2);
                const double win = std::fabs(w) >= 1 ? 0 : 0.42 + 0.5 * std::cos(pi * w) + 0.08 * std::cos(2 * pi * w);
                sum += k_[p][i] = float((x == 0 ? 1 : std::sin(pi * x) / (pi * x)) * win);
            }
            for (float& v : k_[p]) v = float(v / sum);
        }
        reset();
    }
    void reset() { in_.assign(kTaps * 2, 0); pos_ = 0; }
    void run(const std::vector<int16_t>& in, std::vector<int16_t>& out) {
        in_.insert(in_.end(), in.begin(), in.end()); out.clear();
        const size_t frames = in_.size() / 2;
        while (size_t(pos_) + kTaps <= frames) {
            const size_t a = size_t(pos_); const double f = (pos_ - double(a)) * kPhases; const int p = int(f); const float t = float(f - p);
            float l = 0, r = 0;
            for (int i = 0; i < kTaps; i++) { const float c = k_[p][i] + (k_[p + 1][i] - k_[p][i]) * t; l += c * in_[(a + size_t(i)) * 2]; r += c * in_[(a + size_t(i)) * 2 + 1]; }
            out.push_back(int16_t(std::clamp(std::lrint(l), -32768l, 32767l))); out.push_back(int16_t(std::clamp(std::lrint(r), -32768l, 32767l)));
            pos_ += double(kCoreRate) / kRate;
        }
        const size_t used = std::min(size_t(pos_), frames); in_.erase(in_.begin(), in_.begin() + long(used * 2)); pos_ -= double(used);
    }
private:
    static constexpr int kTaps = 24, kPhases = 256;
    float k_[kPhases + 1][kTaps]; std::vector<int16_t> in_; double pos_ = 0;
};

struct Picture { std::vector<uint16_t> px = std::vector<uint16_t>(512 * 480); int rows = 224, field = 0, phase = 0; bool interlace = false, pal = false; };

struct App {
    HWND hwnd = nullptr; HMENU menu = nullptr, sortMenu = nullptr;
    std::wstring exeDir, iniPath, saveDir;
    // ---- emu thread only
    std::unique_ptr<Snes> snes; std::vector<uint8_t> saved; int64_t lineZero = 0; uint64_t inputFrame = 0; Resampler resampler; std::array<uint8_t, 64> bootRom{};
    // ---- set on the emu thread while the UI thread waits; read by both
    std::atomic<bool> loaded{false}; std::wstring rom, slot, saveName; int kind = 0;
    // ---- hand-over of work to the emu thread
    std::mutex taskMutex; std::condition_variable taskCv, taskDone; std::vector<std::function<void()>> tasks; uint64_t tasksIn = 0, tasksOut = 0;
    // ---- input from the UI thread
    std::atomic<int> aimX{-1}, aimY{-1}, relX{0}, relY{0};
    std::atomic<bool> left{false}, right{false}, captured{false}, controlsOpen{false}, paused{false}, fast{false};
    pads::Manager pads; std::mutex controlsMutex; controls::Config controls;
    std::atomic<int> dev[2] = {0, 0}; bool devManual = false;
    // ---- settings
    std::atomic<int> filter{kComposite}; std::atomic<bool> tvShape{true}; int scale = 3, region = 0, stateSlot = 1;
    // ---- frame hand-over
    std::mutex frameMutex; std::condition_variable frameCv; bool frameReady = false; Picture pending;
    std::mutex displayMutex; std::vector<uint32_t> display; int displayW = 0, displayH = 0; bool displaySharp = true;
    std::atomic<int> clientW{768}, clientH{672}, picRows{224}; std::atomic<bool> running{true};
    lib::LibraryView library; std::atomic<bool> showLibrary{false};
    std::wstring note; DWORD noteUntil = 0;
    // ---- sound
    HWAVEOUT wave = nullptr; HANDLE waveEvent = nullptr;
    struct Buf { WAVEHDR hdr{}; std::vector<int16_t> data; bool queued = false; }; std::vector<Buf> bufs;
} g;

// ------------------------------------------------------------------ helpers
std::wstring dirOf(const std::wstring& p) { const size_t s = p.find_last_of(L"\\/"); return s == std::wstring::npos ? L"." : p.substr(0, s); }
std::wstring nameOf(const std::wstring& p) { const size_t s = p.find_last_of(L"\\/"); return s == std::wstring::npos ? p : p.substr(s + 1); }
std::wstring stemOf(const std::wstring& p) { const std::wstring n = nameOf(p); const size_t d = n.find_last_of(L'.'); return d == std::wstring::npos || !d ? n : n.substr(0, d); }
std::wstring lowered(std::wstring s) { for (auto& c : s) c = wchar_t(towlower(c)); return s; }
std::wstring extOf(const std::wstring& p) { const std::wstring n = nameOf(p); const size_t d = n.find_last_of(L'.'); return d == std::wstring::npos ? L"" : lowered(n.substr(d)); }
std::string utf8(const std::wstring& w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr); std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr); return s;
}
bool exists(const std::wstring& p) { const DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
std::vector<uint8_t> readFile(const std::wstring& p) { return Cart::file(utf8(p)); }
// through a temporary file, so a crash or a full disk never leaves half a save
bool writeFile(const std::wstring& p, const std::vector<uint8_t>& d) {
    CreateDirectoryW(g.saveDir.c_str(), nullptr); const std::wstring t = p + L".tmp"; FILE* f = _wfopen(t.c_str(), L"wb"); if (!f) return false;
    const bool ok = fwrite(d.data(), 1, d.size(), f) == d.size(); if (fclose(f) || !ok) { DeleteFileW(t.c_str()); return false; }
    return MoveFileExW(t.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING);
}
void loadSettings() {
    auto get = [](const wchar_t* k, int d, int lo, int hi) { return std::clamp<int>(int(GetPrivateProfileIntW(L"snes", k, d, g.iniPath.c_str())), lo, hi); };
    g.filter = get(L"filter", kComposite, 0, 2); g.tvShape = get(L"tv_shape", 1, 0, 1); g.scale = get(L"scale", 3, 1, 4); g.region = get(L"region", 0, 0, 2); g.stateSlot = get(L"state_slot", 1, 0, 9);
    g.controls.load(g.iniPath);
}
void saveSettings() {
    auto put = [](const wchar_t* k, int v) { WritePrivateProfileStringW(L"snes", k, std::to_wstring(v).c_str(), g.iniPath.c_str()); };
    put(L"filter", g.filter); put(L"tv_shape", g.tvShape); put(L"scale", g.scale); put(L"region", g.region); put(L"state_slot", g.stateSlot);
}

// Runs f on the emu thread and waits for it.
void onEmu(std::function<void()> f) {
    std::unique_lock<std::mutex> lk(g.taskMutex); g.tasks.push_back(std::move(f)); const uint64_t me = ++g.tasksIn; g.taskCv.notify_all(); g.taskDone.wait(lk, [&] { return g.tasksOut >= me; });
}
void runTasks() {
    std::vector<std::function<void()>> t; { std::lock_guard<std::mutex> lk(g.taskMutex); t.swap(g.tasks); }
    for (auto& f : t) { f(); { std::lock_guard<std::mutex> lk(g.taskMutex); g.tasksOut++; } g.taskDone.notify_all(); }
}

// ------------------------------------------------------------------ sound
void audioOpen() {
    WAVEFORMATEX wf{}; wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = 2; wf.nSamplesPerSec = kRate; wf.wBitsPerSample = 16; wf.nBlockAlign = 4; wf.nAvgBytesPerSec = kRate * 4;
    g.waveEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr); g.bufs.resize(16);
    if (waveOutOpen(&g.wave, WAVE_MAPPER, &wf, DWORD_PTR(g.waveEvent), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) g.wave = nullptr;
}
void audioClose() {
    if (!g.wave) return; waveOutReset(g.wave); for (auto& b : g.bufs) if (b.queued) waveOutUnprepareHeader(g.wave, &b.hdr, sizeof b.hdr); waveOutClose(g.wave); g.wave = nullptr;
}
size_t audioQueued() {
    size_t n = 0;
    for (auto& b : g.bufs) if (b.queued) { if (b.hdr.dwFlags & WHDR_DONE) { waveOutUnprepareHeader(g.wave, &b.hdr, sizeof b.hdr); b.queued = false; } else n += b.data.size() / 2; }
    return n;
}
void audioSubmit(const std::vector<int16_t>& s) {
    if (!g.wave || s.empty()) return; audioQueued();
    for (auto& b : g.bufs) if (!b.queued) {
        b.data = s; b.hdr = WAVEHDR{}; b.hdr.lpData = reinterpret_cast<LPSTR>(b.data.data()); b.hdr.dwBufferLength = DWORD(b.data.size() * 2);
        if (waveOutPrepareHeader(g.wave, &b.hdr, sizeof b.hdr) == MMSYSERR_NOERROR && waveOutWrite(g.wave, &b.hdr, sizeof b.hdr) == MMSYSERR_NOERROR) b.queued = true;
        return;
    }
}

// ------------------------------------------------------------------ saves (emu thread)
std::wstring savePath(const std::wstring& ext) { return g.saveDir + L"\\" + g.saveName + ext; }
std::wstring packCopy(const std::wstring& pack) { return g.saveDir + L"\\" + stemOf(pack) + L".pack.bs"; }
bool hasClock(const Snes& s) {
    return s.cart.kind == Cart::SRTC || (s.cart.kind == Cart::SPC7110 && s.cart.chip == 0xf9) || (s.cart.kind >= Cart::SGB && s.chip && static_cast<snes::Sgb&>(*s.chip).gb.cart.timer);
}
std::vector<uint8_t> batteryNow() { std::vector<uint8_t> v; for (auto& p : g.snes->battery()) { auto* b = static_cast<uint8_t*>(p.p); v.insert(v.end(), b, b + p.n); } return v; }
void flushSaves(bool closing) {
    if (!g.snes) return; auto v = batteryNow(); const bool clock = hasClock(*g.snes);
    if (!v.empty() && (v != g.saved || (closing && clock))) {
        auto f = v; if (clock) { const int64_t t = int64_t(std::time(nullptr)); const auto* b = reinterpret_cast<const uint8_t*>(&t); f.insert(f.end(), b, b + 8); }
        if (writeFile(savePath(L".sav"), f)) g.saved = std::move(v);
    }
    if (g.snes->cart.kind == Cart::BSX && g.snes->chip && !g.slot.empty()) { auto& b = static_cast<snes::Bsx&>(*g.snes->chip); if (b.packDirty && writeFile(packCopy(g.slot), b.pack)) b.packDirty = false; }
}
void loadBattery() {
    auto v = readFile(savePath(L".sav")); const bool own = !v.empty(); const std::wstring& game = g.snes->cart.kind >= Cart::SGB && !g.slot.empty() ? g.slot : g.rom;
    if (!own) for (const wchar_t* e : {L".srm", L".sav"}) if (v.empty()) v = readFile(dirOf(game) + L"\\" + stemOf(game) + e);      // another emulator's save next to the game: only read
    size_t at = 0; for (auto& p : g.snes->battery()) { const size_t n = std::min(p.n, v.size() - at); if (n) memcpy(p.p, v.data() + at, n); at += n; }
    if (own && hasClock(*g.snes) && v.size() == at + 8) { int64_t t; memcpy(&t, &v[at], 8); const int64_t s = int64_t(std::time(nullptr)) - t; if (s > 0) g.snes->chip->passTime(std::min<int64_t>(s, 10ll * 366 * 86400)); }
    g.saved = batteryNow();
}
void restartClock() { g.lineZero = g.snes->now - g.snes->hc; g.snes->apu.audio.clear(); }

// ------------------------------------------------------------------ emu thread
void applyInput(Snes& s) {
    g.pads.poll(); const bool focus = GetForegroundWindow() == g.hwnd; std::bitset<256> keys;
    if (focus) for (int k = 1; k < 256; k++) if (GetAsyncKeyState(k) & 0x8000) keys[size_t(k)] = true;
    if (keys[VK_CONTROL] || keys[VK_MENU]) keys.reset();      // menu shortcuts are not for the game
    controls::Output o; { std::lock_guard<std::mutex> lk(g.controlsMutex); o = controls::evaluate(g.controls, g.pads, keys, g.inputFrame++); } if (g.controlsOpen) o = controls::Output();
    for (int i = 0; i < 5; i++) {     // a real pad cannot press opposite directions
        uint16_t p = o.pad[i]; if ((p & 0xc00) == 0xc00) p &= uint16_t(~0xc00); if ((p & 0x300) == 0x300) p &= uint16_t(~0x300); s.pad[i] = p;
    }
    using B = controls::HostBtn; auto b = [&](B x) { return bool(o.btn[size_t(x)]); }; g.fast = b(B::FastForward);
    for (int i = 0; i < 2; i++) s.plug(i, Dev(g.dev[i].load()));
    const bool l = g.left && focus, r = g.right && focus; const int dx = g.relX.exchange(0), dy = g.relY.exchange(0);
    const int m = Dev(g.dev[0].load()) == Dev::Mouse ? 0 : Dev(g.dev[1].load()) == Dev::Mouse ? 1 : -1;
    if (m >= 0) { s.mouse[m].dx += dx; s.mouse[m].dy += dy; s.mouse[m].buttons = uint8_t((l && g.captured) | (r && g.captured) << 1); }
    const bool scope = Dev(g.dev[1].load()) == Dev::SuperScope; for (auto& q : s.gun) { q.x = g.aimX; q.y = g.aimY; }
    s.gun[0].buttons = scope ? uint8_t((l || b(B::GunTrigger)) | (r || b(B::GunCursor)) << 1 | b(B::GunTurbo) << 2 | b(B::GunPause) << 3) : uint8_t(l | (r || b(B::GunStart)) << 1);
    s.gun[1].buttons = uint8_t(b(B::Gun2Trigger) | b(B::Gun2Start) << 1);
}
void emuThread() {
    LARGE_INTEGER fq, t0; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&t0); double next = 0; int flush = 0, skip = 0; std::vector<int16_t> out;
    while (g.running) {
        runTasks();
        if (!g.loaded || g.showLibrary || g.paused) { std::unique_lock<std::mutex> lk(g.taskMutex); g.taskCv.wait_for(lk, std::chrono::milliseconds(10), [] { return !g.tasks.empty(); }); continue; }
        Snes& s = *g.snes; applyInput(s); const bool pal = s.pal, fast = g.fast; s.runFrame();
        const int phase = int(g.lineZero % 6); g.lineZero = s.now - s.hc; const int rows = s.ppu.vdisp() - 1; g.picRows = rows;
        if (!fast || ++skip >= 4) {
            skip = 0;
            {
                std::lock_guard<std::mutex> lk(g.frameMutex); g.pending.px = s.ppu.frame; g.pending.rows = rows; g.pending.interlace = s.ppu.interlace(); g.pending.field = s.field ^ 1;
                g.pending.phase = phase; g.pending.pal = pal; g.frameReady = true;
            }
            g.frameCv.notify_one();
        }
        if (++flush >= 300) { flush = 0; flushSaves(false); }
        g.resampler.run(s.apu.audio, out); s.apu.audio.clear();
        const size_t target = size_t(kRate * 3 / (pal ? 50 : 60));                  // about three frames
        if (g.wave) { if (!fast || audioQueued() < target) audioSubmit(out); if (!fast) while (g.running && audioQueued() > target) WaitForSingleObject(g.waveEvent, 4); }
        else if (!fast) {
            next += pal ? 1364.0 * 312 / 21281370 : 1364.0 * 262 / 21477273;
            for (;;) {
                LARGE_INTEGER t; QueryPerformanceCounter(&t); const double now = double(t.QuadPart - t0.QuadPart) / double(fq.QuadPart);
                if (now >= next) { if (now - next > 0.2) next = now; break; } const double ms = (next - now) * 1000; Sleep(ms > 2 ? DWORD(ms - 1) : 0);
            }
        }
    }
    runTasks(); flushSaves(true); g.snes.reset();
}
} // namespace
