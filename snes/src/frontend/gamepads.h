// PC game controllers: XInput pads (Xbox and compatibles) and every other
// DirectInput game controller, found automatically and re-scanned when
// devices are plugged in or removed. Thread-safe: the emulation thread polls,
// the controls window reads.
#pragma once
#include <windows.h>

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace pads {

constexpr int kButtons = 32, kAxes = 8, kHats = 4;

// One controller's state. Axes are -1..1 (triggers 0..1 on XInput); hats
// hold a bit mask 1 up, 2 right, 4 down, 8 left.
struct State {
    std::array<bool, kButtons> button{};
    std::array<float, kAxes> axis{};
    std::array<uint8_t, kHats> hat{};
};

struct Info {
    std::string id;       // stable id ("xinput:0", "di:<instance guid>")
    std::wstring name;    // product name
    bool xinput = false;
    int buttons = 0, axes = 0, hats = 0;
};

// A controller input: button n, axis n towards + or -, or hat n direction.
struct Input {
    enum Kind : uint8_t { None, Button, AxisPos, AxisNeg, Hat };
    Kind kind = None;
    uint8_t index = 0;
    uint8_t dir = 0;      // hat direction bit (1 up, 2 right, 4 down, 8 left)
    bool operator==(const Input&) const = default;
};

std::wstring inputName(const Input& in, bool xinput);   // "A", "Left stick right", "Button 3", "Hat up"...
std::string inputCode(const Input& in);                 // "b3", "a1+", "a0-", "h0u"
bool parseInputCode(const std::string& s, Input& out);
bool pressed(const State& s, const Input& in);          // axes count past 50%

class Manager {
public:
    Manager();
    ~Manager();
    void setWindow(HWND hwnd);
    void deviceChange();              // call on WM_DEVICECHANGE
    void poll();                      // refresh states (and re-scan when due)
    // Snapshot of the connected controllers, in automatic-assignment order.
    std::vector<Info> list();
    bool state(const std::string& id, State& out);
    // Index (in list()) of the controller with this id, or -1.
    int find(const std::string& id);

private:
    struct Dev;
    void scan();
    std::mutex m_;
    HWND hwnd_ = nullptr;
    std::vector<std::unique_ptr<Dev>> devs_;
    bool rescan_ = true;
    DWORD lastXProbe_ = 0;
    void* di_ = nullptr;              // IDirectInput8W*
    HMODULE xinputDll_ = nullptr;
    void* xinputGetState_ = nullptr;
    void* xinputGetCaps_ = nullptr;
};

} // namespace pads
