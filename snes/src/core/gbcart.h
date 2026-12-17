// Game Boy game cartridges: memory controllers.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
namespace snes {
struct GbCart {
    using u8 = uint8_t; using u16 = uint16_t;
    enum M { None, MBC1, MBC2, MBC3, MBC5, HUC1, HUC3, MMM01, CAMERA } kind = None;
    std::vector<u8> rom, ram; bool battery = false, timer = false, multi = false, rumble = false;
    int b1 = 1, b2 = 0, mode = 0, en = 0, latch = 1; bool mapped = false; u8 rtc[5] = {}, rtcL[5] = {}, huc = 0, cam[0x80] = {}; int64_t rtcT = 0;
    bool load(std::vector<u8> d) {
        if (d.size() < 0x150) return false;
        size_t n = 0x8000; while (n < d.size()) n *= 2;
        d.resize(n, 0xff); rom = std::move(d);
        static const u8 logo[4] = {0xce, 0xed, 0x66, 0x66};
        u8 t = rom[0x147];
        if (rom.size() > 0x8000) { const u8* tail = &rom[rom.size() - 0x8000]; if (!memcmp(tail + 0x104, logo, 4) && tail[0x147] >= 0x0b && tail[0x147] <= 0x0d) t = tail[0x147]; }
        timer = t == 0x0f || t == 0x10; rumble = t >= 0x1c && t <= 0x1e;
        switch (t) {
        case 0: case 8: case 9: kind = None; break;
        case 1: case 2: case 3: kind = MBC1; break;
        case 5: case 6: kind = MBC2; break;
        case 0x0b: case 0x0c: case 0x0d: kind = MMM01; break;
        case 0x0f: case 0x10: case 0x11: case 0x12: case 0x13: kind = MBC3; break;
        case 0xfc: kind = CAMERA; break; case 0xfe: kind = HUC3; break; case 0xff: kind = HUC1; break;
        default: kind = t >= 0x19 && t <= 0x1e ? MBC5 : rom.size() > 0x8000 ? MBC1 : None;
        }
        battery = t == 3 || t == 6 || t == 9 || t == 0x0d || t == 0x0f || t == 0x10 || t == 0x13 || t == 0x1b || t == 0x1e || t >= 0xfc;
        static const int sz[6] = {0, 0x800, 0x2000, 0x8000, 0x20000, 0x10000};
        int r = rom[0x149] < 6 ? sz[rom[0x149]] : 0;
        if (kind == MBC2) r = 512; if (kind == CAMERA) r = 0x20000; if ((kind == HUC1 || kind == HUC3) && !r) r = 0x8000;
        ram.assign(size_t(r), 0xff);
        multi = kind == MBC1 && rom.size() == 0x100000 && !memcmp(&rom[0x40104], logo, 4);
        return true;
    }
    void state(State& s) { s.vec(ram); s.tail(*this, b1); }
    void power() { b1 = 1; b2 = mode = en = 0; latch = 1; mapped = false; huc = 0; }
    u8 romRead(u16 a) const {
        if (rom.empty()) return 0xff;
        const size_t m = rom.size() - 1; const int sh = multi ? 4 : 5; int b;
        if (kind == None) return rom[a & m];
        if (kind == MBC1) b = a < 0x4000 ? (mode ? b2 << sh : 0) : b2 << sh | (multi ? b1 & 15 : b1);
        else if (kind == MMM01) { if (!mapped) return rom[(m & ~size_t(0x7fff)) | a]; b = (a < 0x4000 ? b1 & 0x60 : b1) | (b2 & 3) << 7; }
        else b = a < 0x4000 ? 0 : b1;
        return rom[(size_t(b) << 14 | (a & 0x3fff)) & m];
    }
    size_t ramAt(u16 a) const { const int b = kind == MBC1 ? (mode ? b2 : 0) : kind == MMM01 ? b2 >> 2 & 3 : kind == None ? 0 : b2 & 15; return (size_t(b) << 13 | (a & 0x1fff)) & (ram.size() - 1); }
    u8 ramRead(u16 a) const {
        switch (kind) {
        case None: break;
        case MBC2: return en ? u8(ram[a & 511] | 0xf0) : 0xff;
        case HUC1: if (en == 0x0e) return 0xc0; break;                  // infrared: no light
        case HUC3: if (huc == 0xe) return 0xc0; if (huc == 0xc) return 1; if (huc != 0 && huc != 0xa) return 0xff; break;
        case CAMERA: if (b2 & 16) return 0; break;                      // sensor: not modelled
        case MBC3: if (!en) return 0xff; if (b2 >= 8) return b2 < 13 && timer ? rtcL[b2 - 8] : 0xff; break;
        default: if (!en) return 0xff;
        }
        return ram.empty() ? 0xff : ram[ramAt(a)];
    }
    void ramWrite(u16 a, u8 v, int64_t t) {
        switch (kind) {
        case None: break;
        case MBC2: if (en) ram[a & 511] = v | 0xf0; return;
        case HUC1: if (en == 0x0e) return; break;
        case HUC3: if (huc != 0xa) return; break;
        case CAMERA: if (b2 & 16) { cam[a & 0x7f] = v; return; } if (!en) return; break;
        case MBC3: if (!en) return; if (b2 >= 8) { if (b2 < 13 && timer) { tickRtc(t); rtc[b2 - 8] = rtcL[b2 - 8] = v; if (b2 == 8) rtcT = t; } return; } break;
        default: if (!en) return;
        }
        if (!ram.empty()) ram[ramAt(a)] = v;
    }
    void write(u16 a, u8 v, int64_t t) {
        const int k = a >> 13;
        switch (kind) {
        case MBC1: if (k == 0) en = (v & 15) == 10; else if (k == 1) b1 = (v & 31) ? v & 31 : 1; else if (k == 2) b2 = v & 3; else mode = v & 1; return;
        case MBC2: if (a < 0x4000) { if (a & 0x100) b1 = (v & 15) ? v & 15 : 1; else en = (v & 15) == 10; } return;
        case MBC3: if (k == 0) en = (v & 15) == 10; else if (k == 1) { b1 = rom.size() > 0x200000 ? v : v & 0x7f; if (!b1) b1 = 1; } else if (k == 2) b2 = v & 15; else { if (!latch && v == 1) { tickRtc(t); memcpy(rtcL, rtc, 5); } latch = v; } return;
        case MBC5: if (k == 0) en = v == 10; else if (a < 0x3000) b1 = (b1 & 0x100) | v; else if (k == 1) b1 = (b1 & 0xff) | (v & 1) << 8; else if (k == 2) b2 = rumble ? v & 7 : v & 15; return;
        case HUC1: if (k == 0) en = v; else if (k == 1) b1 = v & 63 ? v & 63 : 1; else if (k == 2) b2 = v & 3; return;
        case HUC3: if (k == 0) huc = v & 15; else if (k == 1) b1 = v & 127; else if (k == 2) b2 = v & 3; return;
        case CAMERA: if (k == 0) en = (v & 15) == 10; else if (k == 1) b1 = v & 63; else if (k == 2) b2 = v & 31; return;
        case MMM01:
            if (k == 0) { en = (v & 15) == 10; if (v & 0x40) mapped = true; }
            else if (k == 1) { if (!mapped) b1 = v & 127; else b1 = (b1 & 0x60) | ((v & 31) ? v & 31 : 1); }
            else if (k == 2) { if (!mapped) b2 = (v & 3) << 2 | (v >> 4 & 3); else b2 = (b2 & 3) | (v & 3) << 2; }
            return;
        default: return;
        }
    }
    void tickRtc(int64_t t) {
        if (rtc[4] & 0x40) { rtcT = t; return; }
        while (t - rtcT >= 4194304) {
            rtcT += 4194304;
            rtc[0] = (rtc[0] + 1) & 63; if (rtc[0] != 60) continue; rtc[0] = 0;
            rtc[1] = (rtc[1] + 1) & 63; if (rtc[1] != 60) continue; rtc[1] = 0;
            rtc[2] = (rtc[2] + 1) & 31; if (rtc[2] != 24) continue; rtc[2] = 0;
            if (!++rtc[3]) { if (rtc[4] & 1) rtc[4] |= 0x80; rtc[4] ^= 1; }
        }
    }
};
}
