#include "library.h"

#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <list>
#include <map>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace lib {

namespace gp = Gdiplus;

const wchar_t* sortName(Sort s) {
    switch (s) {
    case Sort::Title: return L"Title (A–Z)";
    case Sort::TitleDesc: return L"Title (Z–A)";
    case Sort::DateOldest: return L"Release date (oldest first)";
    case Sort::DateNewest: return L"Release date (newest first)";
    case Sort::Publisher: return L"Publisher";
    case Sort::Developer: return L"Developer";
    case Sort::Genre: return L"Genre";
    default: return L"";
    }
}

namespace {

// ------------------------------------------------------------------ text helpers
std::wstring fromUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring lower(std::wstring s) {
    for (auto& c : s) c = wchar_t(std::towlower(c));
    return s;
}

// "Legend of Zelda, The (USA)" -> "legend of zelda, the"
std::wstring baseTitle(const std::wstring& name) {
    size_t p = name.find(L" (");
    std::wstring t = p == std::wstring::npos ? name : name.substr(0, p);
    p = t.find(L" [");
    if (p != std::wstring::npos) t = t.substr(0, p);
    return lower(t);
}

std::wstring firstRegion(const std::wstring& name) {
    size_t a = name.find(L" (");
    if (a == std::wstring::npos) return {};
    size_t b = name.find(L')', a);
    return b == std::wstring::npos ? std::wstring() : name.substr(a + 2, b - a - 2);
}

// No-Intro title -> display title, moving a trailing article to the front.
std::wstring displayTitle(const std::wstring& name) {
    size_t p = name.find(L" (");
    std::wstring t = p == std::wstring::npos ? name : name.substr(0, p);
    p = t.find(L" [");
    if (p != std::wstring::npos) t = t.substr(0, p);
    static const wchar_t* arts[] = {L"The", L"A", L"An", L"Le", L"La", L"Les", L"L'", L"Die", L"Der", L"Das", L"El", L"Los", L"Las", L"Il"};
    size_t dash = t.find(L" - ");
    std::wstring head = dash == std::wstring::npos ? t : t.substr(0, dash);
    std::wstring tail = dash == std::wstring::npos ? L"" : t.substr(dash);
    for (auto a : arts) {
        std::wstring suf = std::wstring(L", ") + a;
        if (head.size() > suf.size() && head.compare(head.size() - suf.size(), suf.size(), suf) == 0) {
            std::wstring core = head.substr(0, head.size() - suf.size());
            bool apos = a[wcslen(a) - 1] == L'\'';
            return std::wstring(a) + (apos ? L"" : L" ") + core + tail;
        }
    }
    return t;
}

// "(USA) (Rev 1) [b]" -> "USA · Rev 1 · b"
std::wstring tagString(const std::wstring& name) {
    std::wstring out;
    for (size_t i = 0; i < name.size(); i++) {
        wchar_t open = name[i];
        if (open != L'(' && open != L'[') continue;
        wchar_t close = open == L'(' ? L')' : L']';
        size_t j = name.find(close, i);
        if (j == std::wstring::npos) break;
        if (!out.empty()) out += L" · ";
        out += name.substr(i + 1, j - i - 1);
        i = j;
    }
    return out;
}

// libretro-thumbnails file name for a No-Intro name.
std::wstring thumbName(const std::wstring& name) {
    std::wstring s = name;
    for (auto& c : s)
        if (wcschr(L"&*/:`<>?\\|\"", c)) c = L'_';
    return s;    // file stem; the art may be .png or .jpg
}

const wchar_t* kMonths[] = {L"", L"January", L"February", L"March", L"April", L"May", L"June", L"July",
                            L"August", L"September", L"October", L"November", L"December"};

std::wstring dateString(const Game& g) {
    if (!g.year) return L"Release date unknown";
    if (g.month >= 1 && g.month <= 12) {
        if (g.day >= 1 && g.day <= 31)
            return std::wstring(kMonths[g.month]) + L" " + std::to_wstring(g.day) + L", " + std::to_wstring(g.year);
        return std::wstring(kMonths[g.month]) + L" " + std::to_wstring(g.year);
    }
    return std::to_wstring(g.year);
}

// ------------------------------------------------------------------ CRC32
uint32_t crcTable[256];
void initCrc() {
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crcTable[i] = c;
    }
}
uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = crcTable[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

bool readAll(const std::wstring& path, std::vector<uint8_t>& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    GetFileSizeEx(h, &sz);
    out.resize(size_t(sz.QuadPart));
    DWORD got = 0;
    bool ok = out.empty() || (ReadFile(h, out.data(), DWORD(out.size()), &got, nullptr) && got == out.size());
    CloseHandle(h);
    return ok;
}

bool writeAll(const std::wstring& path, const std::string& data) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    bool ok = WriteFile(h, data.data(), DWORD(data.size()), &put, nullptr) && put == data.size();
    CloseHandle(h);
    return ok;
}

// Wide-path text file as a stream (this C++ runtime has no wide-path fstream).
std::istringstream openText(const std::wstring& path) {
    std::vector<uint8_t> b;
    readAll(path, b);
    return std::istringstream(std::string(b.begin(), b.end()));
}

struct Meta {
    std::wstring name, publisher, developer, genre;
    int year = 0, month = 0, day = 0;
};

struct Db {
    std::vector<Meta> rows;
    std::unordered_map<std::wstring, size_t> byName;
    std::unordered_map<uint32_t, size_t> byCrc;
    std::unordered_map<std::wstring, std::vector<size_t>> byBase;
};

void loadDb(const std::wstring& path, Db& db) {
    std::istringstream f = openText(path);
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> c;
        std::stringstream ss(line);
        std::string cell;
        while (std::getline(ss, cell, '\t')) c.push_back(cell);
        while (c.size() < 10) c.emplace_back();
        Meta m;
        m.name = fromUtf8(c[0]);
        m.year = atoi(c[3].c_str());
        m.month = atoi(c[4].c_str());
        m.day = atoi(c[9].c_str());
        m.publisher = fromUtf8(c[5]);
        m.developer = fromUtf8(c[6]);
        m.genre = fromUtf8(c[7]);
        size_t i = db.rows.size();
        db.rows.push_back(std::move(m));
        db.byName[db.rows[i].name] = i;
        if (!c[1].empty()) db.byCrc[uint32_t(strtoul(c[1].c_str(), nullptr, 16))] = i;
        if (!c[2].empty()) db.byCrc.emplace(uint32_t(strtoul(c[2].c_str(), nullptr, 16)), i);
        db.byBase[baseTitle(db.rows[i].name)].push_back(i);
    }
}

struct ArtIndex {
    std::wstring boxDir, titleDir;
    std::unordered_map<std::wstring, std::wstring> box, titles;            // stem -> file name
    std::unordered_map<std::wstring, std::vector<std::wstring>> boxByBase;  // base title -> stems
};

void listImages(const std::wstring& dir, std::unordered_map<std::wstring, std::wstring>& out) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = fd.cFileName;
        size_t dot = n.find_last_of(L'.');
        if (dot == std::wstring::npos) continue;
        std::wstring ext = lower(n.substr(dot));
        if (ext == L".png" || ext == L".jpg" || ext == L".jpeg") out[n.substr(0, dot)] = n;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void loadArt(const std::wstring& root, ArtIndex& a) {
    a.boxDir = root + L"\\Named_Boxarts";
    a.titleDir = root + L"\\Named_Titles";
    listImages(a.boxDir, a.box);
    listImages(a.titleDir, a.titles);
    for (auto& kv : a.box) a.boxByBase[baseTitle(kv.first)].push_back(kv.first);
}

int regionRank(const std::wstring& candidateName, const std::wstring& want) {
    std::wstring r = firstRegion(candidateName);
    if (r == want) return 0;
    if (r.find(L"USA") != std::wstring::npos) return 1;
    if (r.find(L"World") != std::wstring::npos) return 2;
    if (r.find(L"Europe") != std::wstring::npos) return 3;
    if (r.find(L"Japan") != std::wstring::npos) return 4;
    return 5;
}

std::wstring resolveArt(const ArtIndex& a, const std::wstring& name) {
    std::wstring tn = thumbName(name);
    auto ex = a.box.find(tn);
    if (ex != a.box.end()) return a.boxDir + L"\\" + ex->second;
    // Another dump of the same game: same region first, then the most common regions.
    auto it = a.boxByBase.find(baseTitle(name));
    if (it != a.boxByBase.end() && !it->second.empty()) {
        std::wstring want = firstRegion(name);
        const std::wstring* best = nullptr;
        int bestRank = 99;
        size_t bestLen = 0;
        for (auto& n : it->second) {
            int r = regionRank(n, want);
            if (r < bestRank || (r == bestRank && n.size() < bestLen)) { best = &n; bestRank = r; bestLen = n.size(); }
        }
        if (best) return a.boxDir + L"\\" + a.box.at(*best);
    }
    auto ti = a.titles.find(tn);
    if (ti != a.titles.end()) return a.titleDir + L"\\" + ti->second;
    return {};
}

struct CrcCacheEntry { uint64_t size = 0, mtime = 0; uint32_t crc = 0, crcUnh = 0; };

} // namespace

// ====================================================================== Impl
struct LibraryView::Impl {
    LibraryView* self = nullptr;
    HWND hwnd = nullptr;
    std::wstring assets, cachePath;
    ULONG_PTR gdipToken = 0;

    // data (guarded by mu)
    std::mutex mu;
    std::vector<Game> games;
    std::vector<int> view;          // filtered + sorted indices into games
    bool scanning = false;
    std::atomic<int> scanCount{0};
    std::thread scanThread;
    std::atomic<bool> stop{false};

    // UI state (UI thread)
    std::wstring search;
    int sel = 0, hover = -1;
    double scroll = 0;
    int w = 800, h = 600;
    float dpi = 1.0f;
    bool dragBar = false;
    int dragOffset = 0;
    RECT sortRect{}, barRect{}, thumbRect{};

    // thumbnails
    std::mutex tmu;
    std::condition_variable tcv;
    std::vector<std::wstring> want;           // most important last
    std::unordered_map<std::wstring, std::shared_ptr<gp::Bitmap>> cache;
    std::unordered_set<std::wstring> failed;
    std::list<std::wstring> lru;
    int thumbW = 0, thumbH = 0;
    std::thread thumbThread;

    // fonts
    std::unique_ptr<gp::FontFamily> family;
    std::unique_ptr<gp::Font> fTitle, fBody, fSmall, fHeader, fHeaderSmall;

    // ---- layout (pixels at current dpi)
    int px(float v) const { return int(v * dpi + 0.5f); }
    int cardW() const { return px(180); }
    int imgH() const { return px(236); }
    int textH() const { return px(98); }
    int cardH() const { return imgH() + px(10) + textH(); }
    int gap() const { return px(20); }
    int headerH() const { return px(68); }
    int cols() const { return std::max(1, (w - gap() - px(14)) / (cardW() + gap())); }
    int marginX() const { return (w - px(14) - cols() * (cardW() + gap()) + gap()) / 2; }
    int rowH() const { return cardH() + gap(); }
    int contentH(size_t n) const { int r = int((n + size_t(cols()) - 1) / size_t(cols())); return r * rowH() + gap(); }
    int viewH() const { return std::max(1, h - headerH()); }
    double maxScroll(size_t n) const { return std::max(0, contentH(n) - viewH()); }

    RECT cardRect(int i) const {
        int c = i % cols(), r = i / cols();
        int x = marginX() + c * (cardW() + gap());
        int y = headerH() + gap() + r * rowH() - int(scroll);
        return RECT{x, y, x + cardW(), y + cardH()};
    }
    int hit(int x, int y) {
        if (y < headerH()) return -1;
        for (int i = 0; i < int(view.size()); i++) {
            RECT rc = cardRect(i);
            if (rc.top > h) break;
            if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom) return i;
        }
        return -1;
    }

    void makeFonts() {
        family = std::make_unique<gp::FontFamily>(L"Segoe UI");
        fTitle = std::make_unique<gp::Font>(family.get(), float(px(13.5f)), gp::FontStyleBold, gp::UnitPixel);
        fBody = std::make_unique<gp::Font>(family.get(), float(px(12)), gp::FontStyleRegular, gp::UnitPixel);
        fSmall = std::make_unique<gp::Font>(family.get(), float(px(11)), gp::FontStyleRegular, gp::UnitPixel);
        fHeader = std::make_unique<gp::Font>(family.get(), float(px(22)), gp::FontStyleBold, gp::UnitPixel);
        fHeaderSmall = std::make_unique<gp::Font>(family.get(), float(px(13)), gp::FontStyleRegular, gp::UnitPixel);
    }

    // ---- filtering / sorting (call with mu held)
    void rebuildView() {
        std::wstring q = lower(search);
        view.clear();
        for (int i = 0; i < int(games.size()); i++) {
            const Game& g = games[size_t(i)];
            if (!q.empty()) {
                std::wstring hay = lower(g.title + L"\n" + g.fileStem + L"\n" + g.publisher + L"\n" + g.developer + L"\n" + g.genre);
                if (hay.find(q) == std::wstring::npos) continue;
            }
            view.push_back(i);
        }
        Sort s = self->sort_;
        auto byTitle = [&](const Game& a, const Game& b) { return a.sortKey < b.sortKey; };
        auto emptyLast = [](const std::wstring& a, const std::wstring& b, bool& decided) {
            decided = a.empty() != b.empty();
            return !a.empty() && b.empty();
        };
        std::stable_sort(view.begin(), view.end(), [&](int ia, int ib) {
            const Game& a = games[size_t(ia)];
            const Game& b = games[size_t(ib)];
            bool d;
            switch (s) {
            case Sort::TitleDesc: return b.sortKey < a.sortKey;
            case Sort::DateOldest:
            case Sort::DateNewest: {
                if ((a.year == 0) != (b.year == 0)) return a.year != 0;
                if (a.year != b.year) return s == Sort::DateOldest ? a.year < b.year : a.year > b.year;
                int ma = a.month ? a.month : 13, mb = b.month ? b.month : 13;
                if (ma != mb) return s == Sort::DateOldest ? ma < mb : ma > mb;
                int da = a.day ? a.day : 32, db = b.day ? b.day : 32;
                if (da != db) return s == Sort::DateOldest ? da < db : da > db;
                return byTitle(a, b);
            }
            case Sort::Publisher: {
                bool r = emptyLast(a.publisher, b.publisher, d);
                if (d) return r;
                int c = _wcsicmp(a.publisher.c_str(), b.publisher.c_str());
                return c ? c < 0 : byTitle(a, b);
            }
            case Sort::Developer: {
                bool r = emptyLast(a.developer, b.developer, d);
                if (d) return r;
                int c = _wcsicmp(a.developer.c_str(), b.developer.c_str());
                return c ? c < 0 : byTitle(a, b);
            }
            case Sort::Genre: {
                bool r = emptyLast(a.genre, b.genre, d);
                if (d) return r;
                int c = _wcsicmp(a.genre.c_str(), b.genre.c_str());
                return c ? c < 0 : byTitle(a, b);
            }
            default: return byTitle(a, b);
            }
        });
        sel = std::clamp(sel, 0, std::max(0, int(view.size()) - 1));
        scroll = std::clamp(scroll, 0.0, maxScroll(view.size()));
    }

    // ---- scanning (worker thread)
    void scan(std::vector<std::wstring> dirs) {
        Db nes, fdsDb;
        loadDb(assets + L"\\library\\nes.tsv", nes);
        loadDb(assets + L"\\library\\fds.tsv", fdsDb);
        ArtIndex artNes, artFds;
        loadArt(assets + L"\\art\\nes", artNes);
        loadArt(assets + L"\\art\\fds", artFds);

        // CRC cache: only files whose name is not a known No-Intro name are hashed.
        std::unordered_map<std::wstring, CrcCacheEntry> crcCache;
        {
            std::istringstream f = openText(cachePath);
            std::string line;
            while (std::getline(f, line)) {
                std::stringstream ss(line);
                std::string p, a, b, c, d;
                if (!std::getline(ss, a, '\t') || !std::getline(ss, b, '\t') || !std::getline(ss, c, '\t') ||
                    !std::getline(ss, d, '\t') || !std::getline(ss, p)) continue;
                CrcCacheEntry e;
                e.size = strtoull(a.c_str(), nullptr, 10);
                e.mtime = strtoull(b.c_str(), nullptr, 10);
                e.crc = uint32_t(strtoul(c.c_str(), nullptr, 16));
                e.crcUnh = uint32_t(strtoul(d.c_str(), nullptr, 16));
                crcCache[fromUtf8(p)] = e;
            }
        }
        bool cacheDirty = false;

        std::vector<Game> out;
        std::vector<uint8_t> buf;
        std::function<void(const std::wstring&)> walk = [&](const std::wstring& dir) {
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) return;
            do {
                if (stop) break;
                std::wstring n = fd.cFileName;
                if (n == L"." || n == L"..") continue;
                std::wstring full = dir + L"\\" + n;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { walk(full); continue; }
                size_t dot = n.find_last_of(L'.');
                if (dot == std::wstring::npos) continue;
                std::wstring ext = lower(n.substr(dot));
                bool isFds = ext == L".fds";
                if (ext != L".nes" && !isFds && ext != L".unf" && ext != L".unif") continue;
                Game g;
                g.path = full;
                g.fileStem = n.substr(0, dot);
                g.fds = isFds;
                Db& db = isFds ? fdsDb : nes;
                const Meta* m = nullptr;
                auto it = db.byName.find(g.fileStem);
                if (it != db.byName.end()) m = &db.rows[it->second];
                if (!m) {
                    uint64_t size = (uint64_t(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
                    uint64_t mt = (uint64_t(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
                    CrcCacheEntry& e = crcCache[full];
                    if (e.size != size || e.mtime != mt) {
                        e = CrcCacheEntry{size, mt, 0, 0};
                        if (readAll(full, buf)) {
                            e.crc = crc32(buf.data(), buf.size());
                            bool hdr = buf.size() >= 16 && ((buf[0] == 'N' && buf[1] == 'E' && buf[2] == 'S' && buf[3] == 0x1A) ||
                                                            (buf[0] == 'F' && buf[1] == 'D' && buf[2] == 'S' && buf[3] == 0x1A));
                            e.crcUnh = hdr ? crc32(buf.data() + 16, buf.size() - 16) : e.crc;
                        }
                        cacheDirty = true;
                    }
                    for (uint32_t c : {e.crc, e.crcUnh}) {
                        auto ci = db.byCrc.find(c);
                        if (ci != db.byCrc.end()) { m = &db.rows[ci->second]; break; }
                    }
                }
                std::wstring metaName = m ? m->name : g.fileStem;
                if (m) {
                    g.matched = true;
                    g.publisher = m->publisher; g.developer = m->developer; g.genre = m->genre;
                    g.year = m->year; g.month = m->month; g.day = m->day;
                }
                // Gaps: borrow from other dumps of the same game (dates only from the same region).
                if (g.publisher.empty() || g.developer.empty() || g.genre.empty() || !g.year) {
                    auto bi = db.byBase.find(baseTitle(metaName));
                    if (bi != db.byBase.end()) {
                        std::wstring reg = firstRegion(metaName);
                        for (size_t idx : bi->second) {
                            const Meta& o = db.rows[idx];
                            if (g.publisher.empty()) g.publisher = o.publisher;
                            if (g.developer.empty()) g.developer = o.developer;
                            if (g.genre.empty()) g.genre = o.genre;
                            if (!g.year && o.year && firstRegion(o.name) == reg) { g.year = o.year; g.month = o.month; g.day = o.day; }
                        }
                    }
                }
                g.title = displayTitle(metaName);
                g.tags = tagString(metaName);
                g.sortKey = lower(metaName);
                g.art = resolveArt(isFds ? artFds : artNes, metaName);
                out.push_back(std::move(g));
                scanCount++;
                if ((scanCount & 255) == 0) InvalidateRect(hwnd, nullptr, FALSE);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        };
        for (auto& d : dirs) walk(d);

        if (cacheDirty) {
            std::string f;
            for (auto& [p, e] : crcCache) {
                char b[96];
                snprintf(b, sizeof b, "%llu\t%llu\t%08X\t%08X\t", (unsigned long long)e.size, (unsigned long long)e.mtime, e.crc, e.crcUnh);
                f += b + toUtf8(p) + "\n";
            }
            writeAll(cachePath, f);
        }
        {
            std::lock_guard<std::mutex> lk(mu);
            games = std::move(out);
            scanning = false;
            rebuildView();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void startScan(std::vector<std::wstring> dirs) {
        if (scanThread.joinable()) { stop = true; scanThread.join(); stop = false; }
        {
            std::lock_guard<std::mutex> lk(mu);
            scanning = true;
        }
        scanCount = 0;
        scanThread = std::thread([this, dirs] { scan(dirs); });
    }

    // ---- thumbnails (worker thread)
    void thumbLoop() {
        for (;;) {
            std::wstring path;
            int tw, th;
            {
                std::unique_lock<std::mutex> lk(tmu);
                tcv.wait(lk, [&] { return stop || !want.empty(); });
                if (stop) return;
                path = want.back();
                want.pop_back();
                if (cache.count(path) || failed.count(path)) continue;
                tw = thumbW; th = thumbH;
            }
            std::shared_ptr<gp::Bitmap> thumb;
            {
                gp::Bitmap src(path.c_str());
                if (src.GetLastStatus() == gp::Ok && src.GetWidth() > 0 && src.GetHeight() > 0) {
                    double sw = src.GetWidth(), sh = src.GetHeight();
                    double k = std::min(tw / sw, th / sh);
                    int dw = std::max(1, int(sw * k + 0.5)), dh = std::max(1, int(sh * k + 0.5));
                    thumb = std::make_shared<gp::Bitmap>(dw, dh, PixelFormat32bppPARGB);
                    gp::Graphics gr(thumb.get());
                    gr.SetInterpolationMode(gp::InterpolationModeHighQualityBicubic);
                    gr.SetPixelOffsetMode(gp::PixelOffsetModeHighQuality);
                    gr.DrawImage(&src, 0, 0, dw, dh);
                }
            }
            {
                std::lock_guard<std::mutex> lk(tmu);
                if (tw != thumbW || th != thumbH) continue;     // size changed meanwhile
                if (!thumb) { failed.insert(path); continue; }
                cache[path] = thumb;
                lru.push_front(path);
                while (lru.size() > 600) { cache.erase(lru.back()); lru.pop_back(); }
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    std::shared_ptr<gp::Bitmap> thumbFor(const std::wstring& path) {
        std::lock_guard<std::mutex> lk(tmu);
        auto it = cache.find(path);
        return it == cache.end() ? nullptr : it->second;
    }

    void ensureVisible(int i) {
        if (i < 0) return;
        RECT rc = cardRect(i);
        int top = headerH() + gap() / 2, bottom = h - gap() / 2;
        if (rc.top < top) scroll -= top - rc.top;
        else if (rc.bottom > bottom) scroll += rc.bottom - bottom;
        scroll = std::clamp(scroll, 0.0, maxScroll(view.size()));
    }

    // ---- drawing
    static gp::Color col(uint32_t rgb, int a = 255) { return gp::Color(BYTE(a), BYTE(rgb >> 16), BYTE(rgb >> 8), BYTE(rgb)); }

    static void roundRect(gp::GraphicsPath& p, float x, float y, float w, float h, float r) {
        float d = r * 2;
        p.AddArc(x, y, d, d, 180, 90);
        p.AddArc(x + w - d, y, d, d, 270, 90);
        p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
        p.AddArc(x, y + h - d, d, d, 90, 90);
        p.CloseFigure();
    }

    void drawPlaceholder(gp::Graphics& gr, const Game& g, float x, float y, float w, float hh) {
        // A grey cartridge silhouette with the title on its label.
        float cw = w * 0.78f, ch = hh * 0.72f;
        float cx = x + (w - cw) / 2, cy = y + (hh - ch) / 2;
        gp::GraphicsPath body;
        roundRect(body, cx, cy, cw, ch, float(px(6)));
        gp::SolidBrush shell(col(g.fds ? 0xC9A227 : 0x8C8C8C));
        gr.FillPath(&shell, &body);
        gp::SolidBrush ridge(col(g.fds ? 0xA88418 : 0x6E6E6E));
        for (int i = 0; i < 5; i++) gr.FillRectangle(&ridge, cx + cw * 0.08f, cy + ch * (0.06f + i * 0.035f), cw * 0.84f, ch * 0.012f);
        gp::RectF label(cx + cw * 0.1f, cy + ch * 0.3f, cw * 0.8f, ch * 0.5f);
        gp::SolidBrush paper(col(0xEFE9DA));
        gr.FillRectangle(&paper, label);
        gp::StringFormat sf;
        sf.SetAlignment(gp::StringAlignmentCenter);
        sf.SetLineAlignment(gp::StringAlignmentCenter);
        sf.SetTrimming(gp::StringTrimmingEllipsisWord);
        gp::SolidBrush ink(col(0x202020));
        label.Inflate(-float(px(4)), -float(px(4)));
        gr.DrawString(g.title.c_str(), -1, fTitle.get(), label, &sf, &ink);
    }

    void paint(HDC dc, int W, int H) {
        w = W; h = H;
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, std::max(1, W), std::max(1, H));
        HGDIOBJ old = SelectObject(mem, bmp);
        {
            gp::Graphics gr(mem);
            gr.SetSmoothingMode(gp::SmoothingModeAntiAlias);
            gr.SetTextRenderingHint(gp::TextRenderingHintClearTypeGridFit);
            gr.SetInterpolationMode(gp::InterpolationModeHighQualityBicubic);
            gr.Clear(col(0x111318));

            std::lock_guard<std::mutex> lk(mu);
            int tw = cardW() - px(16), th = imgH() - px(12);
            {
                std::lock_guard<std::mutex> tl(tmu);
                if (tw != thumbW || th != thumbH) { cache.clear(); lru.clear(); failed.clear(); thumbW = tw; thumbH = th; }
            }
            std::vector<std::wstring> need;

            gp::SolidBrush white(col(0xF2F2F2)), grey(col(0x9AA0AA)), dim(col(0x6B717C)), accent(col(0x5AA0FF));
            gp::StringFormat one;
            one.SetTrimming(gp::StringTrimmingEllipsisCharacter);
            one.SetFormatFlags(gp::StringFormatFlagsNoWrap);
            gp::StringFormat two;
            two.SetTrimming(gp::StringTrimmingEllipsisWord);

            for (int i = 0; i < int(view.size()); i++) {
                RECT rc = cardRect(i);
                if (rc.bottom < headerH()) { i += cols() - 1 - (i % cols()); continue; }
                if (rc.top > H) break;
                const Game& g = games[size_t(view[size_t(i)])];
                float x = float(rc.left), y = float(rc.top), cw = float(cardW());
                if (i == sel || i == hover) {
                    gp::GraphicsPath p;
                    roundRect(p, x - px(8), y - px(8), cw + px(16), float(cardH() + px(12)), float(px(10)));
                    gp::SolidBrush bg(col(i == sel ? 0x23324A : 0x1C2027));
                    gr.FillPath(&bg, &p);
                    if (i == sel) { gp::Pen pen(col(0x5AA0FF), float(px(2))); gr.DrawPath(&pen, &p); }
                }
                // image area
                float ix = x + px(8), iy = y + px(6), iw = float(tw), ih = float(th);
                std::shared_ptr<gp::Bitmap> t;
                if (!g.art.empty()) {
                    t = thumbFor(g.art);
                    if (!t) need.push_back(g.art);
                }
                if (t) {
                    float bw = float(t->GetWidth()), bh = float(t->GetHeight());
                    float bx = ix + (iw - bw) / 2, by = iy + (ih - bh);          // sit on the shelf
                    gp::SolidBrush shadow(col(0x000000, 110));
                    gr.FillRectangle(&shadow, bx + px(3), by + px(4), bw, bh);
                    gr.DrawImage(t.get(), bx, by, bw, bh);
                } else {
                    drawPlaceholder(gr, g, ix, iy, iw, ih);
                }
                // text
                float ty = y + imgH() + px(4);
                gp::RectF r1(x, ty, cw, float(px(36)));
                gr.DrawString(g.title.c_str(), -1, fTitle.get(), r1, &two, &white);
                ty += px(37);
                std::wstring l1 = dateString(g) + (g.tags.empty() ? L"" : L"  ·  " + g.tags);
                gr.DrawString(l1.c_str(), -1, fSmall.get(), gp::RectF(x, ty, cw, float(px(16))), &one, &grey);
                ty += px(17);
                std::wstring l2 = L"Publisher: " + (g.publisher.empty() ? std::wstring(L"Unknown") : g.publisher);
                gr.DrawString(l2.c_str(), -1, fSmall.get(), gp::RectF(x, ty, cw, float(px(16))), &one, g.publisher.empty() ? &dim : &grey);
                ty += px(16);
                std::wstring l3 = L"Developer: " + (g.developer.empty() ? std::wstring(L"Unknown") : g.developer);
                gr.DrawString(l3.c_str(), -1, fSmall.get(), gp::RectF(x, ty, cw, float(px(16))), &one, g.developer.empty() ? &dim : &grey);
            }

            // empty / scanning states
            if (view.empty()) {
                gp::StringFormat c;
                c.SetAlignment(gp::StringAlignmentCenter);
                c.SetLineAlignment(gp::StringAlignmentCenter);
                std::wstring msg;
                if (scanning) msg = L"Scanning… " + std::to_wstring(scanCount.load()) + L" games found";
                else if (self->folders_.empty()) msg = L"Your library is empty.\n\nFile → Import ROM folder…, or drop a folder onto this window.";
                else if (!search.empty()) msg = L"No games match “" + search + L"”.";
                else msg = L"No .nes or .fds files were found in the imported folders.";
                gr.DrawString(msg.c_str(), -1, fBody.get(), gp::RectF(0, float(headerH()), float(W), float(H - headerH())), &c, &grey);
            }

            // header
            gp::SolidBrush hdr(col(0x181B21));
            gr.FillRectangle(&hdr, 0, 0, W, headerH());
            gp::SolidBrush line(col(0x262A33));
            gr.FillRectangle(&line, 0, headerH() - 1, W, 1);
            float hy = float(px(18));
            gr.DrawString(L"Library", -1, fHeader.get(), gp::PointF(float(px(20)), float(px(16))), &white);
            gp::RectF lb;
            gr.MeasureString(L"Library", -1, fHeader.get(), gp::PointF(0, 0), &lb);
            std::wstring count = scanning ? L"scanning… " + std::to_wstring(scanCount.load())
                                          : std::to_wstring(view.size()) + (view.size() == games.size() ? L"" : L" of " + std::to_wstring(games.size())) + L" games";
            gr.DrawString(count.c_str(), -1, fHeaderSmall.get(), gp::PointF(float(px(28)) + lb.Width, hy + px(6)), &grey);

            // search box
            float sw = float(std::min(px(340), W / 3)), sx = (W - sw) / 2, sy = float(px(16)), sh = float(px(34));
            gp::GraphicsPath sp;
            roundRect(sp, sx, sy, sw, sh, sh / 2);
            gp::SolidBrush sbg(col(0x22262E));
            gr.FillPath(&sbg, &sp);
            gp::StringFormat vc;
            vc.SetLineAlignment(gp::StringAlignmentCenter);
            vc.SetTrimming(gp::StringTrimmingEllipsisCharacter);
            vc.SetFormatFlags(gp::StringFormatFlagsNoWrap);
            gp::RectF st(sx + px(16), sy, sw - px(32), sh);
            if (search.empty()) gr.DrawString(L"Type to search titles, publishers, developers", -1, fHeaderSmall.get(), st, &vc, &dim);
            else gr.DrawString((search + L"▏").c_str(), -1, fHeaderSmall.get(), st, &vc, &white);

            // sort control
            std::wstring sl = std::wstring(L"Sort: ") + sortName(self->sort_) + L"  ▾";
            gp::RectF sb;
            gr.MeasureString(sl.c_str(), -1, fHeaderSmall.get(), gp::PointF(0, 0), &sb);
            float rx = W - px(24) - sb.Width;
            gp::GraphicsPath rp;
            roundRect(rp, rx - px(12), sy, sb.Width + px(24), sh, float(px(8)));
            gr.FillPath(&sbg, &rp);
            gr.DrawString(sl.c_str(), -1, fHeaderSmall.get(), gp::RectF(rx, sy, sb.Width + px(4), sh), &vc, &white);
            sortRect = RECT{int(rx - px(12)), int(sy), int(rx + sb.Width + px(12)), int(sy + sh)};

            // scrollbar
            double ms = maxScroll(view.size());
            barRect = RECT{W - px(12), headerH(), W - px(2), H};
            if (ms > 0) {
                double vis = double(viewH()) / contentH(view.size());
                int bh = std::max(px(36), int(viewH() * vis));
                int by = headerH() + int((viewH() - bh) * (scroll / ms));
                thumbRect = RECT{W - px(10), by + px(2), W - px(4), by + bh - px(2)};
                gp::GraphicsPath tp;
                roundRect(tp, float(thumbRect.left), float(thumbRect.top), float(thumbRect.right - thumbRect.left),
                          float(thumbRect.bottom - thumbRect.top), float(px(3)));
                gp::SolidBrush tb(col(dragBar ? 0x8A919C : 0x4A505A));
                gr.FillPath(&tb, &tp);
            } else thumbRect = RECT{};

            // request visible thumbnails (nearest first) plus one row of look-ahead
            int last = -1;
            for (int i = 0; i < int(view.size()); i++) { if (cardRect(i).top > H) { last = i; break; } }
            if (last >= 0)
                for (int i = last; i < std::min(int(view.size()), last + cols()); i++) {
                    const Game& g = games[size_t(view[size_t(i)])];
                    if (!g.art.empty() && !thumbFor(g.art)) need.push_back(g.art);
                }
            {
                std::lock_guard<std::mutex> tl(tmu);
                // the loader pops from the back: first visible card last in the list
                want.assign(need.rbegin(), need.rend());
            }
            tcv.notify_one();
        }
        BitBlt(dc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
    }
};

// ====================================================================== LibraryView
LibraryView::LibraryView() : d_(std::make_unique<Impl>()) { d_->self = this; }
LibraryView::~LibraryView() { shutdown(); }

void LibraryView::init(HWND hwnd, const std::wstring& assetsDir, const std::wstring& iniPath) {
    initCrc();
    hwnd_ = hwnd;
    ini_ = iniPath;
    d_->hwnd = hwnd;
    d_->assets = assetsDir;
    std::wstring dir = iniPath.substr(0, iniPath.find_last_of(L"\\/"));
    d_->cachePath = dir + L"\\library_crc.cache";
    gp::GdiplusStartupInput si;
    gp::GdiplusStartup(&d_->gdipToken, &si, nullptr);
    HDC wdc = GetDC(hwnd);
    int dpi = GetDeviceCaps(wdc, LOGPIXELSX);
    ReleaseDC(hwnd, wdc);
    d_->dpi = dpi > 0 ? dpi / 96.0f : 1.0f;
    d_->makeFonts();
    sort_ = Sort(std::clamp<int>(GetPrivateProfileIntW(L"library", L"sort", 0, ini_.c_str()), 0, int(Sort::Count) - 1));
    int n = GetPrivateProfileIntW(L"library", L"folders", 0, ini_.c_str());
    for (int i = 0; i < n; i++) {
        wchar_t buf[2048];
        GetPrivateProfileStringW(L"library", (L"folder" + std::to_wstring(i)).c_str(), L"", buf, 2048, ini_.c_str());
        if (buf[0]) folders_.push_back(buf);
    }
    d_->thumbThread = std::thread([this] { d_->thumbLoop(); });
    if (!folders_.empty()) d_->startScan(folders_);
}

void LibraryView::shutdown() {
    if (!d_) return;
    d_->stop = true;
    d_->tcv.notify_all();
    if (d_->scanThread.joinable()) d_->scanThread.join();
    if (d_->thumbThread.joinable()) d_->thumbThread.join();
    {
        std::lock_guard<std::mutex> lk(d_->tmu);
        d_->cache.clear();
        d_->lru.clear();
    }
    d_->fTitle.reset(); d_->fBody.reset(); d_->fSmall.reset(); d_->fHeader.reset(); d_->fHeaderSmall.reset();
    d_->family.reset();
    if (d_->gdipToken) { gp::GdiplusShutdown(d_->gdipToken); d_->gdipToken = 0; }
}

static void saveFolders(const std::wstring& ini, const std::vector<std::wstring>& f) {
    WritePrivateProfileStringW(L"library", L"folders", std::to_wstring(f.size()).c_str(), ini.c_str());
    for (size_t i = 0; i < f.size(); i++)
        WritePrivateProfileStringW(L"library", (L"folder" + std::to_wstring(i)).c_str(), f[i].c_str(), ini.c_str());
}

void LibraryView::addFolder(const std::wstring& dir) {
    for (auto& f : folders_) if (_wcsicmp(f.c_str(), dir.c_str()) == 0) { rescan(); return; }
    folders_.push_back(dir);
    saveFolders(ini_, folders_);
    rescan();
}

void LibraryView::clearFolders() {
    folders_.clear();
    saveFolders(ini_, folders_);
    rescan();
}

void LibraryView::rescan() { d_->startScan(folders_); InvalidateRect(hwnd_, nullptr, FALSE); }

void LibraryView::setSort(Sort s) {
    sort_ = s;
    WritePrivateProfileStringW(L"library", L"sort", std::to_wstring(int(s)).c_str(), ini_.c_str());
    {
        std::lock_guard<std::mutex> lk(d_->mu);
        d_->rebuildView();
        d_->sel = 0;
        d_->scroll = 0;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

size_t LibraryView::gameCount() { std::lock_guard<std::mutex> lk(d_->mu); return d_->games.size(); }

void LibraryView::paint(HDC dc, int w, int h) { d_->paint(dc, w, h); }

void LibraryView::onSize(int w, int h) {
    std::lock_guard<std::mutex> lk(d_->mu);
    d_->w = w; d_->h = h;
    d_->scroll = std::clamp(d_->scroll, 0.0, d_->maxScroll(d_->view.size()));
}

bool LibraryView::onKey(WPARAM vk) {
    std::wstring launch;
    {
        std::lock_guard<std::mutex> lk(d_->mu);
        int n = int(d_->view.size()), c = d_->cols();
        int s = d_->sel;
        int rowsVisible = std::max(1, d_->viewH() / d_->rowH());
        switch (vk) {
        case VK_LEFT: s--; break;
        case VK_RIGHT: s++; break;
        case VK_UP: s -= c; break;
        case VK_DOWN: s += c; break;
        case VK_PRIOR: s -= c * rowsVisible; break;
        case VK_NEXT: s += c * rowsVisible; break;
        case VK_HOME: s = 0; break;
        case VK_END: s = n - 1; break;
        case VK_RETURN:
            if (s >= 0 && s < n) launch = d_->games[size_t(d_->view[size_t(s)])].path;
            break;
        case VK_BACK:
            if (d_->search.empty()) return true;
            d_->search.pop_back();
            d_->rebuildView();
            d_->sel = 0; d_->scroll = 0;
            break;
        case VK_ESCAPE:
            if (d_->search.empty()) return false;
            d_->search.clear();
            d_->rebuildView();
            break;
        case VK_TAB: {
            int next = (int(sort_) + ((GetKeyState(VK_SHIFT) & 0x8000) ? int(Sort::Count) - 1 : 1)) % int(Sort::Count);
            sort_ = Sort(next);
            WritePrivateProfileStringW(L"library", L"sort", std::to_wstring(next).c_str(), ini_.c_str());
            d_->rebuildView();
            d_->sel = 0; d_->scroll = 0;
            break;
        }
        default: return false;
        }
        if (n > 0) {
            d_->sel = std::clamp(s, 0, n - 1);
            d_->ensureVisible(d_->sel);
        }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
    if (!launch.empty() && onLaunch) onLaunch(launch);
    return true;
}

bool LibraryView::onChar(wchar_t c) {
    if (c < 32 || c == 127) return false;
    {
        std::lock_guard<std::mutex> lk(d_->mu);
        d_->search += c;
        d_->rebuildView();
        d_->sel = 0; d_->scroll = 0;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
    return true;
}

void LibraryView::onWheel(int delta) {
    {
        std::lock_guard<std::mutex> lk(d_->mu);
        d_->scroll = std::clamp(d_->scroll - delta / 120.0 * d_->rowH() * 0.6, 0.0, d_->maxScroll(d_->view.size()));
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void LibraryView::onMouseMove(int x, int y) {
    std::lock_guard<std::mutex> lk(d_->mu);
    if (d_->dragBar) {
        double ms = d_->maxScroll(d_->view.size());
        int bh = d_->thumbRect.bottom - d_->thumbRect.top + d_->px(4);
        double track = std::max(1, d_->viewH() - bh);
        d_->scroll = std::clamp((y - d_->dragOffset - d_->headerH()) / track * ms, 0.0, ms);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    int hv = d_->hit(x, y);
    if (hv != d_->hover) { d_->hover = hv; InvalidateRect(hwnd_, nullptr, FALSE); }
}

void LibraryView::onMouseLeave() {
    std::lock_guard<std::mutex> lk(d_->mu);
    if (d_->hover != -1) { d_->hover = -1; InvalidateRect(hwnd_, nullptr, FALSE); }
}

void LibraryView::onMouseDown(int x, int y) {
    POINT p{x, y};
    bool sortHit = PtInRect(&d_->sortRect, p);
    {
        std::lock_guard<std::mutex> lk(d_->mu);
        if (!sortHit && PtInRect(&d_->barRect, p) && d_->thumbRect.bottom > d_->thumbRect.top) {
            d_->dragBar = true;
            if (PtInRect(&d_->thumbRect, p)) d_->dragOffset = y - d_->thumbRect.top + d_->px(2);
            else d_->dragOffset = (d_->thumbRect.bottom - d_->thumbRect.top) / 2;
            SetCapture(hwnd_);
        } else if (!sortHit) {
            int i = d_->hit(x, y);
            if (i >= 0) d_->sel = i;
        }
    }
    if (sortHit && onSortMenu) onSortMenu(d_->sortRect.left, d_->sortRect.bottom);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void LibraryView::onMouseUp(int, int) {
    if (d_->dragBar) { d_->dragBar = false; ReleaseCapture(); InvalidateRect(hwnd_, nullptr, FALSE); }
}

void LibraryView::onDoubleClick(int x, int y) {
    std::wstring launch;
    {
        std::lock_guard<std::mutex> lk(d_->mu);
        int i = d_->hit(x, y);
        if (i >= 0) { d_->sel = i; launch = d_->games[size_t(d_->view[size_t(i)])].path; }
    }
    if (!launch.empty() && onLaunch) onLaunch(launch);
}

} // namespace lib
