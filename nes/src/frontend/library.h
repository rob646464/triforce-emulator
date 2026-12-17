// Game library: scans ROM folders, matches each file against the libretro
// metadata (No-Intro name, then CRC32), resolves box art, and draws a sortable,
// searchable grid of cards with GDI+.
#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace lib {

struct Game {
    std::wstring path;
    std::wstring fileStem;      // No-Intro name when the set is No-Intro named
    std::wstring title;         // "The Legend of Zelda"
    std::wstring tags;          // "USA · Rev 1"
    std::wstring publisher, developer, genre;
    int year = 0, month = 0, day = 0;
    bool fds = false;
    bool matched = false;       // found in the metadata DB
    std::wstring art;           // box art (or title screen) PNG, empty if none
    std::wstring sortKey;       // lower-case No-Intro name
};

enum class Sort { Title, TitleDesc, DateOldest, DateNewest, Publisher, Developer, Genre, Count };
const wchar_t* sortName(Sort s);

class LibraryView {
public:
    LibraryView();
    ~LibraryView();
    // assetsDir holds library/{nes,fds}.tsv and art/{nes,fds}/Named_{Boxarts,Titles}.
    void init(HWND hwnd, const std::wstring& assetsDir, const std::wstring& iniPath);
    void shutdown();

    // Folders (persisted in the ini). Rescans on a worker thread.
    void addFolder(const std::wstring& dir);
    void clearFolders();
    void rescan();
    const std::vector<std::wstring>& folders() const { return folders_; }

    void setSort(Sort s);
    Sort sort() const { return sort_; }

    // Window plumbing (UI thread).
    void paint(HDC dc, int w, int h);
    void onSize(int w, int h);
    bool onKey(WPARAM vk);                 // true if handled
    bool onChar(wchar_t c);
    void onWheel(int delta);
    void onMouseMove(int x, int y);
    void onMouseDown(int x, int y);
    void onMouseUp(int x, int y);
    void onDoubleClick(int x, int y);
    void onMouseLeave();
    bool wantsArrowCursor() const { return true; }

    std::function<void(const std::wstring& path)> onLaunch;
    std::function<void(int x, int y)> onSortMenu;     // show the sort popup at client (x, y)

    size_t gameCount();

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
    std::vector<std::wstring> folders_;
    Sort sort_ = Sort::Title;
    HWND hwnd_ = nullptr;
    std::wstring ini_;
};

} // namespace lib
