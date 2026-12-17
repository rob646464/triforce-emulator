// Controls configuration (see controls.h).
#include "controls.h"

#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace controls {

using fast::HostBtn;

namespace {

Effect padBit(int p, uint8_t m) { return Effect{Effect::PadBit, uint8_t(p), m, HostBtn::Count}; }
Effect turbo(int p, uint8_t m) { return Effect{Effect::Turbo, uint8_t(p), m, HostBtn::Count}; }
Effect hb(HostBtn b) { return Effect{Effect::Btn, 0, 0, b}; }
HostBtn hbn(HostBtn first, int i) { return HostBtn(int(first) + i); }

using S = std::vector<std::string>;
using K = std::vector<int>;
// Functions, not globals: groups() can run during another file's static
// initialisation (the frontend's global Config), before globals here exist.
S kUp() { return {"h0u", "a1-"}; }
S kDown() { return {"h0d", "a1+"}; }
S kLeft() { return {"h0l", "a0-"}; }
S kRight() { return {"h0r", "a0+"}; }
S kPadA() { return {"b1", "b3"}; }
S kPadB() { return {"b0", "b2"}; }
S kSel() { return {"b6"}; }
S kStart() { return {"b7"}; }

GroupDef playerGroup(int p, K up, K down, K left, K right, K a, K b, K sel, K start) {
    static const char* const ids[4] = {"pad1", "pad2", "pad3", "pad4"};
    static const wchar_t* const names[4] = {L"Controller 1", L"Controller 2", L"Controller 3", L"Controller 4"};
    static const wchar_t* const notes[4] = {
        L"NES controller 1. Also the built-in buttons of the Hori Track, Pachinko and Hyper Shot.",
        L"NES controller 2. On a Famicom it has no Select/Start; its microphone is under Microphone.",
        L"Controller 3 (Four Score / Famicom 4-player adapters).",
        L"Controller 4 (Four Score / Famicom 4-player adapters)."};
    GroupDef g{ids[p], names[p], notes[p], p, true, {}};
    g.actions = {
        {"up", L"Up", padBit(p, 0x10), up, kUp()},
        {"down", L"Down", padBit(p, 0x20), down, kDown()},
        {"left", L"Left", padBit(p, 0x40), left, kLeft()},
        {"right", L"Right", padBit(p, 0x80), right, kRight()},
        {"a", L"A", padBit(p, 0x01), a, kPadA()},
        {"b", L"B", padBit(p, 0x02), b, kPadB()},
        {"select", L"Select", padBit(p, 0x04), sel, kSel()},
        {"start", L"Start", padBit(p, 0x08), start, kStart()},
        {"turbo_a", L"Turbo A", turbo(p, 0x01), {}, {}},
        {"turbo_b", L"Turbo B", turbo(p, 0x02), {}, {}},
    };
    return g;
}

std::vector<GroupDef> makeGroups() {
    std::vector<GroupDef> v;
    v.push_back(playerGroup(0, {VK_UP}, {VK_DOWN}, {VK_LEFT}, {VK_RIGHT}, {'X'}, {'Z'}, {VK_RSHIFT}, {VK_RETURN}));
    v.push_back(playerGroup(1, {VK_NUMPAD8}, {VK_NUMPAD2, VK_NUMPAD5}, {VK_NUMPAD4}, {VK_NUMPAD6}, {VK_NUMPAD0},
                            {VK_DECIMAL}, {VK_DIVIDE}, {VK_MULTIPLY}));
    v.push_back(playerGroup(2, {}, {}, {}, {}, {}, {}, {}, {}));
    v.push_back(playerGroup(3, {}, {}, {}, {}, {}, {}, {}, {}));

    {
        GroupDef g{"powerpad", L"Power Pad / Family Trainer",
                   L"The 12 mat sensors as you see the mat (row 1 is the far edge). Side A and B are handled automatically.",
                   0, false, {}};
        static const char* const ids[12] = {"r1c1", "r1c2", "r1c3", "r1c4", "r2c1", "r2c2", "r2c3", "r2c4",
                                            "r3c1", "r3c2", "r3c3", "r3c4"};
        static const wchar_t* const names[12] = {L"Row 1, column 1", L"Row 1, column 2", L"Row 1, column 3", L"Row 1, column 4",
                                                 L"Row 2, column 1", L"Row 2, column 2", L"Row 2, column 3", L"Row 2, column 4",
                                                 L"Row 3, column 1", L"Row 3, column 2", L"Row 3, column 3", L"Row 3, column 4"};
        static const int keys[12] = {'U', 'I', 'O', 'P', 'J', 'K', 'L', VK_OEM_1, 'M', VK_OEM_COMMA, VK_OEM_PERIOD, VK_OEM_2};
        for (int i = 0; i < 12; i++) g.actions.push_back({ids[i], names[i], hb(hbn(HostBtn::PowerPad1, i)), {keys[i]}, {}});
        v.push_back(std::move(g));
    }
    v.push_back({"lightgun", L"Light guns", L"Zapper, Famicom light gun and Hyper Shot. Aim with the mouse; the left mouse button always fires.",
                 0, false, {{"trigger", L"Trigger", hb(HostBtn::ZapperTrigger), {}, {}}}});
    v.push_back({"arkanoid", L"Arkanoid controller", L"The mouse also turns the knob, and the left mouse button also fires.", 0, false,
                 {{"fire", L"Fire", hb(HostBtn::ArkanoidFire), {'X'}, kPadA()},
                  {"left", L"Turn left", hb(HostBtn::ArkanoidLeft), {VK_LEFT}, kLeft()},
                  {"right", L"Turn right", hb(HostBtn::ArkanoidRight), {VK_RIGHT}, kRight()}}});
    v.push_back({"arkanoid2", L"Arkanoid II, 2nd controller", L"The second Vaus of Arkanoid II's two-player mode.", 1, false,
                 {{"fire", L"Fire", hb(HostBtn::Arkanoid2Fire), {VK_NUMPAD0}, kPadA()},
                  {"left", L"Turn left", hb(HostBtn::Arkanoid2Left), {VK_NUMPAD4}, kLeft()},
                  {"right", L"Turn right", hb(HostBtn::Arkanoid2Right), {VK_NUMPAD6}, kRight()}}});
    v.push_back({"boxing", L"Exciting Boxing bag", L"The punching bag's sensors.", 0, false,
                 {{"left_jab", L"Left jab", hb(HostBtn::BoxLeftJab), {'W'}, {"b2"}},
                  {"right_jab", L"Right jab", hb(HostBtn::BoxRightJab), {'R'}, {"b1"}},
                  {"straight", L"Straight", hb(HostBtn::BoxStraight), {'E'}, {"b3"}},
                  {"left_hook", L"Left hook", hb(HostBtn::BoxLeftHook), {'Q'}, {"b4"}},
                  {"right_hook", L"Right hook", hb(HostBtn::BoxRightHook), {'T'}, {"b5"}},
                  {"body", L"Body blow", hb(HostBtn::BoxBody), {'S'}, {"b0"}},
                  {"move_left", L"Move left", hb(HostBtn::BoxMoveLeft), {'A'}, kLeft()},
                  {"move_right", L"Move right", hb(HostBtn::BoxMoveRight), {'D'}, kRight()}}});
    {
        GroupDef g{"partytap", L"Party Tap", L"Six players' buttons.", 0, false, {}};
        static const char* const ids[6] = {"p1", "p2", "p3", "p4", "p5", "p6"};
        static const wchar_t* const names[6] = {L"Player 1", L"Player 2", L"Player 3", L"Player 4", L"Player 5", L"Player 6"};
        for (int i = 0; i < 6; i++)
            g.actions.push_back({ids[i], names[i], hb(hbn(HostBtn::PartyTap1, i)), {'1' + i}, {"b" + std::to_string(i)}});
        v.push_back(std::move(g));
    }
    {
        GroupDef g{"mahjong", L"Jissen Mahjong controller", L"Tiles A-N and the call buttons.", 0, false, {}};
        static const char* const ids[14] = {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n"};
        static const wchar_t* const names[14] = {L"Tile A", L"Tile B", L"Tile C", L"Tile D", L"Tile E", L"Tile F", L"Tile G",
                                                 L"Tile H", L"Tile I", L"Tile J", L"Tile K", L"Tile L", L"Tile M", L"Tile N"};
        for (int i = 0; i < 14; i++) g.actions.push_back({ids[i], names[i], hb(hbn(HostBtn::MahjongA, i)), {'A' + i}, {}});
        g.actions.push_back({"ron", L"Ron", hb(HostBtn::MahjongRon), {'Q'}, {}});
        g.actions.push_back({"riichi", L"Riichi", hb(HostBtn::MahjongRiichi), {'W'}, {}});
        g.actions.push_back({"chii", L"Chii", hb(HostBtn::MahjongChii), {'R'}, {}});
        g.actions.push_back({"pon", L"Pon", hb(HostBtn::MahjongPon), {'T'}, {}});
        g.actions.push_back({"kan", L"Kan", hb(HostBtn::MahjongKan), {'Y'}, {}});
        g.actions.push_back({"start", L"Start", hb(HostBtn::MahjongStart), {VK_RETURN}, kStart()});
        g.actions.push_back({"select", L"Select", hb(HostBtn::MahjongSelect), {VK_RSHIFT}, kSel()});
        v.push_back(std::move(g));
    }
    v.push_back({"toprider", L"Top Rider bike", L"Throttle: turbo beats fast beats slow. Gear toggles high/low.", 0, false,
                 {{"steer_left", L"Steer left", hb(HostBtn::RiderSteerLeft), {VK_LEFT}, kLeft()},
                  {"steer_right", L"Steer right", hb(HostBtn::RiderSteerRight), {VK_RIGHT}, kRight()},
                  {"turbo", L"Throttle: turbo", hb(HostBtn::RiderTurbo), {VK_UP}, {"h0u", "a5+"}},
                  {"fast", L"Throttle: fast", hb(HostBtn::RiderFast), {'X'}, {"b1"}},
                  {"slow", L"Throttle: slow", hb(HostBtn::RiderSlow), {'S'}, {"b3"}},
                  {"brake", L"Brake", hb(HostBtn::RiderBrake), {'Z'}, {"b0", "a2+"}},
                  {"wheelie", L"Wheelie", hb(HostBtn::RiderWheelie), {VK_DOWN}, {"h0d"}},
                  {"tilt_left", L"Lean back / tilt left", hb(HostBtn::RiderTiltLeft), {'Q'}, {"b4"}},
                  {"tilt_right", L"Lean forward / tilt right", hb(HostBtn::RiderTiltRight), {'E'}, {"b5"}},
                  {"gear", L"Shift gear", hb(HostBtn::RiderGear), {'G'}, {"b2"}},
                  {"start", L"Start", hb(HostBtn::RiderStart), {VK_RETURN}, kStart()},
                  {"select", L"Select", hb(HostBtn::RiderSelect), {VK_RSHIFT}, kSel()}}});
    v.push_back({"pachinko", L"Pachinko controller",
                 L"Hold the left mouse button; the mouse position sets the dial. Its pad buttons are Controller 1.", 0, false,
                 {{"full", L"Dial at full strength", hb(HostBtn::PachinkoFull), {VK_PRIOR}, {"a5+"}}}});
    v.push_back({"oekakids", L"Oeka Kids tablet", L"The mouse is the pen; the left button touches the tablet.", 0, false,
                 {{"click", L"Pen click", hb(HostBtn::OekaClick), {VK_SPACE}, {}}}});
    v.push_back({"mic", L"Microphone", L"Famicom controller 2's microphone and cartridge microphones. "
                 L"Input > PC microphone uses a real microphone instead.", 1, false,
                 {{"mic", L"Microphone (blow / shout)", Effect{Effect::Mic, 0, 0, HostBtn::Count}, {'V'}, {}}}});
    return v;
}

} // namespace

const std::vector<GroupDef>& groups() {
    static const std::vector<GroupDef> g = makeGroups();
    return g;
}

// ---------------------------------------------------------------- config
Config::Config() {
    const auto& gs = groups();
    device.assign(gs.size(), "");
    deviceName.assign(gs.size(), L"");
    bind.resize(gs.size());
    for (size_t g = 0; g < gs.size(); g++) resetGroup(g);
}

void Config::resetGroup(size_t g) {
    const GroupDef& d = groups()[g];
    bind[g].assign(d.actions.size(), Binding());
    for (size_t a = 0; a < d.actions.size(); a++) {
        bind[g][a].keys = d.actions[a].keys;
        for (const auto& c : d.actions[a].pad) {
            pads::Input in;
            if (pads::parseInputCode(c, in)) bind[g][a].pad.push_back(in);
        }
    }
}

namespace {
std::wstring wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }
std::string narrow(const std::wstring& s) {
    std::string o;
    for (wchar_t c : s) o += c < 128 ? char(c) : '?';
    return o;
}
} // namespace

void Config::load(const std::wstring& ini) {
    const auto& gs = groups();
    wchar_t buf[1024];
    for (size_t g = 0; g < gs.size(); g++) {
        std::wstring gid = wide(gs[g].id);
        GetPrivateProfileStringW(L"controls", (gid + L".device").c_str(), L"", buf, 1024, ini.c_str());
        device[g] = narrow(buf);
        GetPrivateProfileStringW(L"controls", (gid + L".device_name").c_str(), L"", buf, 1024, ini.c_str());
        deviceName[g] = buf;
        for (size_t a = 0; a < gs[g].actions.size(); a++) {
            std::wstring key = gid + L"." + wide(gs[g].actions[a].id);
            GetPrivateProfileStringW(L"controls", key.c_str(), L"\x01", buf, 1024, ini.c_str());
            if (buf[0] == 1) continue;                     // not stored: keep the default
            Binding b;
            std::string s = narrow(buf);
            for (size_t p = 0; p < s.size();) {
                size_t q = s.find(',', p);
                if (q == std::string::npos) q = s.size();
                std::string t = s.substr(p, q - p);
                p = q + 1;
                if (t.size() < 2) continue;
                if (t[0] == 'k') {
                    int vk = int(strtol(t.c_str() + 1, nullptr, 16));
                    if (vk > 0 && vk < 256) b.keys.push_back(vk);
                } else if (t[0] == 'p') {
                    pads::Input in;
                    if (pads::parseInputCode(t.substr(1), in)) b.pad.push_back(in);
                }
            }
            bind[g][a] = b;
        }
    }
}

void Config::save(const std::wstring& ini) const {
    const auto& gs = groups();
    for (size_t g = 0; g < gs.size(); g++) {
        std::wstring gid = wide(gs[g].id);
        WritePrivateProfileStringW(L"controls", (gid + L".device").c_str(), device[g].empty() ? nullptr : wide(device[g]).c_str(),
                                   ini.c_str());
        WritePrivateProfileStringW(L"controls", (gid + L".device_name").c_str(),
                                   deviceName[g].empty() || device[g].empty() || device[g] == "none" ? nullptr : deviceName[g].c_str(),
                                   ini.c_str());
        for (size_t a = 0; a < gs[g].actions.size(); a++) {
            std::string s;
            char tmp[16];
            for (int k : bind[g][a].keys) { snprintf(tmp, sizeof tmp, "k%02X", k); s += (s.empty() ? "" : ",") + std::string(tmp); }
            for (const auto& in : bind[g][a].pad) s += (s.empty() ? "p" : ",p") + pads::inputCode(in);
            WritePrivateProfileStringW(L"controls", (gid + L"." + wide(gs[g].actions[a].id)).c_str(), wide(s).c_str(), ini.c_str());
        }
    }
}

std::vector<std::string> resolveDevices(const Config& c, const std::vector<pads::Info>& connected) {
    const auto& gs = groups();
    std::vector<std::string> out(gs.size());
    auto isConnected = [&](const std::string& id) {
        return std::any_of(connected.begin(), connected.end(), [&](const pads::Info& i) { return i.id == id; });
    };
    std::set<std::string> taken;
    for (size_t g = 0; g < 4; g++)
        if (!c.device[g].empty() && c.device[g] != "none") taken.insert(c.device[g]);
    size_t next = 0;
    for (size_t g = 0; g < 4; g++) {
        if (c.device[g] == "none") continue;
        if (!c.device[g].empty()) { if (isConnected(c.device[g])) out[g] = c.device[g]; continue; }
        while (next < connected.size() && taken.count(connected[next].id)) next++;
        if (next < connected.size()) out[g] = connected[next++].id;
    }
    for (size_t g = 4; g < gs.size(); g++) {
        if (c.device[g] == "none") continue;
        if (c.device[g].empty()) out[g] = out[size_t(gs[g].autoPlayer)];
        else if (isConnected(c.device[g])) out[g] = c.device[g];
    }
    return out;
}

Output evaluate(const Config& c, pads::Manager& pm, const std::bitset<256>& keys, uint64_t frame) {
    Output o;
    const auto& gs = groups();
    std::vector<std::string> dev = resolveDevices(c, pm.list());
    std::map<std::string, pads::State> states;
    for (const auto& id : dev)
        if (!id.empty() && !states.count(id)) { pads::State s; if (pm.state(id, s)) states[id] = s; }
    const bool turboOn = (frame >> 1 & 1) == 0;        // 15 Hz: 2 frames on, 2 off
    for (size_t g = 0; g < gs.size(); g++) {
        auto st = states.find(dev[g]);
        for (size_t a = 0; a < gs[g].actions.size(); a++) {
            const Binding& b = c.bind[g][a];
            bool on = false;
            for (int k : b.keys) on |= keys[size_t(k) & 255];
            if (st != states.end()) for (const auto& in : b.pad) on |= pads::pressed(st->second, in);
            if (!on) continue;
            const Effect& e = gs[g].actions[a].effect;
            switch (e.kind) {
            case Effect::PadBit: o.pad[e.player] |= e.bit; break;
            case Effect::Turbo: if (turboOn) o.pad[e.player] |= e.bit; break;
            case Effect::Btn: o.btn[size_t(e.btn)] = true; break;
            case Effect::Mic: o.mic = true; break;
            }
        }
    }
    return o;
}

std::wstring keyName(int vk) {
    switch (vk) {
    case VK_LSHIFT: return L"Left Shift";
    case VK_RSHIFT: return L"Right Shift";
    case VK_LCONTROL: return L"Left Ctrl";
    case VK_RCONTROL: return L"Right Ctrl";
    case VK_LMENU: return L"Left Alt";
    case VK_RMENU: return L"Right Alt";
    case VK_RETURN: return L"Enter";
    case VK_PRIOR: return L"Page Up";
    case VK_NEXT: return L"Page Down";
    case VK_UP: return L"Up arrow";
    case VK_DOWN: return L"Down arrow";
    case VK_LEFT: return L"Left arrow";
    case VK_RIGHT: return L"Right arrow";
    default: break;
    }
    UINT sc = MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC);
    bool ext = false;
    switch (vk) {
    case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END: case VK_DIVIDE: case VK_NUMLOCK:
    case VK_LWIN: case VK_RWIN: case VK_APPS: ext = true; break;
    default: break;
    }
    wchar_t b[64] = {};
    if (sc && GetKeyNameTextW(LONG(sc << 16 | (ext ? 1u << 24 : 0u)), b, 64) > 0) return b;
    swprintf(b, 64, L"Key %02X", vk);
    return b;
}

// ================================================================ the window
namespace {

enum {
    IDC_GROUPS = 101, IDC_DEVICE, IDC_DEVINFO, IDC_NOTE, IDC_LIST, IDC_STATUS,
    IDC_SET, IDC_ADD, IDC_CLEARK, IDC_CLEARP, IDC_RESET, IDC_RESETALL, IDC_OK, IDC_CANCEL,
};
constexpr UINT_PTR kTimer = 1;

struct Dlg {
    Config cfg;
    pads::Manager& pm;
    HWND hwnd = nullptr, groups = nullptr, device = nullptr, devinfo = nullptr, note = nullptr, list = nullptr,
         status = nullptr;
    HFONT font = nullptr, bold = nullptr;
    int dpi = 96;
    size_t group = 0;
    std::vector<std::string> comboIds;            // per combo item: "", "none", id
    std::vector<pads::Info> connected;
    std::vector<int> shownPressed;
    bool done = false, ok = false;
    bool swallow = false;                         // eat key messages until the captured key is released
    DWORD swallowSince = 0;
    struct Capture {
        bool on = false, add = false;
        size_t action = 0;
        DWORD start = 0;
        std::bitset<256> keys;
        std::map<std::string, pads::State> pads;
    } cap;
    explicit Dlg(pads::Manager& m) : pm(m) {}
    int px(int v) const { return MulDiv(v, dpi, 96); }
};

// Left/right-specific virtual key of a WM_KEYDOWN.
int messageVk(WPARAM wp, LPARAM lp) {
    int vk = int(wp);
    UINT sc = (UINT(lp) >> 16) & 0xFF;
    bool ext = (lp >> 24) & 1;
    switch (vk) {
    case VK_SHIFT: return int(MapVirtualKeyW(sc, MAPVK_VSC_TO_VK_EX)) == VK_RSHIFT ? VK_RSHIFT : VK_LSHIFT;
    case VK_CONTROL: return ext ? VK_RCONTROL : VK_LCONTROL;
    case VK_MENU: return ext ? VK_RMENU : VK_LMENU;
    default: return vk;
    }
}

bool skipKey(int vk) {
    return vk < 8 || vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN ||
           vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL || (vk >= 0xA6 && vk <= 0xB7) /* browser/media */;
}
std::bitset<256> heldKeys() {
    std::bitset<256> k;
    for (int v = 1; v < 256; v++) if (!skipKey(v) && (GetAsyncKeyState(v) & 0x8000)) k[size_t(v)] = true;
    return k;
}

const pads::Info* infoOf(Dlg& d, const std::string& id) {
    for (const auto& i : d.connected) if (i.id == id) return &i;
    return nullptr;
}

std::string resolvedFor(Dlg& d, size_t g) { return resolveDevices(d.cfg, d.connected)[g]; }

std::wstring bindingText(Dlg& d, size_t g, size_t a, bool pad) {
    const Binding& b = d.cfg.bind[g][a];
    std::wstring s;
    if (!pad) {
        for (int k : b.keys) s += (s.empty() ? L"" : L",  ") + keyName(k);
    } else {
        const pads::Info* i = infoOf(d, resolvedFor(d, g));
        bool x = !i || i->xinput;
        for (const auto& in : b.pad) s += (s.empty() ? L"" : L",  ") + pads::inputName(in, x);
    }
    return s.empty() ? L"-" : s;
}

void setStatus(Dlg& d, const std::wstring& s) { SetWindowTextW(d.status, s.c_str()); }

void fillRow(Dlg& d, size_t a, bool pressed) {
    const GroupDef& gd = groups()[d.group];
    std::wstring name = std::wstring(pressed ? L"● " : L"     ") + gd.actions[a].name;
    std::wstring k = bindingText(d, d.group, a, false), p = bindingText(d, d.group, a, true);
    ListView_SetItemText(d.list, int(a), 0, name.data());
    ListView_SetItemText(d.list, int(a), 1, k.data());
    ListView_SetItemText(d.list, int(a), 2, p.data());
}

void fillDevices(Dlg& d) {
    const size_t g = d.group;
    SendMessageW(d.device, CB_RESETCONTENT, 0, 0);
    d.comboIds.clear();
    std::string res = resolvedFor(d, g);
    const pads::Info* ri = infoOf(d, res);
    std::wstring autoText = L"Automatic";
    if (groups()[g].player) autoText += L" (next connected controller)";
    else autoText += std::wstring(L" (same as ") + groups()[size_t(groups()[g].autoPlayer)].name + L")";
    auto add = [&](const std::wstring& t, const std::string& id) {
        SendMessageW(d.device, CB_ADDSTRING, 0, LPARAM(t.c_str()));
        d.comboIds.push_back(id);
    };
    add(autoText, "");
    add(L"None (keyboard only)", "none");
    for (const auto& i : d.connected) add(i.name + (i.xinput ? L"" : L"  [DirectInput]"), i.id);
    const std::string& cur = d.cfg.device[g];
    if (!cur.empty() && cur != "none" && !infoOf(d, cur))
        add((d.cfg.deviceName[g].empty() ? std::wstring(L"Controller") : d.cfg.deviceName[g]) + L"  (not connected)", cur);
    for (size_t i = 0; i < d.comboIds.size(); i++)
        if (d.comboIds[i] == cur) SendMessageW(d.device, CB_SETCURSEL, i, 0);
    std::wstring info = ri ? L"Using: " + ri->name : L"Using: no controller (keyboard only)";
    wchar_t n[64];
    swprintf(n, 64, L"     •  %d controller%ls connected", int(d.connected.size()), d.connected.size() == 1 ? L"" : L"s");
    SetWindowTextW(d.devinfo, (info + n).c_str());
}

void fillGroup(Dlg& d) {
    const GroupDef& gd = groups()[d.group];
    SetWindowTextW(d.note, gd.note);
    SendMessageW(d.list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(d.list);
    for (size_t a = 0; a < gd.actions.size(); a++) {
        LVITEMW it{};
        it.mask = LVIF_TEXT;
        it.iItem = int(a);
        it.pszText = const_cast<wchar_t*>(L"");
        ListView_InsertItem(d.list, &it);
        fillRow(d, a, false);
    }
    ListView_SetItemState(d.list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    SendMessageW(d.list, WM_SETREDRAW, TRUE, 0);
    d.shownPressed.assign(gd.actions.size(), 0);
    fillDevices(d);
}

void stopCapture(Dlg& d, const std::wstring& msg) {
    d.cap.on = false;
    setStatus(d, msg);
}

void startCapture(Dlg& d, bool add) {
    int a = ListView_GetNextItem(d.list, -1, LVNI_SELECTED);
    if (a < 0) { setStatus(d, L"Select a button in the list first."); return; }
    d.cap = Dlg::Capture();
    d.cap.on = true;
    d.cap.add = add;
    d.cap.action = size_t(a);
    d.cap.start = GetTickCount();
    d.cap.keys = heldKeys();
    d.pm.poll();
    for (const auto& i : d.connected) { pads::State s; if (d.pm.state(i.id, s)) d.cap.pads[i.id] = s; }
    SetFocus(d.hwnd);                     // keys must not drive the dialog's controls meanwhile
    setStatus(d, std::wstring(add ? L"Adding to “" : L"Setting “") + groups()[d.group].actions[size_t(a)].name +
                     L"”: press a key, or a button, stick or D-pad direction on a controller.  (Esc cancels)");
}

void bindCaptured(Dlg& d, int vk, const pads::Input* in) {
    Binding& b = d.cfg.bind[d.group][d.cap.action];
    if (vk) {
        if (!d.cap.add) b.keys.clear();
        if (std::find(b.keys.begin(), b.keys.end(), vk) == b.keys.end() && b.keys.size() < 4) b.keys.push_back(vk);
    } else {
        if (!d.cap.add) b.pad.clear();
        if (std::find(b.pad.begin(), b.pad.end(), *in) == b.pad.end() && b.pad.size() < 4) b.pad.push_back(*in);
    }
    size_t a = d.cap.action;
    d.swallow = true;
    d.swallowSince = GetTickCount();
    fillRow(d, a, false);
    std::wstring what = vk ? keyName(vk) : pads::inputName(*in, true);
    stopCapture(d, std::wstring(L"“") + groups()[d.group].actions[a].name + L"” ← " + what);
    // Move on to the next button, like most emulators' "set all" flow.
    if (a + 1 < groups()[d.group].actions.size()) {
        ListView_SetItemState(d.list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_SetItemState(d.list, int(a + 1), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(d.list, int(a + 1), FALSE);
    }
    SetFocus(d.list);
}

void tickCapture(Dlg& d) {
    if (GetTickCount() - d.cap.start > 8000) { stopCapture(d, L"Nothing pressed; cancelled."); SetFocus(d.list); return; }
    std::bitset<256> k = heldKeys();
    for (int v = 1; v < 256; v++) {
        if (k[size_t(v)] && !d.cap.keys[size_t(v)]) {
            if (v == VK_ESCAPE) {
                stopCapture(d, L"Cancelled.");
                d.swallow = true; d.swallowSince = GetTickCount();
                SetFocus(d.list);
                return;
            }
            bindCaptured(d, v, nullptr);
            return;
        }
    }
    d.cap.keys &= k;                       // released keys may be pressed again
    for (const auto& i : d.connected) {
        pads::State s;
        if (!d.pm.state(i.id, s)) continue;
        auto it = d.cap.pads.find(i.id);
        if (it == d.cap.pads.end()) { d.cap.pads[i.id] = s; continue; }
        pads::State& b = it->second;
        for (int n = 0; n < pads::kButtons; n++) {
            if (s.button[size_t(n)] && !b.button[size_t(n)]) {
                pads::Input in{pads::Input::Button, uint8_t(n), 0};
                bindCaptured(d, 0, &in);
                return;
            }
            b.button[size_t(n)] = s.button[size_t(n)];
        }
        for (int n = 0; n < pads::kHats; n++) {
            uint8_t nw = uint8_t(s.hat[size_t(n)] & ~b.hat[size_t(n)]);
            if (nw) {
                uint8_t dir = nw & 1 ? 1 : nw & 2 ? 2 : nw & 4 ? 4 : 8;
                pads::Input in{pads::Input::Hat, uint8_t(n), dir};
                bindCaptured(d, 0, &in);
                return;
            }
            b.hat[size_t(n)] = s.hat[size_t(n)];
        }
        for (int n = 0; n < pads::kAxes; n++) {
            float v = s.axis[size_t(n)], base = b.axis[size_t(n)];
            if (std::abs(v - base) > 0.6f && std::abs(v) > 0.5f) {
                pads::Input in{v > 0 ? pads::Input::AxisPos : pads::Input::AxisNeg, uint8_t(n), 0};
                bindCaptured(d, 0, &in);
                return;
            }
        }
    }
}

void tick(Dlg& d) {
    d.pm.poll();
    std::vector<pads::Info> now = d.pm.list();
    bool changed = now.size() != d.connected.size();
    for (size_t i = 0; !changed && i < now.size(); i++) changed = now[i].id != d.connected[i].id;
    if (changed) {
        d.connected = now;
        fillDevices(d);
        for (size_t a = 0; a < groups()[d.group].actions.size(); a++) fillRow(d, a, d.shownPressed[a] != 0);
    }
    if (d.swallow && GetTickCount() - d.swallowSince > 1500) d.swallow = false;
    if (d.cap.on) { tickCapture(d); return; }
    // Live view: mark the buttons that are held right now.
    const GroupDef& gd = groups()[d.group];
    const bool fg = GetForegroundWindow() == d.hwnd;
    std::bitset<256> keys = fg ? heldKeys() : std::bitset<256>();
    pads::State st;
    bool havePad = d.pm.state(resolvedFor(d, d.group), st);
    for (size_t a = 0; a < gd.actions.size(); a++) {
        const Binding& b = d.cfg.bind[d.group][a];
        bool on = false;
        for (int k : b.keys) on |= keys[size_t(k) & 255];
        if (havePad) for (const auto& in : b.pad) on |= pads::pressed(st, in);
        if (int(on) != d.shownPressed[a]) {
            d.shownPressed[a] = on;
            std::wstring name = std::wstring(on ? L"● " : L"     ") + gd.actions[a].name;
            ListView_SetItemText(d.list, int(a), 0, name.data());
        }
    }
}

HWND mk(Dlg& d, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0) {
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, d.px(x), d.px(y), d.px(w), d.px(h), d.hwnd,
                             HMENU(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, WPARAM(d.font), TRUE);
    return c;
}

void create(Dlg& d) {
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof ncm;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    LOGFONTW lf = ncm.lfMessageFont;
    lf.lfHeight = -MulDiv(9, d.dpi, 72);
    d.font = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_SEMIBOLD;
    d.bold = CreateFontIndirectW(&lf);

    HWND h = mk(d, L"STATIC", L"Configure", 0, 12, 10, 200, 18, 0);
    SendMessageW(h, WM_SETFONT, WPARAM(d.bold), TRUE);
    d.groups = mk(d, L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                  12, 30, 200, 424, IDC_GROUPS);
    for (const auto& g : groups()) SendMessageW(d.groups, LB_ADDSTRING, 0, LPARAM(g.name));
    SendMessageW(d.groups, LB_SETCURSEL, 0, 0);

    h = mk(d, L"STATIC", L"Game controller:", SS_CENTERIMAGE, 226, 30, 100, 24, 0);
    d.device = mk(d, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 330, 30, 430, 300, IDC_DEVICE);
    d.devinfo = mk(d, L"STATIC", L"", SS_ENDELLIPSIS, 226, 60, 534, 18, IDC_DEVINFO);
    d.note = mk(d, L"STATIC", L"", 0, 226, 82, 534, 32, IDC_NOTE);

    d.list = mk(d, WC_LISTVIEWW, L"", WS_BORDER | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                226, 118, 534, 304, IDC_LIST);
    ListView_SetExtendedListViewStyle(d.list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    struct Col { const wchar_t* t; int w; } cols[] = {{L"Button", 190}, {L"Keyboard", 150}, {L"Game controller", 190}};
    for (int i = 0; i < 3; i++) {
        LVCOLUMNW c{};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.pszText = const_cast<wchar_t*>(cols[i].t);
        c.cx = d.px(cols[i].w);
        ListView_InsertColumn(d.list, i, &c);
    }
    d.status = mk(d, L"STATIC", L"Double-click a button (or press Set) and then press the key or controller input to use.",
                  SS_ENDELLIPSIS, 226, 428, 534, 18, IDC_STATUS);
    mk(d, L"BUTTON", L"&Set...", WS_TABSTOP, 226, 452, 70, 26, IDC_SET);
    mk(d, L"BUTTON", L"&Add...", WS_TABSTOP, 300, 452, 70, 26, IDC_ADD);
    mk(d, L"BUTTON", L"Clear &keys", WS_TABSTOP, 374, 452, 84, 26, IDC_CLEARK);
    mk(d, L"BUTTON", L"Clear &controller", WS_TABSTOP, 462, 452, 110, 26, IDC_CLEARP);
    mk(d, L"BUTTON", L"&Defaults", WS_TABSTOP, 576, 452, 80, 26, IDC_RESET);
    mk(d, L"BUTTON", L"All defaults", WS_TABSTOP, 660, 452, 100, 26, IDC_RESETALL);
    mk(d, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 600, 490, 76, 28, IDC_OK);
    mk(d, L"BUTTON", L"Cancel", WS_TABSTOP, 684, 490, 76, 28, IDC_CANCEL);
    mk(d, L"STATIC", L"Use Add to give a button several keys or controller inputs. Controllers are picked up "
       L"automatically when plugged in.", 0, 12, 460, 200, 64, 0);

    d.connected = d.pm.list();
    fillGroup(d);
    SetTimer(d.hwnd, kTimer, 16, nullptr);
}

LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Dlg* d = reinterpret_cast<Dlg*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        d = static_cast<Dlg*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(d));
        d->hwnd = hwnd;
        create(*d);
        return 0;
    }
    case WM_TIMER:
        if (d) tick(*d);
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode(HDC(wp), TRANSPARENT);
        return LRESULT(GetSysColorBrush(COLOR_BTNFACE));
    case WM_NOTIFY: {
        auto* nm = reinterpret_cast<NMHDR*>(lp);
        if (d && nm->idFrom == IDC_LIST && nm->code == NM_DBLCLK) startCapture(*d, false);
        if (d && nm->idFrom == IDC_LIST && nm->code == LVN_KEYDOWN &&
            reinterpret_cast<NMLVKEYDOWN*>(lp)->wVKey == VK_RETURN) startCapture(*d, false);
        return 0;
    }
    case WM_COMMAND: {
        if (!d) break;
        int id = LOWORD(wp), code = HIWORD(wp);
        if (d->cap.on && id != 0) stopCapture(*d, L"Cancelled.");
        int sel = ListView_GetNextItem(d->list, -1, LVNI_SELECTED);
        switch (id) {
        case IDC_GROUPS:
            if (code == LBN_SELCHANGE) {
                int g = int(SendMessageW(d->groups, LB_GETCURSEL, 0, 0));
                if (g >= 0) { d->group = size_t(g); fillGroup(*d); }
            }
            break;
        case IDC_DEVICE:
            if (code == CBN_SELCHANGE) {
                int i = int(SendMessageW(d->device, CB_GETCURSEL, 0, 0));
                if (i >= 0 && size_t(i) < d->comboIds.size()) {
                    d->cfg.device[d->group] = d->comboIds[size_t(i)];
                    const pads::Info* inf = infoOf(*d, d->comboIds[size_t(i)]);
                    if (inf) d->cfg.deviceName[d->group] = inf->name;
                    fillGroup(*d);
                }
            }
            break;
        case IDC_SET: startCapture(*d, false); break;
        case IDC_ADD: startCapture(*d, true); break;
        case IDC_CLEARK:
        case IDC_CLEARP:
            if (sel >= 0) {
                auto& b = d->cfg.bind[d->group][size_t(sel)];
                if (id == IDC_CLEARK) b.keys.clear(); else b.pad.clear();
                fillRow(*d, size_t(sel), false);
            }
            break;
        case IDC_RESET: d->cfg.resetGroup(d->group); d->cfg.device[d->group].clear(); fillGroup(*d); break;
        case IDC_RESETALL:
            if (MessageBoxW(hwnd, L"Reset every controller and accessory to the default controls?", L"Controls",
                            MB_OKCANCEL | MB_ICONQUESTION) == IDOK) {
                d->cfg = Config();
                fillGroup(*d);
            }
            break;
        case IDOK:
        case IDC_OK: d->ok = true; d->done = true; break;
        case IDCANCEL:
        case IDC_CANCEL: d->done = true; break;
        }
        return 0;
    }
    case WM_CLOSE:
        if (d) d->done = true;
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimer);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

bool showDialog(HWND owner, Config& cfg, pads::Manager& pm) {
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    static bool registered = false;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = L"NesControlsWindow";
        wc.hIcon = HICON(SendMessageW(owner, WM_GETICON, ICON_BIG, 0));
        RegisterClassW(&wc);
        registered = true;
    }
    Dlg d(pm);
    d.cfg = cfg;
    HDC dc = GetDC(owner);
    d.dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(owner, dc);
    RECT r{0, 0, d.px(772), d.px(530)};
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
    RECT o;
    GetWindowRect(owner, &o);
    int w = r.right - r.left, h = r.bottom - r.top;
    int x = std::max(0L, o.left + (o.right - o.left - w) / 2), y = std::max(0L, o.top + (o.bottom - o.top - h) / 2);
    EnableWindow(owner, FALSE);
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"NesControlsWindow", L"Configure controls", style, x, y, w, h, owner,
                                nullptr, inst, &d);
    ShowWindow(hwnd, SW_SHOW);
    SetFocus(d.list);
    MSG m;
    bool quit = false;
    while (!d.done) {
        BOOL r2 = GetMessageW(&m, nullptr, 0, 0);
        if (r2 <= 0) { quit = true; break; }
        const bool isKey = m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN || m.message == WM_CHAR ||
                           m.message == WM_SYSCHAR || m.message == WM_KEYUP || m.message == WM_SYSKEYUP;
        if (d.swallow && (m.message == WM_KEYUP || m.message == WM_SYSKEYUP)) d.swallow = false;
        else if (d.cap.on && (m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN) && !((m.lParam >> 30) & 1)) {
            int vk = messageVk(m.wParam, m.lParam);
            if (vk == VK_ESCAPE) {
                stopCapture(d, L"Cancelled.");
                d.swallow = true; d.swallowSince = GetTickCount();
                SetFocus(d.list);
            } else if (!skipKey(vk)) {
                bindCaptured(d, vk, nullptr);
            }
            continue;
        }
        const bool eat = d.cap.on || d.swallow;
        if (eat && isKey) continue;
        if (!eat && IsDialogMessageW(hwnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    EnableWindow(owner, TRUE);
    DestroyWindow(hwnd);
    DeleteObject(d.font);
    DeleteObject(d.bold);
    SetForegroundWindow(owner);
    if (quit) PostQuitMessage(int(m.wParam));
    if (d.ok) cfg = d.cfg;
    return d.ok;
}

} // namespace controls
