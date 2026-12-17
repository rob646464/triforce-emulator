// Famicom Disk System: RP2C33 RAM adapter + disk drive + FDS audio.
// The frontend reaches the drive controls with
//   if (auto* f = dynamic_cast<fast::FdsMapper*>(nes.mapper())) f->switchSide(1);
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "nes.h"

namespace fast {

// ---------------------------------------------------------------- disk images
namespace fdsdisk {
constexpr int kSideSize = 65500;        // .fds side size
constexpr int kLeadingGapBytes = 28300 / 8;  // typical leading gap (zero bits)
constexpr int kBlockGapBytes = 976 / 8;      // typical inter-block gap
// CRC-16/KERMIT as computed by the RP2C33 (start mark $80 included).
uint16_t crcUpdate(uint16_t crc, uint8_t byte);
// .fds side (gaps and CRCs omitted) -> on-disk byte stream: leading gap,
// then for every block: [gap] $80 <block> <crc lo> <crc hi>; the unused
// space of the side is kept as trailing zero bytes.
std::vector<uint8_t> toRaw(const std::vector<uint8_t>& side);
// On-disk byte stream -> 65500-byte .fds side. Returns false (and every block
// that could be decoded) if the stream is not a well-formed sequence of blocks.
bool fromRaw(const std::vector<uint8_t>& raw, std::vector<uint8_t>& side);
// True for a side saved by versions before 2026-12-15, which lost every file
// behind the first rewritten block: use the original side instead.
bool savedSideTruncated(const std::vector<uint8_t>& saved, const std::vector<uint8_t>& original);
} // namespace fdsdisk

// ---------------------------------------------------------------- audio
struct FdsAudio {
    void reset();
    void write(uint16_t addr, uint8_t v);       // $4040-$408A (caller checks $4023.1)
    bool read(uint16_t addr, uint8_t& v) const; // $4040-$407F, $4090-$4097
    void clock();                               // once per CPU cycle
    float output() const { return lp_; }        // filtered, in 2A03 mix units
    void haltForDisable();                      // $4023 bit 1 cleared

    uint8_t wave[64] = {};
    uint8_t modTable[32] = {};
    uint8_t r4080 = 0, r4084 = 0, r4089 = 0, r408A = 0;
    uint16_t pitch = 0, modPitch = 0;
    bool waveHalt = true, envHalt = false, modHalt = true, modForce = false;
    int volGain = 0, modGain = 0, volTimer = 0, modTimer = 0, envPrescaler = 0;
    uint32_t waveAcc = 0, modAcc = 0;
    int modCounter = 0;          // signed 7-bit, -64..63
    int div16 = 0, latchedVol = 0, outLevel = 0;
    float lp_ = 0;
private:
    void tickEnvelopes();
    void tickUnits();
    int wavePos() const { return int((waveAcc >> 18) & 63); }
};

// ---------------------------------------------------------------- RAM adapter
class FdsMapper : public Mapper {
public:
    FdsMapper(Nes& nes, common::Cart& cart);
    bool ppuFree() const override { return true; }
    void reset(bool hard) override;
    bool cpuRead(uint16_t addr, uint8_t& v) override;
    void cpuWrite(uint16_t addr, uint8_t v) override;
    void cpuCycle() override;
    uint8_t ppuRead(uint16_t addr) override;
    void ppuWrite(uint16_t addr, uint8_t v) override;
    bool irq() const override { return timerIrq_ || wdIrq_ || (xferFlag_ && (ctl() & 0x80)); }
    float audio() override { return audio_.output(); }
    // Modified disk image (all sides, .fds layout, no header) or null if unmodified.
    std::vector<uint8_t>* saveRam() override;

    // ---- drive controls
    int sideCount() const { return int(raw_.size()); }
    int currentSide() const { return inserted_ ? side_ : -1; }
    // eject/insert/switchSide are the user's hand on the drive: they turn
    // autoInsert off (set it again to resume automatic changes).
    void eject();
    void insert(int side);
    // Eject now and insert `side` after `delayCycles` CPU cycles (default ~1 s),
    // long enough for the BIOS/game to notice the disk change.
    void switchSide(int side, uint64_t delayCycles = 1789773);
    bool dirty() const;
    // The loaded image (disk image 0) in .fds layout without header.
    std::vector<uint8_t> exportImage() const { return exportDiskImage(0); }

    // ---- more disks. Any .fds image can be added at any time (copy tools'
    // destination disks, a game's second disk shipped as its own file);
    // its sides are appended to the side list, so insert()/switchSide()
    // reach every side of every disk. Returns the first new side index or
    // -1 (err set). Image 0 is the loaded game; only its writes go to
    // saveRam() - save the others with exportDiskImage().
    int addDiskImage(const common::Cart& fds, std::string* err);
    // An empty formatted disk (no files) with `sides` sides, as a copy
    // destination. Returns its first side index.
    int addBlankDisk(int sides = 2);
    int diskImageCount() const { return diskImages_; }
    int diskImageOfSide(int side) const { return side >= 0 && side < sideCount() ? diskOf_[size_t(side)] : -1; }
    bool diskImageDirty(int image) const;
    std::vector<uint8_t> exportDiskImage(int image) const;

    // DRAM refresh watchdog IRQ ($4023 bit 7). Documented on the nesdev wiki
    // from hardware research; can be turned off if a game misbehaves.
    bool emulateWatchdog = true;

    // Souseiki Fammy RAM unit attached (set automatically for its ROM-QD
    // loader disk; takes effect at the next hard reset).
    bool souseikiFammy = false;

    // Automatic disk changes (off by default; the frontend and mass_boot turn
    // it on). Two mechanisms:
    //  * when the BIOS enters its disk-header check ($E445, pointer to the
    //    10-byte disk ID in $00/$01, $FF = wildcard) the side whose header
    //    matches is inserted;
    //  * when the game polls $4032 in a tight loop for ~1 s with the motor
    //    off (a "set side B" prompt waiting for the disk to be ejected), the
    //    disk is ejected and the next side inserted ~0.5 s later.
    bool autoInsert = false;
    int autoInsertCount() const { return autoInserts_; }

    // ---- introspection (tests, debugger)
    const std::vector<uint8_t>& rawSide(int s) const { return raw_[s]; }
    int headPosition() const { return pos_; }
    bool scanning() const { return state_ == Drive::Scanning; }
    uint16_t timerCounter() const { return timerCounter_; }
    const FdsAudio& fdsAudio() const { return audio_; }

    // Drive timing (CPU cycles). Byte cells are 1792 master clocks (149 1/3 CPU cycles).
    static constexpr int kSpinUpCycles = 50000;
    static constexpr int kRewindCycles = 100000;

private:
    enum class Drive { Idle, SpinUp, Scanning, Rewinding };
    uint8_t ctl() const { return (io_ & 1) ? ctl_ : 0x06; }
    void byteCell();
    uint8_t peek(uint16_t a) const;
    void autoInsertById();
    bool fammyRead(uint16_t a, uint8_t& v);
    bool fammyWrite(uint16_t a, uint8_t v);
    std::vector<uint8_t> fammyPrg_, fammyChr_, fammyWork_;
    uint8_t fammyMode_ = 0; bool fammyHMirror_ = false;
    void doEject();
    void doInsert(int side);
    void doSwitch(int side, uint64_t delayCycles);
    bool wildcardDisk() const;
    // auto insert state
    bool autoDisabled_ = false;
    int autoInserts_ = 0;
    uint64_t pollCycle_ = 0;      // CPU cycles since the polling window started
    int pollReads_ = 0, pollWindows_ = 0;
    // Polling-triggered swaps since the program last read data from a disk:
    // a program that keeps asking for a disk change without ever reading
    // more than 4 KiB (copy tools waiting for the user's own disk) gets every side once,
    // then is left alone.
    int pollSwaps_ = 0, bytesSinceSwap_ = 0;

    std::vector<uint8_t> prgRam_, chrRam_;
    std::vector<std::vector<uint8_t>> raw_, orig_;   // on-disk streams; .fds sides as loaded
    std::vector<int> diskOf_;
    int diskImages_ = 1;
    std::vector<bool> dirty_;
    std::vector<uint8_t> save_;
    // registers
    uint16_t timerReload_ = 0, timerCounter_ = 0;
    bool timerRepeat_ = false, timerEnabled_ = false, timerIrq_ = false;
    uint8_t io_ = 0, ctl_ = 0x06, ext_ = 0, writeData_ = 0, readData_ = 0;
    bool xferFlag_ = false, crcError_ = false, endOfHead_ = true;
    // DRAM refresh watchdog
    int refresh_ = 0, wdTimer_ = 4095; bool wdIrq_ = false, prgRamAccess_ = false;
    // drive
    bool inserted_ = true; int side_ = 0;
    int pendingSide_ = -1; uint64_t insertCountdown_ = 0;
    Drive state_ = Drive::Idle; int driveCount_ = 0;
    int pos_ = 0; int cellClock_ = 0;
    bool gapEnded_ = false;
    uint16_t crc_ = 0;
    FdsAudio audio_;
};

} // namespace fast
