// NES / Famicom input peripherals beyond the standard pad and Zapper.
//
// Model: an InputBus owns every peripheral attached to the console (front
// ports, Famicom expansion port, Famicom hardwired pads) and installs one
// InputDevice per controller port into the Nes. Each peripheral sees
//   * OUT0-OUT2 ($4016 write bits 0-2, as latched on the 2A03 pins),
//   * the /OE rising edge of each port ($4016 = port 0, $4017 = port 1),
//   * and drives any of D0-D4 of either port (wired-OR, 1 = high on the bus).
// Host input (keyboard, mouse, game pads) is handed over once per frame as a
// HostInput; the PC-side layouts are documented in docs next to the frontend
// (see inputHelpText()).
//
// References: nesdev wiki "Input devices" and the per-device pages.
#pragma once
#include <array>
#include <bitset>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "input.h"
#include "nes.h"

namespace fast {

// ---------------------------------------------------------------- host side
// Keys are Windows virtual-key codes (the frontend passes GetAsyncKeyState
// results through unchanged; tests use the same numbers).
namespace vk {
enum : uint8_t {
    Back = 0x08, Tab = 0x09, Return = 0x0D, Shift = 0x10, Control = 0x11, Menu = 0x12, Pause = 0x13,
    Capital = 0x14, Escape = 0x1B, Space = 0x20, Prior = 0x21, Next = 0x22, End = 0x23, Home = 0x24,
    Left = 0x25, Up = 0x26, Right = 0x27, Down = 0x28, Insert = 0x2D, Delete = 0x2E,
    Numpad0 = 0x60, Multiply = 0x6A, Add = 0x6B, Subtract = 0x6D, Decimal = 0x6E, Divide = 0x6F,
    F1 = 0x70, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    NumLock = 0x90, LShift = 0xA0, RShift = 0xA1, LControl = 0xA2, RControl = 0xA3, LMenu = 0xA4, RMenu = 0xA5,
    Oem1 = 0xBA /* ;: */, OemPlus = 0xBB /* =+ */, OemComma = 0xBC, OemMinus = 0xBD, OemPeriod = 0xBE,
    Oem2 = 0xBF /* /? */, Oem3 = 0xC0 /* `~ */, Oem4 = 0xDB /* [{ */, Oem5 = 0xDC /* \| */, Oem6 = 0xDD /* ]} */,
    Oem7 = 0xDE /* '" */, Oem102 = 0xE2 /* ISO <> */,
};
}

// Accessory buttons. The frontend maps PC keys / game-pad inputs onto these
// (user-configurable); applyClassicLayout() gives the fixed layout of
// inputHelpText() for tools and tests.
enum class HostBtn : uint8_t {
    PowerPad1, PowerPad12 = PowerPad1 + 11,   // mat grid as the player sees it, row-major
    ZapperTrigger,                            // in addition to the left mouse button
    ArkanoidFire, ArkanoidLeft, ArkanoidRight,          // knob 1 (also the mouse)
    Arkanoid2Fire, Arkanoid2Left, Arkanoid2Right,       // second Vaus (Arkanoid II)
    BoxLeftHook, BoxMoveRight, BoxMoveLeft, BoxRightHook,   // sensor group 0
    BoxLeftJab, BoxBody, BoxRightJab, BoxStraight,          // sensor group 1
    PartyTap1, PartyTap6 = PartyTap1 + 5,
    MahjongA, MahjongN = MahjongA + 13,       // tiles A-N
    MahjongRon, MahjongRiichi, MahjongChii, MahjongPon, MahjongKan, MahjongStart, MahjongSelect,
    RiderTurbo, RiderFast, RiderSlow, RiderBrake, RiderWheelie, RiderSteerLeft, RiderSteerRight,
    RiderTiltLeft, RiderTiltRight, RiderGear, RiderStart, RiderSelect,
    PachinkoFull,                             // dial at full strength (else the mouse)
    OekaClick,                                // pen click (also the right mouse button)
    Count
};

// Standard pad bits: 0 A, 1 B, 2 Select, 3 Start, 4 Up, 5 Down, 6 Left, 7 Right.
struct HostInput {
    std::array<uint8_t, 4> pad{};      // virtual pads 1-4 (keyboard / game pads)
    std::bitset<256> keys;             // virtual-key states (device keys, Famicom keyboard)
    // Mouse: absolute position in NES pixels (0-255, 0-239) while over the
    // picture, buttons, and relative motion (mickeys) since the last frame.
    int mouseX = 0, mouseY = 0;
    bool mouseOn = false, mouseL = false, mouseR = false;
    int mouseDx = 0, mouseDy = 0;
    bool mic = false;                  // Famicom controller 2 microphone
    std::bitset<size_t(HostBtn::Count)> btn;   // accessory buttons
    bool key(int k) const { return keys[size_t(k) & 255]; }
    bool b(HostBtn x) const { return btn[size_t(x)]; }
    void set(HostBtn x, bool v = true) { btn[size_t(x)] = v; }
};

// Sets btn (and mic) from keys/pads with the fixed layout of inputHelpText()
// (ORed into what is already set).
void applyClassicLayout(HostInput& h);

// ---------------------------------------------------------------- device ids
// Devices plugged into a front controller port (NES ports; AV Famicom ports).
enum class PortDev : uint8_t {
    None, Pad, Zapper, PowerPadA, PowerPadB, ArkanoidNes, Count
};
// Devices on the Famicom 15-pin expansion port (also the NES Four Score,
// which replaces both front ports).
enum class ExpDev : uint8_t {
    None,
    FourScore,          // NES Four Score / Satellite: 4 pads on $4016/$4017 D0
    FamicomPads,        // "simple" adapter: pads 3/4 on $4016/$4017 D1
    Hori4P,             // Hori 4 Players Adapter, 4-player mode (signatures on D1)
    FamilyKeyboard,     // HVC-007 Family BASIC keyboard
    SuborKeyboard,      // Subor keyboard (13 rows)
    FamilyTrainerA, FamilyTrainerB,   // Family Trainer / Pokkun Moguraa mat
    ArkanoidFc,         // Famicom Vaus
    ArkanoidFc2,        // two Famicom Vaus (Arkanoid II)
    OekaKids,           // Oeka Kids tablet
    FamicomZapper,      // Famicom light gun ($4017 D3/D4)
    BandaiHyperShot,
    KonamiHyperShot,
    ExcitingBoxing,
    TopRider,
    Pachinko,           // Coconuts Japan pachinko controller
    Mahjong,            // Jissen Mahjong controller
    PartyTap,
    HoriTrack,
    TurboFile,          // ASCII Turbo File (save storage)
    BattleBox,          // IGS Battle Box (save storage)
    BarcodeBattler,     // Barcode Battler II interface
    Count
};

struct InputConfig {
    PortDev port[2] = {PortDev::Pad, PortDev::Pad};
    ExpDev exp = ExpDev::None;
    bool dataRecorder = false;     // Family BASIC Data Recorder on the expansion port
    bool famicom = false;          // hardwired pads (controller 2 has a mic, no Select/Start)
    bool operator==(const InputConfig&) const = default;
};

const char* portDevName(PortDev d);        // human-readable
const char* expDevName(ExpDev d);
const char* portDevId(PortDev d);          // short id for ini files / command lines
const char* expDevId(ExpDev d);
bool parsePortDev(const std::string& id, PortDev& out);
bool parseExpDev(const std::string& id, ExpDev& out);

// Default devices for a game: the NES 2.0 "default expansion device" byte
// (header byte 15) first, then a built-in title list (substring match on the
// No-Intro file name), else two pads. `how` (optional) says which rule hit.
// `famicom` selects the Famicom flavour where a device exists in both.
InputConfig defaultInputFor(const uint8_t header[16], bool nes20, const std::string& fileName, bool famicom,
                            std::string* how = nullptr);
InputConfig inputForNes2Device(int dev, bool famicom, bool* known = nullptr);

// ---------------------------------------------------------------- peripherals
class Peripheral {
public:
    virtual ~Peripheral() = default;
    virtual void out(uint8_t o) { (void)o; }               // OUT0-2 changed
    virtual void clock(int port) { (void)port; }            // /OE rising edge
    virtual uint8_t read(int port) { (void)port; return 0; }// D0-D4 driven high
    virtual void host(const HostInput& h) { (void)h; }      // once per frame
};

// Family BASIC Data Recorder. OUT0 is the 1-bit tape output, $4016 D1 the
// 1-bit tape input; OUT2 = 0 forces the input to 0. Tapes are WAV files
// (any rate, 8/16-bit, mono or stereo on load; saved as 8-bit mono 32 kHz),
// thresholded at the midpoint on playback.
class DataRecorder : public Peripheral {
public:
    explicit DataRecorder(Nes& nes) : nes_(nes) {}
    enum class State { Stopped, Playing, Recording };
    // Tape image: one sample per entry (0 = low, 1 = high) at rate().
    bool loadWav(const std::vector<uint8_t>& file, std::string* err);
    std::vector<uint8_t> saveWav() const;
    void insertBlank() { tape_.clear(); }
    void play();              // from the start of the tape
    void record();            // replaces the tape contents
    void stop();
    State state() const { return state_; }
    double lengthSeconds() const { return double(tape_.size()) / kRate; }
    double positionSeconds() const;
    const std::vector<uint8_t>& tape() const { return tape_; }
    static constexpr int kRate = 32000;

    void out(uint8_t o) override;
    uint8_t read(int port) override;

private:
    void catchUp();           // extend the recording up to the current cycle
    Nes& nes_;
    State state_ = State::Stopped;
    std::vector<uint8_t> tape_;
    uint64_t start_ = 0;      // CPU cycle where play/record started
    uint8_t out_ = 0;
};

// ASCII Turbo File / Turbo File II (8 KiB per bank, 4 banks selected by a
// switch). OUT0 = data, OUT1 = /reset (0 resets the address), OUT2 = clock:
// the bit at the current address is written on the clock's falling edge and
// the address advances. $4017 D2 returns the bit at the current address.
class TurboFile : public Peripheral {
public:
    TurboFile() : data_(kSize, 0) {}
    static constexpr size_t kBank = 0x2000, kSize = 4 * kBank;
    std::vector<uint8_t>& data() { return data_; }
    void setBank(int b) { bank_ = b & 3; }
    int bank() const { return bank_; }
    bool dirty() const { return dirty_; }
    void clearDirty() { dirty_ = false; }
    void out(uint8_t o) override;
    uint8_t read(int port) override;
private:
    std::vector<uint8_t> data_;
    int bank_ = 0;
    uint32_t pos_ = 0;        // bit address within the bank
    uint8_t last_ = 0;
    bool dirty_ = false;
};

// IGS Battle Box: two TC89102 serial EEPROMs (128 x 16 bits each). OUT0 is
// the clock; every $4017 read toggles the W line ($4017 D4, the data sent on
// the next clock); $4017 D3 is the inverted EEPROM output; a read while OUT0
// is high switches chips.
class BattleBox : public Peripheral {
public:
    BattleBox() : data_(512, 0xFF) {}
    std::vector<uint8_t>& data() { return data_; }   // 2 x 128 words, little endian
    bool dirty() const { return dirty_; }
    void clearDirty() { dirty_ = false; }
    void out(uint8_t o) override;
    uint8_t read(int port) override;
private:
    uint16_t word(int a) const { return uint16_t(data_[size_t(a) * 2] | data_[size_t(a) * 2 + 1] << 8); }
    std::vector<uint8_t> data_;
    uint8_t last_ = 0, w_ = 0, chip_ = 0, addr_ = 0, bitPos_ = 0;
    uint16_t in_ = 0;
    bool writeEnabled_ = false, isRead_ = false, isWrite_ = false, dirty_ = false;
};

// Barcode Battler II: a scanned code is sent once as 20 bytes of 1200-baud
// serial on $4017 D2 (start bit 1, 8 inverted data bits LSB first, stop 0).
class BarcodeBattler : public Peripheral {
public:
    explicit BarcodeBattler(Nes& nes) : nes_(nes) {}
    // Digits only; 8 or 13 digits (shorter codes are zero-padded to 8 or 13).
    bool scan(const std::string& digits);
    uint8_t read(int port) override;
private:
    Nes& nes_;
    std::vector<uint8_t> bits_;
    uint64_t start_ = 0;
};

// ---------------------------------------------------------------- the bus
class InputBus {
public:
    explicit InputBus(Nes& nes);
    ~InputBus();
    // (Re)builds the peripherals and installs both port devices into the Nes.
    // Persistent storage (tape, Turbo File, Battle Box) survives reconfiguration.
    void configure(const InputConfig& c);
    const InputConfig& config() const { return cfg_; }
    void setHost(const HostInput& h);       // call once per frame before runFrame()
    const HostInput& hostInput() const { return host_; }

    DataRecorder& tape() { return *tape_; }
    TurboFile& turboFile() { return *turbo_; }
    BattleBox& battleBox() { return *battle_; }
    BarcodeBattler* barcode() { return barcode_.get(); }   // non-null when attached
    Zapper* zapper(int i);        // light guns in attachment order (for tests)

    // Called by the port devices.
    void out(uint8_t o);
    void clock(int port);
    uint8_t read(int port);

private:
    Nes& nes_;
    InputConfig cfg_;
    HostInput host_;
    std::vector<std::unique_ptr<Peripheral>> devs_;
    std::vector<Zapper*> zappers_;
    std::unique_ptr<DataRecorder> tape_;
    std::unique_ptr<TurboFile> turbo_;
    std::unique_ptr<BattleBox> battle_;
    std::unique_ptr<BarcodeBattler> barcode_;
    bool tapeOn_ = false, turboOn_ = false, battleOn_ = false;
    uint8_t out_ = 0;
};

// Text describing the PC keyboard/mouse layout of every device (for a help box).
const char* inputHelpText();

} // namespace fast
