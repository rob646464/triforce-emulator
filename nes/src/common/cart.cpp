#include "cart.h"

#include <array>
#include <cstring>
#include <fstream>
#include <iterator>

namespace common {

static bool endsWithCI(const std::string& s, const char* suf) {
    size_t n = strlen(suf);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[s.size() - n + i]) != tolower((unsigned char)suf[i])) return false;
    return true;
}

uint32_t crc32Of(const uint8_t* p, size_t n, uint32_t crc) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

bool Cart::load(const std::string& path, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (err) *err = "cannot open " + path; return false; }
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

    // FDS images: optional 16-byte fwNES header "FDS\x1A", then 65500-byte sides.
    if (endsWithCI(path, ".fds") || (d.size() >= 4 && memcmp(d.data(), "FDS\x1a", 4) == 0) ||
        (d.size() >= 15 && memcmp(d.data() + 1, "*NINTENDO-HVC*", 14) == 0)) {
        size_t off = (d.size() >= 4 && memcmp(d.data(), "FDS\x1a", 4) == 0) ? 16 : 0;
        isFds = true;
        mapper = 20;
        mirroring = Mirroring::Horizontal;
        while (off + 65500 <= d.size()) {
            fdsSides.emplace_back(d.begin() + off, d.begin() + off + 65500);
            off += 65500;
        }
        if (fdsSides.empty()) { if (err) *err = "FDS image has no complete disk side"; return false; }
        return true;
    }

    if (d.size() < 16 || memcmp(d.data(), "NES\x1a", 4) != 0) { if (err) *err = "not an iNES file"; return false; }
    const uint8_t* h = d.data();
    memcpy(header, h, 16);
    bool nes2 = (h[7] & 0x0C) == 0x08;
    uint32_t prgUnits = h[4], chrUnits = h[5];
    mapper = (h[6] >> 4) | (h[7] & 0xF0);
    if (nes2) {
        mapper |= (h[8] & 0x0F) << 8;
        submapper = h[8] >> 4;
        prgUnits |= (h[9] & 0x0F) << 8;
        chrUnits |= (h[9] & 0xF0) << 4;
        uint32_t ps = h[10] & 0x0F, pn = h[10] >> 4;
        prgRamSize = (ps ? 64u << ps : 0) + (pn ? 64u << pn : 0);
        uint32_t cs = h[11] & 0x0F, cn = h[11] >> 4;
        chrRamSize = (cs ? 64u << cs : 0) + (cn ? 64u << cn : 0);
        prgNvramSize = pn ? 64u << pn : 0;
        chrNvramSize = cn ? 64u << cn : 0;
        if ((h[7] & 3) == 3) consoleType = h[13] & 0x0F;
    }
    this->nes2 = nes2;
    battery = h[6] & 0x02;
    if (h[6] & 0x08) mirroring = Mirroring::FourScreen;
    else mirroring = (h[6] & 1) ? Mirroring::Vertical : Mirroring::Horizontal;
    size_t off = 16;
    if ((h[6] & 0x04) && d.size() >= 16 + 512) { trainer.assign(d.begin() + 16, d.begin() + 16 + 512); off += 512; }
    size_t prgSize = prgUnits * 16384, chrSize = chrUnits * 8192;
    // NES 2.0 exponent-multiplier notation (MSB nibble $F): size = 2^E * (2M+1).
    if (nes2 && (h[9] & 0x0F) == 0x0F) prgSize = (size_t(1) << (h[4] >> 2)) * ((h[4] & 3) * 2 + 1);
    if (nes2 && (h[9] & 0xF0) == 0xF0) chrSize = (size_t(1) << (h[5] >> 2)) * ((h[5] & 3) * 2 + 1);
    if (off + prgSize + chrSize > d.size()) { if (err) *err = "truncated iNES file"; return false; }
    prg.assign(d.begin() + off, d.begin() + off + prgSize);
    chr.assign(d.begin() + off + prgSize, d.begin() + off + prgSize + chrSize);
    if (off + prgSize + chrSize < d.size()) misc.assign(d.begin() + off + prgSize + chrSize, d.end());
    crc32 = crc32Of(d.data() + off, prgSize + chrSize);
    if (chr.empty()) {
        chrRam = true;
        if (!chrRamSize) chrRamSize = 8192;
        chr.assign(chrRamSize, 0);
    }
    return true;
}

} // namespace common
