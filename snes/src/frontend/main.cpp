// snes.exe: the window around the SNES core.
//
// Threads:
//   * UI thread     - window, menus, mouse, drag & drop, painting.
//   * emu thread    - owns the console (its sound processor runs in a fiber of this thread), paced by the sound queue.
//                     Everything that touches the console from outside is handed over with onEmu().
//   * render thread - picture filters at the window size; a slow filter drops shown frames, never emulated ones.
//
// Next to the exe: snes.ini, saves/ (battery RAM and save states; nothing is ever written to the ROM folders),
// data/spc700.rom, and optionally bios/ (chip programs, Super Game Boy and BS-X cartridges).
// Command line: snes.exe [game] [game or memory pack for the slot]
#include "app.h"

namespace {
enum MenuId {
    ID_OPEN = 100, ID_RESET, ID_POWER, ID_EXIT, ID_SLOT, ID_SLOT_EMPTY, ID_PAUSE,
    ID_REGION = 110,                                    // +0 auto, 1 NTSC, 2 PAL
    ID_SAVE = 200, ID_LOAD = 220, ID_SLOTNO = 240,      // +0..9
    ID_PORT_AUTO = 300, ID_CAPTURE, ID_CONTROLS, ID_PORT1 = 310, ID_PORT2 = 320,   // + Dev
    ID_SCALE = 400, ID_FILTER = 410, ID_TV = 420,
    ID_LIBRARY = 600, ID_IMPORT, ID_RESCAN, ID_CLEAR, ID_SORT = 700,
};
const wchar_t* const kDevName[] = {L"Controller", L"Nothing", L"Mouse", L"Five-player adapter", L"Super Scope", L"Justifier"};

void updateMenu(); void updateTitle(); void setLibrary(bool on);
void say(const std::wstring& s) { g.note = s; g.noteUntil = GetTickCount() + 2500; updateTitle(); }
bool hasMouse() { return g.dev[0] == int(Dev::Mouse) || g.dev[1] == int(Dev::Mouse); }

// ------------------------------------------------------------------ opening games
Dev autoDev(int port, const std::wstring& game) {
    const std::wstring n = lowered(nameOf(game)); auto has = [&](std::initializer_list<const wchar_t*> l) { for (auto* s : l) if (n.find(s) != std::wstring::npos) return true; return false; };
    if (port == 0) return has({L"mario paint", L"mario & wario", L"mario to wario"}) ? Dev::Mouse : Dev::Pad;
    if (has({L"super scope", L"battle clash", L"space bazooka", L"metal combat", L"yoshi's safari", L"yoshi no road hunting", L"t2 - the arcade", L"x-zone", L"x zone", L"tin star", L"operation thunderbolt", L"bazooka blitzkrieg"})) return Dev::SuperScope;
    return has({L"lethal enforcers"}) ? Dev::Justifier : Dev::Pad;
}
std::wstring gameKey() { return nameOf(g.slot.empty() ? g.rom : g.slot); }
void chooseDevs() {
    g.devManual = false;
    for (int i = 0; i < 2; i++) {
        const int v = int(GetPrivateProfileIntW(L"ports", (gameKey() + (i ? L".2" : L".1")).c_str(), -1, g.iniPath.c_str()));
        if (v >= 0 && v <= 5) { g.dev[i] = v; g.devManual = true; } else g.dev[i] = int(autoDev(i, gameKey()));
    }
}
std::vector<std::wstring> biosFolders(const std::wstring& game) {
    std::vector<std::wstring> v = {g.exeDir + L"\\bios", g.exeDir + L"\\data", dirOf(game)}; for (auto& f : g.library.folders()) v.push_back(f); v.push_back(dirOf(dirOf(game)) + L"\\snes"); return v;
}
// The cartridge a Game Boy game or a memory pack goes into: the chosen one, or any found in the usual places.
std::wstring findBase(bool gb, const std::wstring& game) {
    wchar_t b[1024]; GetPrivateProfileStringW(L"snes", gb ? L"super_game_boy" : L"bsx", L"", b, 1024, g.iniPath.c_str()); if (b[0] && exists(b)) return b;
    const std::vector<const wchar_t*> pat = gb ? std::vector<const wchar_t*>{L"Super Game Boy 2*.s?c", L"Super Game Boy (World)*.s?c", L"Super Game Boy*.s?c"} : std::vector<const wchar_t*>{L"BS-X*.s?c", L"BS-X*.bin"};
    for (auto* p : pat) for (auto& d : biosFolders(game)) { WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((d + L"\\" + p).c_str(), &fd); if (h != INVALID_HANDLE_VALUE) { FindClose(h); return d + L"\\" + fd.cFileName; } }
    return L"";
}
std::wstring pickFile(const wchar_t* title, const wchar_t* filter) {
    static wchar_t f[2048]; f[0] = 0; OPENFILENAMEW o{}; o.lStructSize = sizeof o; o.hwndOwner = g.hwnd; o.lpstrFilter = filter; o.lpstrFile = f; o.nMaxFile = 2048; o.lpstrTitle = title;
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR; return GetOpenFileNameW(&o) ? f : L"";
}
void openGame(std::wstring rom, std::wstring slot = {}) {      // by value: the callers pass g.rom itself
    const std::wstring e = extOf(rom); const bool gb = e == L".gb" || e == L".gbc", bs = e == L".bs";
    if (gb || bs) {
        slot = rom; rom = findBase(gb, slot);
        if (rom.empty()) {
            rom = pickFile(gb ? L"Choose a Super Game Boy cartridge to play Game Boy games" : L"Choose the BS-X cartridge to play Satellaview packs", L"SNES cartridges\0*.sfc;*.smc;*.bin\0All files\0*.*\0"); if (rom.empty()) return;
            WritePrivateProfileStringW(L"snes", gb ? L"super_game_boy" : L"bsx", rom.c_str(), g.iniPath.c_str());
        }
    }
    bool ok = false, missing = false; int kind = 0;
    onEmu([&] {
        flushSaves(true);                      // first, so a game opened again finds its save
        auto n = std::make_unique<Snes>(); memcpy(n->apu.bootRom, g.bootRom.data(), 64); n->region = g.region;
        Cart::folders.clear(); for (auto& f : biosFolders(rom)) Cart::folders.push_back(utf8(f));
        std::wstring use = slot; if (extOf(slot) == L".bs" && exists(packCopy(slot))) use = packCopy(slot);
        ok = n->load(utf8(rom), utf8(use)); missing = ok && n->missing; kind = n->cart.kind; if (!ok || missing) return;
        g.snes = std::move(n); g.rom = rom; g.slot = slot; g.kind = kind; g.saveName = stemOf(kind >= Cart::SGB && !slot.empty() ? slot : rom);
        if (kind == Cart::BSX) { SYSTEMTIME t; GetLocalTime(&t); static_cast<snes::Bsx&>(*g.snes->chip).start = t.wHour * 3600 + t.wMinute * 60 + t.wSecond; }
        g.snes->power(); loadBattery(); chooseDevs(); g.resampler.reset(); restartClock(); g.loaded = true; g.paused = false;
    });
    if (!ok) { MessageBoxW(g.hwnd, (L"This file could not be opened as an SNES game:\n" + rom).c_str(), L"SNES", MB_ICONWARNING); return; }
    if (missing) {
        const char* f = Cart::firmwareName(Cart::Kind(kind)); const std::string s = f ? f : "?"; const std::wstring w(s.begin(), s.end());
        MessageBoxW(g.hwnd, (L"The chip in this cartridge needs its own program. Put this file next to the game or into the bios folder next to snes.exe:\n\n" + w + L" (Enhancement Chip).bin").c_str(), L"SNES", MB_ICONINFORMATION); return;
    }
    setLibrary(false); updateMenu();
}

// ------------------------------------------------------------------ save states
void stateCommand(bool save, int n) {
    if (!g.loaded) return; bool ok = false, there = true; const std::wstring num = std::to_wstring(n);
    onEmu([&] {
        const std::wstring path = savePath(L".state" + num); if (save) { ok = writeFile(path, g.snes->saveState()); return; }
        const auto d = readFile(path); there = !d.empty(); if (there) ok = g.snes->loadState(d); if (ok) restartClock();
    });
    say(ok ? L"State " + num + (save ? L" saved" : L" loaded") : save ? L"The state could not be written" : !there ? L"State " + num + L" is empty" : L"State " + num + L" belongs to another game or another version of this emulator");
}

// ------------------------------------------------------------------ render thread
void renderThread() {
    video::CrtDisplay crt; video::DecodedFrame dec; Picture p; std::vector<uint32_t> out;
    static const auto lut = [] { std::vector<uint32_t> t(32768); auto x = [](uint32_t v) { return v << 3 | v >> 2; }; for (uint32_t c = 0; c < 32768; c++) t[c] = x(c & 31) << 16 | x(c >> 5 & 31) << 8 | x(c >> 10); return t; }();
    while (g.running) {
        { std::unique_lock<std::mutex> lk(g.frameMutex); g.frameCv.wait(lk, [] { return g.frameReady || !g.running; }); if (!g.running) break; std::swap(p, g.pending); g.frameReady = false; }
        const int f = g.filter; int w = std::max(1, g.clientW.load()), h = std::max(1, g.clientH.load());
        if (f == kSharp) { w = 512; h = p.rows * 2; out.resize(size_t(w) * h); for (int i = 0; i < w * h; i++) out[size_t(i)] = lut[p.px[size_t(i)] & 0x7fff]; }
        else {
            out.resize(size_t(w) * h); const int field = p.interlace ? p.field : 0;
            if (f == kRgb) video::decodeRgb(p.px.data(), p.rows, field, dec); else video::decodeComposite(p.px.data(), p.rows, field, p.phase, p.pal, dec);
            crt.render(dec, f == kRgb ? video::presetRgb() : video::presetComposite(), out.data(), w, h);
        }
        { std::lock_guard<std::mutex> lk(g.displayMutex); g.display.swap(out); g.displayW = w; g.displayH = h; g.displaySharp = f == kSharp; }
        InvalidateRect(g.hwnd, nullptr, FALSE);
    }
}

// ------------------------------------------------------------------ window
double aspect() { return (g.tvShape ? 256.0 * 8 / 7 : 256.0) / g.picRows; }
RECT sharpRect(int cw, int ch) {
    int w = cw, h = int(cw / aspect() + 0.5); if (h > ch) { h = ch; w = int(ch * aspect() + 0.5); } RECT r{(cw - w) / 2, (ch - h) / 2, 0, 0}; r.right = r.left + w; r.bottom = r.top + h; return r;
}
void aim(int px, int py) {
    const int cw = g.clientW, ch = g.clientH, rows = g.picRows; double x, y;
    if (g.filter == kSharp) { const RECT r = sharpRect(cw, ch); x = double(px - r.left) * 256 / std::max(1l, r.right - r.left); y = double(py - r.top) * rows / std::max(1l, r.bottom - r.top); }
    else {      // the inverse of CrtDisplay's picture: a 4:3 tube with a slight bulge and overscan
        const video::CrtSettings s = g.filter == kRgb ? video::presetRgb() : video::presetComposite(); int tw = cw, th = ch; if (tw * 3 > th * 4) tw = th * 4 / 3; else th = tw * 3 / 4;
        const double nx = (px + 0.5 - (cw - tw) / 2) / tw * 2 - 1, ny = (py + 0.5 - (ch - th) / 2) / th * 2 - 1, r2 = nx * nx * 0.75 + ny * ny * 0.5;
        x = 128 + nx * (1 + s.curvature * r2 * 1.33) * s.visibleDots * 0.5; y = 120 + ny * (1 + s.curvature * r2) * s.visibleLines * 0.5 - (rows > 224 ? 0 : 8);
    }
    const bool in = x >= 0 && x < 256 && y >= 0 && y < rows; g.aimX = in ? int(x) : -1; g.aimY = in ? int(y) : -1;
}
void resizeForScale() {
    const int h = (g.filter == kSharp ? 224 : 240) * g.scale, w = g.filter == kSharp ? int(256 * g.scale * (g.tvShape ? 8.0 / 7 : 1.0) + 0.5) : 320 * g.scale;
    RECT r{0, 0, w, h}; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, TRUE); SetWindowPos(g.hwnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}
void updateMenu() {
    auto chk = [](int id, bool on) { CheckMenuItem(g.menu, UINT(id), MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED)); };
    auto en = [](int id, bool on) { EnableMenuItem(g.menu, UINT(id), MF_BYCOMMAND | (on ? MF_ENABLED : MF_GRAYED)); };
    for (int i = 0; i < 4; i++) chk(ID_SCALE + i, g.scale == i + 1);
    for (int i = 0; i < 3; i++) { chk(ID_FILTER + i, g.filter == i); chk(ID_REGION + i, g.region == i); }
    chk(ID_TV, g.tvShape); en(ID_TV, g.filter == kSharp); chk(ID_PAUSE, g.paused); chk(ID_LIBRARY, g.showLibrary); chk(ID_PORT_AUTO, !g.devManual); chk(ID_CAPTURE, g.captured); en(ID_CAPTURE, hasMouse());
    for (int d = 0; d < 6; d++) { if (d <= int(Dev::Mouse)) chk(ID_PORT1 + d, g.dev[0] == d); chk(ID_PORT2 + d, g.dev[1] == d); }
    for (int i = 0; i < 10; i++) chk(ID_SLOTNO + i, g.stateSlot == i);
    for (int id : {int(ID_RESET), int(ID_POWER), int(ID_PAUSE), int(ID_SAVE), int(ID_LOAD)}) en(id, g.loaded);
    const bool sl = g.loaded && (g.kind == Cart::BSX || g.kind >= Cart::SGB); en(ID_SLOT, sl); en(ID_SLOT_EMPTY, sl && !g.slot.empty());
    for (int i = 0; i < int(lib::Sort::Count); i++) chk(ID_SORT + i, int(g.library.sort()) == i);
}
void updateTitle() {
    std::wstring t = L"SNES"; if (g.showLibrary) t += L" — Library";
    else if (g.loaded) { t += L" — " + stemOf(g.slot.empty() ? g.rom : g.slot); if (g.paused) t += L"  [paused]"; if (g.captured) t += L"  [mouse captured: F12 releases it]"; }
    if (!g.note.empty()) t += L"  [" + g.note + L"]"; SetWindowTextW(g.hwnd, t.c_str());
}
void capture(bool on) {
    if (on == g.captured) return; g.captured = on;
    if (on) { RECT r; GetClientRect(g.hwnd, &r); MapWindowPoints(g.hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2); ClipCursor(&r); while (ShowCursor(FALSE) >= 0) {} }
    else { ClipCursor(nullptr); while (ShowCursor(TRUE) < 0) {} }
    g.relX = 0; g.relY = 0; updateMenu(); updateTitle();
}
void setLibrary(bool on) {
    g.showLibrary = on; if (on) { capture(false); if (g.loaded) onEmu([] { flushSaves(false); }); } updateTitle(); updateMenu(); InvalidateRect(g.hwnd, nullptr, FALSE);
}
HMENU buildMenu() {
    auto add = [](HMENU m, int id, const std::wstring& s) { AppendMenuW(m, MF_STRING, UINT_PTR(id), s.c_str()); }; auto sep = [](HMENU m) { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); };
    auto sub = [](HMENU m, HMENU c, const wchar_t* s) { AppendMenuW(m, MF_POPUP, UINT_PTR(c), s); }; HMENU bar = CreateMenu();
    HMENU f = CreatePopupMenu(); add(f, ID_OPEN, L"&Open game...\tCtrl+O"); add(f, ID_IMPORT, L"&Import ROM folder..."); sep(f); add(f, ID_RESET, L"&Reset button\tCtrl+R"); add(f, ID_POWER, L"&Power off and on\tCtrl+P"); add(f, ID_PAUSE, L"Pa&use\tPause");
    HMENU c = CreatePopupMenu(); add(c, ID_REGION, L"&Automatic (by game)"); add(c, ID_REGION + 1, L"&60 Hz (USA, Japan)"); add(c, ID_REGION + 2, L"&50 Hz (Europe)"); sub(f, c, L"&Console"); sep(f);
    add(f, ID_SLOT, L"Insert &Game Boy game or memory pack..."); add(f, ID_SLOT_EMPTY, L"Re&move it"); sep(f); add(f, ID_EXIT, L"E&xit"); sub(bar, f, L"&File");
    HMENU s = CreatePopupMenu(), n = CreatePopupMenu(); add(s, ID_SAVE, L"&Save state\tF5"); add(s, ID_LOAD, L"&Load state\tF8"); sep(s);
    for (int i = 0; i < 10; i++) add(n, ID_SLOTNO + i, L"Slot &" + std::to_wstring(i) + L"\tCtrl+" + std::to_wstring(i)); sub(s, n, L"S&lot"); sub(bar, s, L"&State");
    HMENU in = CreatePopupMenu(), p1 = CreatePopupMenu(), p2 = CreatePopupMenu(); add(in, ID_PORT_AUTO, L"&Automatic for this game");
    for (int d = 0; d < 6; d++) { if (d <= int(Dev::Mouse)) add(p1, ID_PORT1 + d, kDevName[d]); add(p2, ID_PORT2 + d, kDevName[d]); }
    sub(in, p1, L"Port &1"); sub(in, p2, L"Port &2"); add(in, ID_CAPTURE, L"&Capture mouse\tF12"); sep(in); add(in, ID_CONTROLS, L"Configure c&ontrols...\tCtrl+K"); sub(bar, in, L"&Input");
    HMENU v = CreatePopupMenu(); for (int i = 0; i < 4; i++) add(v, ID_SCALE + i, L"Scale &" + std::to_wstring(i + 1) + L"x"); sep(v);
    add(v, ID_FILTER, L"&Sharp pixels"); add(v, ID_FILTER + 1, L"Television, &composite cable"); add(v, ID_FILTER + 2, L"Television, &RGB cable"); sep(v); add(v, ID_TV, L"Sharp pixels: as &wide as on a television"); sub(bar, v, L"&View");
    HMENU l = CreatePopupMenu(); g.sortMenu = CreatePopupMenu(); add(l, ID_LIBRARY, L"Show &library\tEsc"); sep(l); for (int i = 0; i < int(lib::Sort::Count); i++) add(g.sortMenu, ID_SORT + i, lib::sortName(lib::Sort(i)));
    sub(l, g.sortMenu, L"&Sort by\tTab"); sep(l); add(l, ID_IMPORT, L"&Import ROM folder..."); add(l, ID_RESCAN, L"&Rescan folders"); add(l, ID_CLEAR, L"&Forget imported folders"); sub(bar, l, L"&Library");
    return bar;
}
std::wstring pickFolder() {
    std::wstring out; IFileOpenDialog* d = nullptr; if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
    DWORD o = 0; d->GetOptions(&o); d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST); d->SetTitle(L"Import a folder of SNES or Game Boy games");
    if (SUCCEEDED(d->Show(g.hwnd))) { IShellItem* i = nullptr; if (SUCCEEDED(d->GetResult(&i))) { PWSTR p = nullptr; if (SUCCEEDED(i->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = p; CoTaskMemFree(p); } i->Release(); } }
    d->Release(); return out;
}
void setPort(int port, int d) {
    g.dev[port] = d; g.devManual = true;
    if (g.loaded) for (int i = 0; i < 2; i++) WritePrivateProfileStringW(L"ports", (gameKey() + (i ? L".2" : L".1")).c_str(), std::to_wstring(g.dev[i]).c_str(), g.iniPath.c_str());
    if (!hasMouse()) capture(false); updateMenu();
}
void onCommand(int id) {
    if (id >= ID_SORT && id < ID_SORT + int(lib::Sort::Count)) { g.library.setSort(lib::Sort(id - ID_SORT)); updateMenu(); return; }
    if (id >= ID_PORT1 && id < ID_PORT1 + 6) { setPort(0, id - ID_PORT1); return; } if (id >= ID_PORT2 && id < ID_PORT2 + 6) { setPort(1, id - ID_PORT2); return; }
    if (id >= ID_SLOTNO && id < ID_SLOTNO + 10) { g.stateSlot = id - ID_SLOTNO; saveSettings(); updateMenu(); say(L"State slot " + std::to_wstring(g.stateSlot)); return; }
    if (id >= ID_SCALE && id < ID_SCALE + 4) { g.scale = id - ID_SCALE + 1; resizeForScale(); updateMenu(); saveSettings(); return; }
    if (id >= ID_FILTER && id < ID_FILTER + 3) { const bool was = g.filter == kSharp; g.filter = id - ID_FILTER; if (was != (g.filter == kSharp)) resizeForScale(); updateMenu(); saveSettings(); return; }
    if (id >= ID_REGION && id < ID_REGION + 3) { g.region = id - ID_REGION; saveSettings(); if (g.loaded) openGame(g.rom, g.slot); updateMenu(); return; }
    switch (id) {
    case ID_OPEN: { const auto f = pickFile(L"Open a game", L"SNES, Game Boy and Satellaview games\0*.sfc;*.smc;*.swc;*.fig;*.gb;*.gbc;*.bs\0All files\0*.*\0"); if (!f.empty()) openGame(f); break; }
    case ID_RESET: if (g.loaded) onEmu([] { g.snes->reset(); restartClock(); }); break;
    case ID_POWER: if (g.loaded) openGame(g.rom, g.slot); break;                      // as on the console: only what has a battery survives
    case ID_PAUSE: if (g.loaded) { g.paused = !g.paused; updateMenu(); updateTitle(); } break;
    case ID_EXIT: DestroyWindow(g.hwnd); break;
    case ID_SLOT: {
        const bool bs = g.kind == Cart::BSX;
        const auto f = pickFile(bs ? L"Insert a memory pack" : L"Insert a Game Boy game", bs ? L"Memory packs\0*.bs;*.bin\0All files\0*.*\0" : L"Game Boy games\0*.gb;*.gbc\0All files\0*.*\0"); if (!f.empty()) openGame(g.rom, f); break;
    }
    case ID_SLOT_EMPTY: openGame(g.rom); break;
    case ID_SAVE: stateCommand(true, g.stateSlot); break;
    case ID_LOAD: stateCommand(false, g.stateSlot); break;
    case ID_PORT_AUTO: if (g.loaded) { for (const wchar_t* e : {L".1", L".2"}) WritePrivateProfileStringW(L"ports", (gameKey() + e).c_str(), nullptr, g.iniPath.c_str()); chooseDevs(); capture(false); updateMenu(); } break;
    case ID_CAPTURE: capture(!g.captured); break;
    case ID_CONTROLS: {
        controls::Config c; { std::lock_guard<std::mutex> lk(g.controlsMutex); c = g.controls; } g.controlsOpen = true;
        if (controls::showDialog(g.hwnd, c, g.pads)) { { std::lock_guard<std::mutex> lk(g.controlsMutex); g.controls = c; } c.save(g.iniPath); } g.controlsOpen = false; break;
    }
    case ID_TV: g.tvShape = !g.tvShape; resizeForScale(); updateMenu(); saveSettings(); break;
    case ID_LIBRARY: setLibrary(!g.showLibrary || !g.loaded); break;
    case ID_IMPORT: { const auto d = pickFolder(); if (!d.empty()) { g.library.addFolder(d); setLibrary(true); } break; }
    case ID_RESCAN: g.library.rescan(); setLibrary(true); break;
    case ID_CLEAR: if (MessageBoxW(g.hwnd, L"Remove all imported folders from the library?\n(Your ROM files are not touched.)", L"Library", MB_OKCANCEL | MB_ICONQUESTION) == IDOK) g.library.clearFolders(); break;
    }
}
void paint(HDC dc) {
    RECT cr; GetClientRect(g.hwnd, &cr); const int cw = cr.right, ch = cr.bottom; if (g.showLibrary) { g.library.paint(dc, cw, ch); return; }
    std::lock_guard<std::mutex> lk(g.displayMutex); HBRUSH bk = HBRUSH(GetStockObject(BLACK_BRUSH)); if (g.display.empty()) { FillRect(dc, &cr, bk); return; }
    BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = g.displayW; bi.bmiHeader.biHeight = -g.displayH; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    const RECT r = g.displaySharp ? sharpRect(cw, ch) : cr;
    const RECT bars[4] = {{0, 0, cw, r.top}, {0, r.bottom, cw, ch}, {0, r.top, r.left, r.bottom}, {r.right, r.top, cw, r.bottom}}; for (const RECT& b : bars) FillRect(dc, &b, bk);
    SetStretchBltMode(dc, COLORONCOLOR); StretchDIBits(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, 0, 0, g.displayW, g.displayH, g.display.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
}
LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    const int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp); const bool lib = g.showLibrary;
    switch (msg) {
    case WM_COMMAND: onCommand(LOWORD(wp)); return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) { g.clientW = std::max(1, int(LOWORD(lp))); g.clientH = std::max(1, int(HIWORD(lp))); g.library.onSize(g.clientW, g.clientH); InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); paint(dc); EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_DEVICECHANGE: g.pads.deviceChange(); break;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) { SetCursor(g.captured ? nullptr : LoadCursor(nullptr, !lib && g.dev[1] >= int(Dev::SuperScope) ? IDC_CROSS : IDC_ARROW)); return TRUE; } break;
    case WM_MOUSEMOVE: { TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0}; TrackMouseEvent(&t); if (lib) g.library.onMouseMove(mx, my); else aim(mx, my); return 0; }
    case WM_MOUSELEAVE: g.aimX = -1; g.aimY = -1; g.library.onMouseLeave(); return 0;
    case WM_MOUSEWHEEL: if (lib) g.library.onWheel(GET_WHEEL_DELTA_WPARAM(wp)); return 0;
    case WM_INPUT: {
        RAWINPUT ri; UINT sz = sizeof ri;
        if (g.captured && GetRawInputData(HRAWINPUT(lp), RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) != UINT(-1) && ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) { g.relX += ri.data.mouse.lLastX; g.relY += ri.data.mouse.lLastY; }
        break;
    }
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE) { capture(false); g.left = false; g.right = false; } break;
    case WM_LBUTTONDBLCLK: if (lib) { g.library.onDoubleClick(mx, my); return 0; } [[fallthrough]];
    case WM_LBUTTONDOWN:
        if (lib) { g.library.onMouseDown(mx, my); return 0; } if (!g.captured && g.loaded && hasMouse()) { capture(true); return 0; }
        SetCapture(h); if (!g.captured) aim(mx, my); g.left = true; return 0;
    case WM_LBUTTONUP: if (lib) { g.library.onMouseUp(mx, my); return 0; } ReleaseCapture(); g.left = false; return 0;
    case WM_RBUTTONDOWN: if (!lib) g.right = true; return 0;
    case WM_RBUTTONUP: g.right = false; return 0;
    case WM_CHAR: if (lib) g.library.onChar(wchar_t(wp)); return 0;
    case WM_TIMER: if (!g.note.empty() && int(GetTickCount() - g.noteUntil) > 0) { g.note.clear(); updateTitle(); } return 0;
    case WM_KEYDOWN: {
        const bool ctrl = GetKeyState(VK_CONTROL) & 0x8000, again = lp & 0x40000000;
        if (ctrl) {
            const int id = wp >= '0' && wp <= '9' ? ID_SLOTNO + int(wp - '0') : wp == 'O' ? ID_OPEN : wp == 'R' ? ID_RESET : wp == 'P' ? ID_POWER : wp == 'K' ? ID_CONTROLS : wp == 'L' ? ID_LIBRARY : 0;
            if (id && !again) onCommand(id); return 0;
        }
        if (lib && g.library.onKey(wp)) return 0; if (again) return 0;
        if (wp == VK_ESCAPE) { if (g.captured) capture(false); else onCommand(ID_LIBRARY); return 0; } if (wp == VK_PAUSE) { onCommand(ID_PAUSE); return 0; } if (lib) return 0;
        if (wp == VK_F5) onCommand(ID_SAVE); else if (wp == VK_F8) onCommand(ID_LOAD); else if (wp == VK_F12 && hasMouse()) capture(!g.captured);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP d = HDROP(wp); bool folder = false; std::wstring game;
        for (UINT i = 0, n = DragQueryFileW(d, 0xffffffff, nullptr, 0); i < n; i++) {
            wchar_t p[2048]; if (!DragQueryFileW(d, i, p, 2048)) continue; const DWORD a = GetFileAttributesW(p);
            if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) { g.library.addFolder(p); folder = true; } else if (game.empty()) game = p;
        }
        DragFinish(d); if (folder) setLibrary(true); else if (!game.empty()) openGame(game); return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show) {
    wchar_t exe[2048]; GetModuleFileNameW(nullptr, exe, 2048); g.exeDir = dirOf(exe); g.iniPath = g.exeDir + L"\\snes.ini"; g.saveDir = g.exeDir + L"\\saves"; loadSettings();
    std::vector<std::wstring> args; { int n = 0; LPWSTR* a = CommandLineToArgvW(GetCommandLineW(), &n); for (int i = 1; i < n; i++) args.push_back(a[i]); LocalFree(a); }
    std::vector<uint8_t> boot; for (const wchar_t* p : {L"\\data\\spc700.rom", L"\\bios\\spc700.rom", L"\\..\\data\\spc700.rom", L"\\..\\..\\data\\spc700.rom"}) if (boot.size() != 64) boot = readFile(g.exeDir + p);
    if (boot.size() != 64) { MessageBoxW(nullptr, L"data\\spc700.rom (64 bytes, the sound module's start program) is missing next to snes.exe.", L"SNES", MB_ICONERROR); return 1; }
    std::copy(boot.begin(), boot.end(), g.bootRom.begin());
    WNDCLASSW wc{}; wc.lpfnWndProc = wndProc; wc.hInstance = inst; wc.style = CS_DBLCLKS; wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION); wc.lpszClassName = L"SnesHybridWindow"; RegisterClassW(&wc); g.menu = buildMenu();
    g.hwnd = CreateWindowW(wc.lpszClassName, L"SNES", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 800, 760, nullptr, g.menu, inst, nullptr); DragAcceptFiles(g.hwnd, TRUE); g.pads.setWindow(g.hwnd);
    { RAWINPUTDEVICE r{1, 2, 0, g.hwnd}; RegisterRawInputDevices(&r, 1, sizeof r); } SetTimer(g.hwnd, 1, 250, nullptr); CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g.library.init(g.hwnd, g.exeDir + L"\\assets", g.iniPath); g.library.onLaunch = [](const std::wstring& p) { openGame(p); };
    g.library.onSortMenu = [](int x, int y) { POINT p{x, y}; ClientToScreen(g.hwnd, &p); updateMenu(); TrackPopupMenu(g.sortMenu, TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y, 0, g.hwnd, nullptr); };
    resizeForScale(); updateMenu(); ShowWindow(g.hwnd, show); timeBeginPeriod(1); audioOpen(); std::thread emu(emuThread), render(renderThread);
    if (!args.empty()) openGame(args[0], args.size() > 1 ? args[1] : L""); if (!g.loaded) setLibrary(true);
    MSG m; while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    { std::lock_guard<std::mutex> lk(g.frameMutex); g.running = false; } g.frameCv.notify_all(); g.taskCv.notify_all(); emu.join(); render.join();
    ClipCursor(nullptr); saveSettings(); g.library.shutdown(); audioClose(); CoUninitialize(); timeEndPeriod(1); return 0;
}
