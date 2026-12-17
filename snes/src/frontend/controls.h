// User-configurable controls: which PC controller drives each player /
// accessory, and the keyboard keys and controller inputs bound to every
// button. Stored in snes.ini [controls].
#pragma once
#include <windows.h>

#include <bitset>
#include <cstdint>
#include <string>
#include <vector>

#include "gamepads.h"

namespace controls {

constexpr int kPlayers = 5;

enum class HostBtn : uint8_t { GunTrigger, GunCursor, GunTurbo, GunPause, GunStart, Gun2Trigger, Gun2Start, FastForward, Count };

// What an action does when held.
struct Effect {
    enum Kind : uint8_t { PadBit, Turbo, Btn } kind;
    uint8_t player = 0;          // PadBit / Turbo
    uint16_t bit = 0;            // button as in snes::Snes::pad
    HostBtn btn = HostBtn::Count;
};

struct ActionDef {
    const char* id;
    const wchar_t* name;
    Effect effect;
    std::vector<int> keys;               // default keys (virtual-key codes)
    std::vector<std::string> pad;        // default controller inputs (pads::inputCode)
};

struct GroupDef {
    const char* id;
    const wchar_t* name;
    const wchar_t* note;                 // shown above the list
    int autoPlayer;                      // "Automatic" controller = this player's (0-4)
    bool player;                         // a controller 1-5 group
    std::vector<ActionDef> actions;
};

const std::vector<GroupDef>& groups();

struct Binding {
    std::vector<int> keys;
    std::vector<pads::Input> pad;
};

struct Config {
    // Per group: "" automatic, "none", or a controller id; plus the name of
    // that controller (for showing it while unplugged).
    std::vector<std::string> device;
    std::vector<std::wstring> deviceName;
    std::vector<std::vector<Binding>> bind;    // [group][action]

    Config();                                   // defaults
    void resetGroup(size_t g);
    void load(const std::wstring& ini);
    void save(const std::wstring& ini) const;
};

// Controller (id) used by each group right now, "" if none. Players set to
// Automatic take the connected controllers not chosen explicitly, in order.
std::vector<std::string> resolveDevices(const Config& c, const std::vector<pads::Info>& connected);

struct Output {
    uint16_t pad[kPlayers] = {};
    std::bitset<size_t(HostBtn::Count)> btn;
};
// keys: virtual-key states (empty when keyboard bindings are off);
// frame: frame counter for turbo.
Output evaluate(const Config& c, pads::Manager& pm, const std::bitset<256>& keys, uint64_t frame);

std::wstring keyName(int vk);

// Modal controls window. Returns true (and updates cfg) on OK.
bool showDialog(HWND owner, Config& cfg, pads::Manager& pm);

} // namespace controls
