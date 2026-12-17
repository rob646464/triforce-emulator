// PC game controllers: XInput + DirectInput 8 (see gamepads.h).
//
// XInput pads also show up in DirectInput; those are skipped there (raw
// input device names of XInput pads contain "IG_"; their VID/PID is matched
// against the DirectInput product GUID), so each pad appears once.
#define DIRECTINPUT_VERSION 0x0800
#include "gamepads.h"

#include <dinput.h>
#include <xinput.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <set>

namespace pads {

namespace {

using XGetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
using XGetCaps = DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);

const wchar_t* const kXButtons[] = {L"A", L"B", L"X", L"Y", L"LB", L"RB", L"Back", L"Start",
                                    L"Left stick press", L"Right stick press"};
const wchar_t* const kXAxes[][2] = {{L"Left stick right", L"Left stick left"},
                                    {L"Left stick down", L"Left stick up"},
                                    {L"Left trigger", L"Left trigger (released)"},
                                    {L"Right stick right", L"Right stick left"},
                                    {L"Right stick down", L"Right stick up"},
                                    {L"Right trigger", L"Right trigger (released)"}};
const wchar_t* const kDiAxes[] = {L"X axis", L"Y axis", L"Z axis", L"X rotation", L"Y rotation",
                                  L"Z rotation", L"Slider 1", L"Slider 2"};

const wchar_t* hatDir(uint8_t d) {
    switch (d) { case 1: return L"up"; case 2: return L"right"; case 4: return L"down"; default: return L"left"; }
}

std::string guidStr(const GUID& g) {
    char b[64];
    snprintf(b, sizeof b, "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", static_cast<unsigned long>(g.Data1),
             g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6],
             g.Data4[7]);
    return b;
}

// VID/PID (as MAKELONG(vid, pid)) of every XInput pad, from raw input names.
std::set<DWORD> xinputVidPids() {
    std::set<DWORD> out;
    UINT n = 0;
    if (GetRawInputDeviceList(nullptr, &n, sizeof(RAWINPUTDEVICELIST)) != 0 || !n) return out;
    std::vector<RAWINPUTDEVICELIST> list(n);
    n = GetRawInputDeviceList(list.data(), &n, sizeof(RAWINPUTDEVICELIST));
    if (n == UINT(-1)) return out;
    for (UINT i = 0; i < n; i++) {
        if (list[i].dwType != RIM_TYPEHID) continue;
        wchar_t name[512];
        UINT sz = 512;
        if (GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICENAME, name, &sz) == UINT(-1)) continue;
        std::wstring s(name);
        for (auto& c : s) c = wchar_t(towupper(c));
        if (s.find(L"IG_") == std::wstring::npos) continue;
        size_t v = s.find(L"VID_"), p = s.find(L"PID_");
        if (v == std::wstring::npos || p == std::wstring::npos) continue;
        DWORD vid = DWORD(wcstoul(s.c_str() + v + 4, nullptr, 16)) & 0xFFFF;
        DWORD pid = DWORD(wcstoul(s.c_str() + p + 4, nullptr, 16)) & 0xFFFF;
        out.insert(MAKELONG(vid, pid));
    }
    return out;
}

} // namespace

std::wstring inputName(const Input& in, bool xinput) {
    wchar_t b[64];
    switch (in.kind) {
    case Input::Button:
        if (xinput && in.index < std::size(kXButtons)) return kXButtons[in.index];
        swprintf(b, 64, L"Button %d", in.index + 1);
        return b;
    case Input::AxisPos:
    case Input::AxisNeg: {
        bool neg = in.kind == Input::AxisNeg;
        if (xinput && in.index < std::size(kXAxes)) return kXAxes[in.index][neg ? 1 : 0];
        swprintf(b, 64, L"%ls %lc", in.index < kAxes ? kDiAxes[in.index] : L"Axis", neg ? L'-' : L'+');
        return b;
    }
    case Input::Hat:
        if (xinput) return std::wstring(L"D-pad ") + hatDir(in.dir);
        if (in.index == 0) return std::wstring(L"Hat ") + hatDir(in.dir);
        swprintf(b, 64, L"Hat %d %ls", in.index + 1, hatDir(in.dir));
        return b;
    default: return L"";
    }
}

std::string inputCode(const Input& in) {
    char b[16];
    switch (in.kind) {
    case Input::Button: snprintf(b, sizeof b, "b%d", in.index); return b;
    case Input::AxisPos: snprintf(b, sizeof b, "a%d+", in.index); return b;
    case Input::AxisNeg: snprintf(b, sizeof b, "a%d-", in.index); return b;
    case Input::Hat: {
        char d = in.dir == 1 ? 'u' : in.dir == 2 ? 'r' : in.dir == 4 ? 'd' : 'l';
        snprintf(b, sizeof b, "h%d%c", in.index, d);
        return b;
    }
    default: return "";
    }
}

bool parseInputCode(const std::string& s, Input& out) {
    if (s.size() < 2) return false;
    char* end = nullptr;
    long n = strtol(s.c_str() + 1, &end, 10);
    if (end == s.c_str() + 1 || n < 0) return false;
    Input in;
    in.index = uint8_t(n);
    switch (s[0]) {
    case 'b': if (n >= kButtons || *end) return false; in.kind = Input::Button; break;
    case 'a':
        if (n >= kAxes || (*end != '+' && *end != '-') || end[1]) return false;
        in.kind = *end == '+' ? Input::AxisPos : Input::AxisNeg;
        break;
    case 'h':
        if (n >= kHats || !*end || end[1]) return false;
        in.kind = Input::Hat;
        in.dir = *end == 'u' ? 1 : *end == 'r' ? 2 : *end == 'd' ? 4 : *end == 'l' ? 8 : 0;
        if (!in.dir) return false;
        break;
    default: return false;
    }
    out = in;
    return true;
}

bool pressed(const State& s, const Input& in) {
    switch (in.kind) {
    case Input::Button: return in.index < kButtons && s.button[in.index];
    case Input::AxisPos: return in.index < kAxes && s.axis[in.index] > 0.5f;
    case Input::AxisNeg: return in.index < kAxes && s.axis[in.index] < -0.5f;
    case Input::Hat: return in.index < kHats && (s.hat[in.index] & in.dir);
    default: return false;
    }
}

// ---------------------------------------------------------------- devices
struct Manager::Dev {
    Info info;
    int xslot = -1;                       // XInput slot, or -1
    GUID guid{};                          // DirectInput instance
    IDirectInputDevice8W* di = nullptr;
    bool axisPresent[kAxes] = {};
    bool connected = false;
    State st;
    ~Dev() { if (di) { di->Unacquire(); di->Release(); } }
};

Manager::Manager() {
    for (const wchar_t* dll : {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"}) {
        xinputDll_ = LoadLibraryW(dll);
        if (xinputDll_) break;
    }
    if (xinputDll_) {
        xinputGetState_ = reinterpret_cast<void*>(GetProcAddress(xinputDll_, "XInputGetState"));
        xinputGetCaps_ = reinterpret_cast<void*>(GetProcAddress(xinputDll_, "XInputGetCapabilities"));
    }
    for (int i = 0; i < 4; i++) {
        auto d = std::make_unique<Dev>();
        d->xslot = i;
        d->info.id = "xinput:" + std::to_string(i);
        d->info.xinput = true;
        d->info.buttons = 10; d->info.axes = 6; d->info.hats = 1;
        d->info.name = L"Xbox controller " + std::to_wstring(i + 1);
        devs_.push_back(std::move(d));
    }
}

Manager::~Manager() {
    devs_.clear();
    if (di_) static_cast<IDirectInput8W*>(di_)->Release();
    if (xinputDll_) FreeLibrary(xinputDll_);
}

void Manager::setWindow(HWND hwnd) {
    std::lock_guard<std::mutex> lk(m_);
    hwnd_ = hwnd;
    rescan_ = true;
}

void Manager::deviceChange() {
    std::lock_guard<std::mutex> lk(m_);
    rescan_ = true;
    lastXProbe_ = 0;
}

void Manager::scan() {
    rescan_ = false;
    if (!hwnd_) return;
    if (!di_) {
        void* p = nullptr;
        if (FAILED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, &p, nullptr)))
            return;
        di_ = p;
    }
    auto* di = static_cast<IDirectInput8W*>(di_);
    struct Found { GUID inst, prod; std::wstring name; };
    std::vector<Found> found;
    di->EnumDevices(DI8DEVCLASS_GAMECTRL, [](LPCDIDEVICEINSTANCEW d, LPVOID ctx) -> BOOL {
        static_cast<std::vector<Found>*>(ctx)->push_back({d->guidInstance, d->guidProduct, d->tszProductName});
        return DIENUM_CONTINUE;
    }, &found, DIEDFL_ATTACHEDONLY);
    std::set<DWORD> xi = xinputGetState_ ? xinputVidPids() : std::set<DWORD>();

    std::vector<std::unique_ptr<Dev>> keep;
    for (auto& d : devs_) if (d->xslot >= 0) keep.push_back(std::move(d));
    for (const Found& f : found) {
        if (xi.count(f.prod.Data1)) continue;
        std::string id = "di:" + guidStr(f.inst);
        auto old = std::find_if(devs_.begin(), devs_.end(), [&](auto& d) { return d && d->info.id == id; });
        if (old != devs_.end()) { keep.push_back(std::move(*old)); continue; }
        IDirectInputDevice8W* dev = nullptr;
        if (FAILED(di->CreateDevice(f.inst, &dev, nullptr))) continue;
        if (FAILED(dev->SetDataFormat(&c_dfDIJoystick2)) ||
            FAILED(dev->SetCooperativeLevel(hwnd_, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE))) { dev->Release(); continue; }
        DIPROPRANGE r{};
        r.diph.dwSize = sizeof r; r.diph.dwHeaderSize = sizeof r.diph;
        r.diph.dwHow = DIPH_DEVICE; r.lMin = -1000; r.lMax = 1000;
        dev->SetProperty(DIPROP_RANGE, &r.diph);
        auto d = std::make_unique<Dev>();
        d->di = dev;
        d->guid = f.inst;
        d->info.id = id;
        d->info.name = f.name;
        static const DWORD offs[kAxes] = {DIJOFS_X, DIJOFS_Y, DIJOFS_Z, DIJOFS_RX, DIJOFS_RY, DIJOFS_RZ,
                                          DIJOFS_SLIDER(0), DIJOFS_SLIDER(1)};
        for (int i = 0; i < kAxes; i++) {
            DIDEVICEOBJECTINSTANCEW o{};
            o.dwSize = sizeof o;
            d->axisPresent[i] = SUCCEEDED(dev->GetObjectInfo(&o, offs[i], DIPH_BYOFFSET));
            if (d->axisPresent[i]) d->info.axes = i + 1;
        }
        DIDEVCAPS caps{};
        caps.dwSize = sizeof caps;
        if (SUCCEEDED(dev->GetCapabilities(&caps))) {
            d->info.buttons = int(std::min<DWORD>(caps.dwButtons, kButtons));
            d->info.hats = int(std::min<DWORD>(caps.dwPOVs, kHats));
        }
        dev->Acquire();
        d->connected = true;
        keep.push_back(std::move(d));
    }
    devs_ = std::move(keep);
}

void Manager::poll() {
    std::lock_guard<std::mutex> lk(m_);
    if (rescan_) scan();
    DWORD now = GetTickCount();
    bool probe = !lastXProbe_ || now - lastXProbe_ >= 1500;
    if (probe) lastXProbe_ = now ? now : 1;
    auto getX = reinterpret_cast<XGetState>(xinputGetState_);
    for (auto& d : devs_) {
        State& s = d->st;
        if (d->xslot >= 0) {
            if (!getX || (!d->connected && !probe)) continue;
            XINPUT_STATE x{};
            d->connected = getX(DWORD(d->xslot), &x) == ERROR_SUCCESS;
            s = State();
            if (!d->connected) continue;
            const XINPUT_GAMEPAD& g = x.Gamepad;
            static const WORD bits[10] = {XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
                                          XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER,
                                          XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_LEFT_THUMB,
                                          XINPUT_GAMEPAD_RIGHT_THUMB};
            for (int i = 0; i < 10; i++) s.button[size_t(i)] = g.wButtons & bits[i];
            s.hat[0] = uint8_t((g.wButtons & XINPUT_GAMEPAD_DPAD_UP ? 1 : 0) | (g.wButtons & XINPUT_GAMEPAD_DPAD_RIGHT ? 2 : 0) |
                               (g.wButtons & XINPUT_GAMEPAD_DPAD_DOWN ? 4 : 0) | (g.wButtons & XINPUT_GAMEPAD_DPAD_LEFT ? 8 : 0));
            auto stick = [](SHORT v) { return std::clamp(float(v) / 32767.f, -1.f, 1.f); };
            s.axis[0] = stick(g.sThumbLX);
            s.axis[1] = -stick(g.sThumbLY);       // down = +, as on DirectInput
            s.axis[2] = float(g.bLeftTrigger) / 255.f;
            s.axis[3] = stick(g.sThumbRX);
            s.axis[4] = -stick(g.sThumbRY);
            s.axis[5] = float(g.bRightTrigger) / 255.f;
            continue;
        }
        if (!d->di) continue;
        DIJOYSTATE2 j{};
        d->di->Poll();
        HRESULT hr = d->di->GetDeviceState(sizeof j, &j);
        if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED) {
            d->di->Acquire();
            d->di->Poll();
            hr = d->di->GetDeviceState(sizeof j, &j);
        }
        if (FAILED(hr)) { d->connected = false; s = State(); rescan_ = true; continue; }
        d->connected = true;
        for (int i = 0; i < kButtons; i++) s.button[size_t(i)] = j.rgbButtons[i] & 0x80;
        const LONG ax[kAxes] = {j.lX, j.lY, j.lZ, j.lRx, j.lRy, j.lRz, j.rglSlider[0], j.rglSlider[1]};
        for (int i = 0; i < kAxes; i++) s.axis[size_t(i)] = d->axisPresent[i] ? std::clamp(float(ax[i]) / 1000.f, -1.f, 1.f) : 0.f;
        for (int i = 0; i < kHats; i++) {
            DWORD p = j.rgdwPOV[i];
            uint8_t h = 0;
            if (LOWORD(p) != 0xFFFF && p < 36000) {
                if (p >= 29250 || p <= 6750) h |= 1;
                if (p >= 2250 && p <= 15750) h |= 2;
                if (p >= 11250 && p <= 24750) h |= 4;
                if (p >= 20250 && p <= 33750) h |= 8;
            }
            s.hat[size_t(i)] = h;
        }
    }
}

std::vector<Info> Manager::list() {
    std::lock_guard<std::mutex> lk(m_);
    std::vector<Info> out;
    for (auto& d : devs_) if (d->connected) out.push_back(d->info);
    return out;
}

bool Manager::state(const std::string& id, State& out) {
    std::lock_guard<std::mutex> lk(m_);
    for (auto& d : devs_)
        if (d->info.id == id) {
            if (!d->connected) return false;
            out = d->st;
            return true;
        }
    return false;
}

int Manager::find(const std::string& id) {
    std::lock_guard<std::mutex> lk(m_);
    int n = 0;
    for (auto& d : devs_) {
        if (!d->connected) continue;
        if (d->info.id == id) return n;
        n++;
    }
    return -1;
}

} // namespace pads
