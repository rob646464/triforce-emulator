// Famicom Disk System (mapper 20). Reference: nesdev wiki "Family Computer
// Disk System", "FDS disk format", "FDS audio".
#include "fds.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "mappers.h"

namespace fast {

// ======================================================================
// Disk image conversion
// ======================================================================
namespace fdsdisk {

uint16_t crcUpdate(uint16_t crc, uint8_t byte) {
    // CRC-16/KERMIT: reflected polynomial $1021 (=$8408), init 0, LSB first.
    crc ^= byte;
    for (int i = 0; i < 8; i++) crc = (crc & 1) ? uint16_t((crc >> 1) ^ 0x8408) : uint16_t(crc >> 1);
    return crc;
}

// Size of the block starting at p (without CRC), or 0 if not a valid block.
static size_t blockSize(const uint8_t* p, size_t avail, int& lastFileSize) {
    if (avail == 0) return 0;
    switch (p[0]) {
    case 1: return avail >= 56 ? 56 : 0;
    case 2: return avail >= 2 ? 2 : 0;
    case 3:
        if (avail < 16) return 0;
        lastFileSize = p[13] | (p[14] << 8);
        return 16;
    case 4:
        if (lastFileSize < 0 || avail < size_t(lastFileSize) + 1) return 0;
        return size_t(lastFileSize) + 1;
    default: return 0;
    }
}

std::vector<uint8_t> toRaw(const std::vector<uint8_t>& side) {
    std::vector<uint8_t> raw(kLeadingGapBytes, 0);
    size_t pos = 0;
    int lastFile = -1;
    bool first = true;
    while (pos < side.size()) {
        int lf = lastFile;
        size_t n = blockSize(side.data() + pos, side.size() - pos, lf);
        if (!n) break;
        if (first ? side[pos] != 1 : side[pos] == 1) break;
        if (side[pos] == 4 && lastFile < 0) break;
        lastFile = side[pos] == 4 ? -1 : lf;
        if (!first) raw.insert(raw.end(), kBlockGapBytes, 0);
        first = false;
        uint16_t crc = crcUpdate(0, 0x80);
        raw.push_back(0x80);
        for (size_t i = 0; i < n; i++) { raw.push_back(side[pos + i]); crc = crcUpdate(crc, side[pos + i]); }
        raw.push_back(uint8_t(crc));
        raw.push_back(uint8_t(crc >> 8));
        pos += n;
    }
    // Non-standard data after the last valid block (copy-protection or
    // custom-loader data such as Hokusai's $7F block) was physically on the
    // disk after a gap and a start mark: keep it as one more block (no CRC is
    // known for it, so none is added; fromRaw() restores it unchanged).
    size_t last = side.size();
    while (last > pos && side[last - 1] == 0) last--;
    if (last > pos) {
        if (!first) raw.insert(raw.end(), kBlockGapBytes, 0);
        raw.push_back(0x80);
        raw.insert(raw.end(), side.begin() + long(pos), side.begin() + long(last));
        pos = last;
    }
    // Keep the free space of the side, plus room for the inter-block gaps a
    // game would need when appending files.
    size_t freeSpace = side.size() > pos ? side.size() - pos : 0;
    raw.insert(raw.end(), freeSpace + kBlockGapBytes * 8, 0);
    return raw;
}

// Length of the block whose start mark is at raw[i] if it is complete and its
// CRC is right, else 0.
static size_t goodBlockAt(const std::vector<uint8_t>& raw, size_t i, int lastFileSize) {
    if (i + 1 >= raw.size() || raw[i] != 0x80) return 0;
    size_t n = blockSize(raw.data() + i + 1, raw.size() - i - 1, lastFileSize);
    if (!n || i + 1 + n + 2 > raw.size()) return 0;
    uint16_t crc = 0;
    for (size_t k = 0; k < 1 + n + 2; k++) crc = crcUpdate(crc, raw[i + k]);
    return crc == 0 ? n : 0;
}

bool fromRaw(const std::vector<uint8_t>& raw, std::vector<uint8_t>& side) {
    side.assign(kSideSize, 0);
    size_t i = 0, o = 0;
    int lastFile = -1;
    bool clean = true;
    for (;;) {
        while (i < raw.size() && raw[i] == 0) i++;
        if (i >= raw.size()) return clean;
        int lf = lastFile;
        size_t n = raw[i] == 0x80 ? blockSize(raw.data() + i + 1, raw.size() - i - 1, lf) : 0;
        const uint8_t type = n ? raw[i + 1] : 0;
        if (type == 4 && lastFile < 0) n = 0;      // file data without a header
        if (n && (o + n > side.size() || i + 1 + n + 2 > raw.size())) return false;
        const bool good = n && goodBlockAt(raw, i, lastFile);
        if (good) {
            std::copy(raw.begin() + long(i + 1), raw.begin() + long(i + 1 + n), side.begin() + long(o));
            o += n;
            i += 1 + n + 2;
            lastFile = type == 4 ? -1 : lf;
            continue;
        }
        // Not a good block: leftovers of an overwritten block, or a write that
        // was cut short. Look for the next good block after a gap, so that the
        // files behind the damage are kept.
        size_t next = i + 1;
        for (int zeros = 0; next < raw.size(); next++) {
            if (zeros >= 8 && raw[next] == 0x80) {
                const uint8_t t = next + 1 < raw.size() ? raw[next + 1] : 0;
                if ((t == 3 || (t == 4 && lastFile >= 0)) && goodBlockAt(raw, next, lastFile)) break;
            }
            zeros = raw[next] ? 0 : zeros + 1;
        }
        if (next < raw.size()) {
            clean = false;
            if (lastFile >= 0 && raw[next + 1] == 3) {
                // The data block of the last header is damaged: keep what is
                // there, the .fds layout needs all of it.
                const size_t len = size_t(lastFile) + 1;
                if (o + len > side.size()) return false;
                side[o] = 4;
                if (type == 4) std::copy(raw.begin() + long(i + 2), raw.begin() + long(i + 1 + n), side.begin() + long(o + 1));
                o += len;
                lastFile = -1;
            }
            i = next;
            continue;
        }
        // Nothing decodable follows. A start mark followed by something that is
        // not a block is non-standard data kept by toRaw(): copied back as is.
        size_t end = raw.size();
        while (end > i + 1 && raw[end - 1] == 0) end--;
        if (raw[i] == 0x80 && !n && end > i + 1 && o + (end - i - 1) <= side.size()) {
            std::copy(raw.begin() + long(i + 1), raw.begin() + long(end), side.begin() + long(o));
            return clean;
        }
        if (n) std::copy(raw.begin() + long(i + 1), raw.begin() + long(i + 1 + n), side.begin() + long(o));
        return false;
    }
}

static int countFiles(const std::vector<uint8_t>& side) {
    size_t pos = 0;
    int lastFile = -1, files = 0;
    while (pos < side.size()) {
        const uint8_t type = side[pos];
        if ((pos == 0) != (type == 1) || (type == 4 && lastFile < 0)) break;
        size_t n = blockSize(side.data() + pos, side.size() - pos, lastFile);
        if (!n) break;
        if (type == 4) { files++; lastFile = -1; }
        pos += n;
    }
    return files;
}

bool savedSideTruncated(const std::vector<uint8_t>& saved, const std::vector<uint8_t>& original) {
    if (saved.size() < 58 || original.size() < 58 || original[0] != 1 || original[56] != 2) return false;
    if (saved[0] != 1 || saved[56] != 2) return false;
    // Fewer files than both its own file count and the original disk has.
    return countFiles(saved) < std::min<int>(saved[57], countFiles(original));
}

} // namespace fdsdisk

// ======================================================================
// FDS audio
// ======================================================================
static constexpr float kFdsScale = 2.4f * 0.14937f / (63.0f * 32.0f);

void FdsAudio::reset() { *this = FdsAudio{}; }

void FdsAudio::haltForDisable() {
    // While sound I/O is disabled the generator is held in reset.
    volGain = 0; waveAcc = 0; modCounter = 0;
}

void FdsAudio::write(uint16_t a, uint8_t v) {
    if (a < 0x4080) {
        if (r4089 & 0x80) wave[a & 63] = v & 63;
        return;
    }
    switch (a) {
    case 0x4080:
        r4080 = v; volTimer = 0;
        if (v & 0x80) volGain = v & 0x3F;
        break;
    case 0x4082: pitch = uint16_t((pitch & 0xF00) | v); break;
    case 0x4083:
        pitch = uint16_t((pitch & 0x0FF) | ((v & 15) << 8));
        waveHalt = v & 0x80;
        envHalt = v & 0x40;
        if (waveHalt) waveAcc = 0;
        if (envHalt) { volTimer = 0; modTimer = 0; }
        break;
    case 0x4084:
        r4084 = v; modTimer = 0;
        if (v & 0x80) modGain = v & 0x3F;
        break;
    case 0x4085: modCounter = (v & 0x40) ? int(v & 0x7F) - 128 : int(v & 0x3F); break;
    case 0x4086: modPitch = uint16_t((modPitch & 0xF00) | v); break;
    case 0x4087:
        modPitch = uint16_t((modPitch & 0x0FF) | ((v & 15) << 8));
        modHalt = v & 0x80;
        modForce = v & 0x40;
        if (modHalt) modAcc &= ~0x1FFFu;
        break;
    case 0x4088:
        if (modHalt) {
            modTable[(modAcc >> 13) & 31] = v & 7;
            modAcc = (modAcc + 0x2000) & 0x3FFFF;
        }
        break;
    case 0x4089: r4089 = v; break;
    case 0x408A: r408A = v; break;
    }
}

bool FdsAudio::read(uint16_t a, uint8_t& v) const {
    if (a >= 0x4040 && a < 0x4080) {
        v = uint8_t((v & 0xC0) | ((r4089 & 0x80) ? wave[a & 63] : wave[wavePos()]));
        return true;
    }
    switch (a) {
    case 0x4090: v = uint8_t((v & 0xC0) | (volGain & 0x3F)); return true;
    case 0x4091: v = uint8_t(waveAcc >> 12); return true;
    case 0x4092: v = uint8_t((v & 0xC0) | (modGain & 0x3F)); return true;
    case 0x4093: v = uint8_t((v & 0x80) | ((modAcc >> 5) & 0x7F)); return true;
    case 0x4097: v = uint8_t((v & 0x80) | (modCounter & 0x7F)); return true;
    }
    return false;
}

void FdsAudio::tickEnvelopes() {
    if (envHalt || waveHalt || r408A == 0) return;
    if (++envPrescaler < 8 * (r408A + 1)) return;
    envPrescaler = 0;
    auto env = [](uint8_t reg, int& gain, int& timer) {
        if (reg & 0x80) return;
        if (++timer < (reg & 0x3F) + 1) return;
        timer = 0;
        if (reg & 0x40) { if (gain < 32) gain++; }
        else if (gain > 0) gain--;
    };
    env(r4080, volGain, volTimer);
    env(r4084, modGain, modTimer);
}

void FdsAudio::tickUnits() {
    // Mod unit: 18-bit accumulator, table address in bits 13-17 (bit 12 is the
    // ghost bit, so each entry is applied twice).
    if (!modHalt) {
        uint32_t old = modAcc;
        bool step = modForce;
        if (modPitch) {
            if ((old & 0xFFF) + modPitch > 0xFFF) step = true;
            modAcc = (modAcc + modPitch) & 0x3FFFF;
        }
        if (step) {
            static const int adj[8] = {0, 1, 2, 4, 0, -4, -2, -1};
            int e = modTable[(old >> 13) & 31];
            if (e == 4) modCounter = 0;
            else {
                modCounter += adj[e];
                modCounter = ((modCounter + 64) & 127) - 64;
            }
        }
    }
    if (!waveHalt) {
        int temp = modCounter * modGain;
        if ((temp & 0x0F) && !(temp & 0x800)) temp += 0x20;
        temp += 0x400;
        temp = (temp >> 4) & 0xFF;
        uint32_t wp = (uint32_t(pitch) * uint32_t(temp)) & 0xFFFFF;
        waveAcc = (waveAcc + wp) & 0xFFFFFF;
    }
    if (wavePos() == 0) latchedVol = std::min(volGain, 32);
}

void FdsAudio::clock() {
    tickEnvelopes();
    if (++div16 >= 16) { div16 = 0; tickUnits(); }
    if (!(r4089 & 0x80)) {
        static const int mulNum[4] = {30, 20, 15, 12};   // 1, 2/3, 2/4, 2/5 of 30
        outLevel = wave[wavePos()] * latchedVol * mulNum[r4089 & 3];
    }
    // 1-pole low-pass, fc ~ 2 kHz, at the CPU rate.
    const float a = 0.0070f;
    lp_ += a * (float(outLevel) * (kFdsScale / 30.0f) - lp_);
}

// ======================================================================
// RAM adapter
// ======================================================================
FdsMapper::FdsMapper(Nes& nes, common::Cart& cart) : Mapper(nes, cart) {
    prgRam_.assign(32768, 0);
    chrRam_.assign(8192, 0);
    for (auto& s : cart_.fdsSides) { raw_.push_back(fdsdisk::toRaw(s)); orig_.push_back(s); diskOf_.push_back(0); }
    dirty_.assign(raw_.size(), false);
    // Disks made for the Souseiki Fammy RAM unit (its ROM-QD loader) need
    // the unit attached.
    if (!orig_.empty() && common::crc32Of(orig_[0].data(), orig_[0].size()) == 0xE5C1395Au) souseikiFammy = true;
    reset(true);
}

void FdsMapper::reset(bool hard) {
    if (!hard) return;      // the RAM adapter has no reset input
    fammyMode_ = 0; fammyHMirror_ = false;
    if (souseikiFammy) { fammyPrg_.assign(32768, 0); fammyChr_.assign(8192, 0); fammyWork_.assign(8192, 0); }
    timerReload_ = timerCounter_ = 0;
    timerRepeat_ = timerEnabled_ = timerIrq_ = false;
    io_ = 0; ctl_ = 0x06; ext_ = 0; writeData_ = readData_ = 0;
    xferFlag_ = crcError_ = false; endOfHead_ = true;
    refresh_ = 0; wdTimer_ = 4095; wdIrq_ = false;
    state_ = Drive::Idle; pos_ = 0; cellClock_ = 0; gapEnded_ = false; crc_ = 0;
    audio_.reset();
}

void FdsMapper::eject() { autoInsert = false; doEject(); }
void FdsMapper::insert(int side) { autoInsert = false; doInsert(side); }
void FdsMapper::switchSide(int side, uint64_t delayCycles) { autoInsert = false; doSwitch(side, delayCycles); }

void FdsMapper::doEject() {
    inserted_ = false;
    pendingSide_ = -1;
    if (state_ == Drive::Scanning || state_ == Drive::SpinUp) state_ = Drive::Idle;
}

void FdsMapper::doInsert(int side) {
    if (side < 0 || side >= sideCount()) return;
    side_ = side;
    inserted_ = true;
    pendingSide_ = -1;
    state_ = Drive::Idle;
    pos_ = 0;
}

void FdsMapper::doSwitch(int side, uint64_t delayCycles) {
    doEject();
    pendingSide_ = side;
    insertCountdown_ = std::max<uint64_t>(1, delayCycles);
}

bool FdsMapper::dirty() const { return diskImageDirty(0); }

bool FdsMapper::diskImageDirty(int image) const {
    for (size_t s = 0; s < raw_.size(); s++)
        if (diskOf_[s] == image && dirty_[s]) return true;
    return false;
}

std::vector<uint8_t> FdsMapper::exportDiskImage(int image) const {
    std::vector<uint8_t> out;
    for (size_t s = 0; s < raw_.size(); s++) {
        if (diskOf_[s] != image) continue;
        std::vector<uint8_t> side;
        if (!dirty_[s]) side = orig_[s];
        else fdsdisk::fromRaw(raw_[s], side);   // partial decode keeps every complete block
        side.resize(fdsdisk::kSideSize, 0);
        out.insert(out.end(), side.begin(), side.end());
    }
    return out;
}

int FdsMapper::addDiskImage(const common::Cart& fds, std::string* err) {
    if (!fds.isFds || fds.fdsSides.empty()) { if (err) *err = "not a Famicom Disk System image"; return -1; }
    int first = sideCount();
    for (const auto& s : fds.fdsSides) { raw_.push_back(fdsdisk::toRaw(s)); orig_.push_back(s); diskOf_.push_back(diskImages_); dirty_.push_back(false); }
    diskImages_++;
    return first;
}

int FdsMapper::addBlankDisk(int sides) {
    // A disk as a user would have it to copy onto: formatted, no files (a
    // never-formatted side has no start marks at all and the BIOS would wait
    // forever for one). Disk info: wildcard-free generic ID "BLK", side n.
    int first = sideCount();
    for (int i = 0; i < std::max(1, sides); i++) {
        std::vector<uint8_t> side(fdsdisk::kSideSize, 0);
        static const char kHvc[] = "*NINTENDO-HVC*";
        side[0] = 1;
        std::memcpy(&side[1], kHvc, 14);
        side[15] = 0x00;                                   // maker
        side[16] = 'B'; side[17] = 'L'; side[18] = 'K'; side[19] = ' ';
        side[20] = 0;                                      // version
        side[21] = uint8_t(i & 1);                         // side
        side[22] = uint8_t(i >> 1);                        // disk number
        side[56] = 2; side[57] = 0;                        // file amount: 0
        raw_.push_back(fdsdisk::toRaw(side));
        orig_.push_back(side);
        diskOf_.push_back(diskImages_);
        dirty_.push_back(false);
    }
    diskImages_++;
    return first;
}

std::vector<uint8_t>* FdsMapper::saveRam() {
    if (!dirty()) return nullptr;
    save_ = exportImage();
    return &save_;
}

uint8_t FdsMapper::peek(uint16_t a) const {
    if (a < 0x2000) return nes_.ram()[a & 0x7FF];
    if (a >= 0x6000 && a < 0xE000) return prgRam_[a - 0x6000];
    if (a >= 0xE000 && nes_.fdsBios().size() >= 8192) return nes_.fdsBios()[a & 0x1FFF];
    return 0;
}

// Disks whose maker code and game name are $FF wildcards are development or
// copy-tool disks, not games asking for their other side: a polling-triggered
// swap would only make the tool copy one side of the disk onto the other.
bool FdsMapper::wildcardDisk() const {
    const auto& s = orig_[size_t(side_)];
    if (s.size() < 25 || s[0] != 1) return false;
    for (int i = 15; i < 19; i++) if (s[size_t(i)] != 0xFF) return false;
    return true;
}

void FdsMapper::autoInsertById() {
    // BIOS CheckDiskHeader ($E445): ($00) points at the expected 10-byte disk
    // ID (manufacturer, name, type, version, side, disk number, ...), compared
    // against bytes 15-24 of the disk info block; $FF matches anything.
    uint16_t p = uint16_t(peek(0) | (peek(1) << 8));
    uint8_t id[10];
    for (int i = 0; i < 10; i++) id[i] = peek(uint16_t(p + i));
    int match = -1, matches = 0;
    for (int s = 0; s < sideCount(); s++) {
        const auto& side = orig_[size_t(s)];
        bool ok = side.size() >= 25 && side[0] == 1;
        for (int i = 0; ok && i < 10; i++) ok = id[i] == 0xFF || id[i] == side[size_t(15 + i)];
        if (ok) { matches++; if (match < 0) match = s; }
    }
    // Several sides with the same ID (some unlicensed disks): give up on the
    // ID mechanism for this disk.
    if (matches > 1 && match != side_) { autoDisabled_ = true; return; }
    if (match >= 0 && (match != side_ || !inserted_)) { doInsert(match); autoInserts_++; }
}

// Souseiki Fammy (as NintendulatorNRS): a RAM unit between the console and
// the RAM adapter. $4C00 = mode; 32 KiB RAM at $6000-$DFFF (4 KiB pages
// mirrored), 8 KiB work RAM at $5000 and (modes $14/$84) $E000, 8 KiB CHR-RAM.
// Mode $80 reads the RAM adapter's PRG-RAM, $E1 its CHR-RAM; mode $14 is
// read-only.
bool FdsMapper::fammyRead(uint16_t a, uint8_t& v) {
    if (a >= 0x5000 && a < 0x6000) { v = fammyWork_[0x1000 | (a & 0xFFF)]; return true; }
    if (a >= 0x6000 && a < 0xE000) {
        if (fammyMode_ == 0x80) return false;
        v = fammyPrg_[(((a >> 12) & 7) << 12) | (a & 0xFFF)];
        return true;
    }
    if (a >= 0xE000 && (fammyMode_ == 0x14 || fammyMode_ == 0x84)) { v = fammyWork_[(((a >> 12) & 1) << 12) | (a & 0xFFF)]; return true; }
    return false;
}

bool FdsMapper::fammyWrite(uint16_t a, uint8_t v) {
    if (a == 0x4C00) { fammyMode_ = v; return true; }
    if (a == 0x4025) fammyHMirror_ = v & 0x08;
    if (a >= 0x5000 && a < 0x6000) { fammyWork_[0x1000 | (a & 0xFFF)] = v; return true; }
    if (a >= 0x6000 && a < 0xE000) { if (fammyMode_ != 0x14) fammyPrg_[(((a >> 12) & 7) << 12) | (a & 0xFFF)] = v; return true; }
    if (a >= 0xE000) { if (fammyMode_ == 0x84) fammyWork_[(((a >> 12) & 1) << 12) | (a & 0xFFF)] = v; return true; }
    return false;
}

bool FdsMapper::cpuRead(uint16_t a, uint8_t& v) {
    if (souseikiFammy && fammyRead(a, v)) return true;
    if (a >= 0x6000) {
        if (a < 0xE000) { prgRamAccess_ = true; v = prgRam_[a - 0x6000]; return true; }
        if (a == 0xE445 && autoInsert && !autoDisabled_) autoInsertById();
        const auto& bios = nes_.fdsBios();
        v = bios.size() >= 8192 ? bios[a & 0x1FFF] : 0;
        return true;
    }
    switch (a) {
    case 0x4030: {
        uint8_t c = ctl();
        v = uint8_t((v & 0x24) | (xferFlag_ ? 0x80 : 0) | (endOfHead_ ? 0x40 : 0) | (crcError_ ? 0x10 : 0) |
                    (c & 0x08) | (wdIrq_ ? 0x02 : 0) | (timerIrq_ ? 0x01 : 0));
        timerIrq_ = false;
        wdIrq_ = false;
        return true;
    }
    case 0x4031:
        v = readData_;
        xferFlag_ = false;
        return true;
    case 0x4032: {
        if (autoInsert) pollReads_++;
        bool ready = inserted_ && state_ == Drive::Scanning;
        v = uint8_t((v & 0xF8) | (inserted_ ? 0 : 1) | (ready ? 0 : 2) | (inserted_ ? 0 : 4));
        return true;
    }
    case 0x4033: {
        uint8_t out = (io_ & 1) ? ext_ : 0x7F;
        bool motorOn = !(ctl() & 0x02);
        v = uint8_t((out & 0x7F) | (motorOn ? 0x80 : 0));
        return true;
    }
    }
    if (a >= 0x4040 && a < 0x40A0) return audio_.read(a, v);
    return false;
}

void FdsMapper::cpuWrite(uint16_t a, uint8_t v) {
    if (souseikiFammy && fammyWrite(a, v)) return;
    if (a >= 0x6000) {
        if (a < 0xE000) { prgRamAccess_ = true; prgRam_[a - 0x6000] = v; }
        return;
    }
    if (a < 0x4020 || a >= 0x4100) return;
    switch (a) {
    case 0x4020: timerReload_ = uint16_t((timerReload_ & 0xFF00) | v); return;
    case 0x4021: timerReload_ = uint16_t((timerReload_ & 0x00FF) | (v << 8)); return;
    case 0x4023: {
        uint8_t old = io_;
        io_ = v;
        if (!(v & 1)) {
            timerEnabled_ = false; timerIrq_ = false; xferFlag_ = false; wdIrq_ = false;
            refresh_ = 0; wdTimer_ = 4095;
        }
        if (!(v & 0x80)) wdIrq_ = false;
        if ((old ^ v) & 2) audio_.haltForDisable();
        return;
    }
    }
    if (a >= 0x4040) {
        if (io_ & 2) audio_.write(a, v);
        return;
    }
    if (!(io_ & 1)) return;
    switch (a) {
    case 0x4022:
        timerRepeat_ = v & 1;
        timerEnabled_ = v & 2;
        if (timerEnabled_) timerCounter_ = timerReload_;
        else timerIrq_ = false;
        break;
    case 0x4024:
        writeData_ = v;
        xferFlag_ = false;
        break;
    case 0x4025:
        ctl_ = v;
        xferFlag_ = false;                      // as FCEUX/Mesen; see report
        if (!(v & 0x40)) { crc_ = 0; gapEnded_ = false; crcError_ = false; }
        break;
    case 0x4026:
        ext_ = v;
        break;
    }
}

void FdsMapper::cpuCycle() {
    // ---- timer IRQ
    if (timerEnabled_ && (io_ & 1)) {
        if (timerCounter_ == 0) {
            timerIrq_ = true;
            timerCounter_ = timerReload_;
            if (!timerRepeat_) timerEnabled_ = false;
        } else {
            timerCounter_--;
        }
    }
    // ---- DRAM refresh watchdog
    if (!(io_ & 1)) {
        refresh_ = 0; wdTimer_ = 4095;
    } else {
        bool reload = false;
        if (!prgRamAccess_) { refresh_ = (refresh_ + 1) & 0x7F; reload = refresh_ == 0; }
        if (reload) wdTimer_ = 3245;
        else if (wdTimer_ == 0) { wdTimer_ = 4095; if ((io_ & 0x80) && emulateWatchdog) wdIrq_ = true; }
        else wdTimer_--;
    }
    prgRamAccess_ = false;

    // ---- disk swap
    if (pendingSide_ >= 0 && --insertCountdown_ == 0) doInsert(pendingSide_);
    // ---- automatic eject: tight $4032 polling with the motor off for ~1 s
    if (autoInsert && ++pollCycle_ >= 29780) {
        bool motorOff = !(ctl() & 1) || state_ == Drive::Idle;
        bool polling = pollReads_ >= 500 && motorOff && inserted_ && pendingSide_ < 0;
        pollWindows_ = polling ? pollWindows_ + 1 : 0;
        if (pollWindows_ >= 60 && sideCount() > 1 && pollSwaps_ < sideCount() && !wildcardDisk()) {
            doSwitch((side_ + 1) % sideCount(), 3579546);   // 2 s out: some loaders want a long eject
            autoInserts_++;
            pollSwaps_++;
            bytesSinceSwap_ = 0;
            pollWindows_ = 0;
        }
        pollCycle_ = 0; pollReads_ = 0;
    }

    // ---- drive
    uint8_t c = ctl();
    bool scan = (c & 1) && inserted_;
    switch (state_) {
    case Drive::Idle:
        if (scan && !(c & 2)) { state_ = Drive::SpinUp; driveCount_ = kSpinUpCycles; }
        break;
    case Drive::SpinUp:
        if (!scan) { state_ = Drive::Idle; break; }
        if (--driveCount_ <= 0) {
            state_ = Drive::Scanning;
            pos_ = 0; cellClock_ = 0; gapEnded_ = false; endOfHead_ = false;
        }
        break;
    case Drive::Scanning:
        if (!scan) { state_ = Drive::Idle; endOfHead_ = true; break; }
        cellClock_ += 12;
        if (cellClock_ >= 1792) { cellClock_ -= 1792; byteCell(); }
        break;
    case Drive::Rewinding:
        if (--driveCount_ <= 0) state_ = Drive::Idle;
        break;
    }

    if (io_ & 2) audio_.clock();
}

void FdsMapper::byteCell() {
    auto& disk = raw_[side_];
    if (pos_ >= int(disk.size())) {
        // Head reached the inner edge: it is mechanically returned to the start.
        endOfHead_ = true;
        state_ = Drive::Rewinding;
        driveCount_ = kRewindCycles;
        return;
    }
    uint8_t c = ctl();
    bool crcCtl = c & 0x10;
    if (c & 0x04) {
        // ---- read
        uint8_t data = disk[pos_];
        if (!(c & 0x40)) {
            gapEnded_ = false; crc_ = 0;
        } else if (!gapEnded_) {
            if (data) {                         // start mark: framing begins, no transfer
                gapEnded_ = true;
                crc_ = fdsdisk::crcUpdate(0, data);
            }
        } else {
            // Every byte goes through the CRC register, the stored CRC included:
            // the register is zero once both CRC bytes have passed. The BIOS
            // sets the CRC bit after the first of them ($E706), so the error
            // flag is valid when the second one arrives.
            crc_ = fdsdisk::crcUpdate(crc_, data);
            if (crcCtl) crcError_ = crc_ != 0;
            readData_ = data;
            xferFlag_ = true;
            if (++bytesSinceSwap_ >= 4096) pollSwaps_ = 0;   // real loading: polling swaps may continue
        }
    } else {
        // ---- write
        uint8_t out;
        if (crcCtl) {
            // The CRC register is shifted out, low byte first, with zeros
            // shifted in: after two bytes it only writes zeros (the BIOS leaves
            // the bit set for ~890 cycles, about six bytes).
            out = uint8_t(crc_);
            crc_ >>= 8;
        } else {
            out = (c & 0x40) ? writeData_ : 0x00;
            if (c & 0x40) crc_ = fdsdisk::crcUpdate(crc_, out);
            else crc_ = 0;
            xferFlag_ = true;
        }
        if (disk[pos_] != out) { disk[pos_] = out; dirty_[side_] = true; }
        gapEnded_ = false;
    }
    pos_++;
}

uint8_t FdsMapper::ppuRead(uint16_t addr) {
    if (souseikiFammy) {
        if (addr < 0x2000) return fammyMode_ == 0xE1 ? chrRam_[addr] : fammyChr_[addr];
        return ciramAt(addr, fammyHMirror_ ? common::Mirroring::Horizontal : common::Mirroring::Vertical);
    }
    if (addr < 0x2000) return chrRam_[addr];
    return ciramAt(addr, (ctl() & 0x08) ? common::Mirroring::Horizontal : common::Mirroring::Vertical);
}

void FdsMapper::ppuWrite(uint16_t addr, uint8_t v) {
    if (souseikiFammy) {
        if (addr < 0x2000) { if (fammyMode_ != 0x14) fammyChr_[addr] = v; return; }
        ciramAt(addr, fammyHMirror_ ? common::Mirroring::Horizontal : common::Mirroring::Vertical) = v;
        return;
    }
    if (addr < 0x2000) { chrRam_[addr] = v; return; }
    ciramAt(addr, (ctl() & 0x08) ? common::Mirroring::Horizontal : common::Mirroring::Vertical) = v;
}

std::unique_ptr<Mapper> makeFdsMapper(Nes& nes, common::Cart& cart, std::string* err) {
    if (nes.fdsBios().size() != 8192) {
        if (err) *err = "Famicom Disk System BIOS not found: put the 8 KiB disksys.rom in the 'bios' folder next to nes.exe";
        return nullptr;
    }
    if (cart.fdsSides.empty()) { if (err) *err = "FDS image has no disk sides"; return nullptr; }
    return std::make_unique<FdsMapper>(nes, cart);
}

} // namespace fast
