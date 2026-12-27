#pragma once
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <objidl.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <map>
#include <set>
#include <vector>
#include <string>
#include <utility>
#include <thread>
#include <mutex>
#include <atomic>
#include <optional>
#include "../resources/resource.h"

using Str = std::wstring;
using View = std::wstring_view;
template <class T, auto Close> class Owner {
    T value{};

  public:
    Owner() = default;
    explicit Owner(T p) : value(p == reinterpret_cast<T>(INVALID_HANDLE_VALUE) ? nullptr : p) {}
    Owner(const Owner&) = delete;
    Owner& operator=(const Owner&) = delete;
    Owner(Owner&& o) noexcept : value(std::exchange(o.value, nullptr)) {}
    Owner& operator=(Owner&& o) noexcept {
        std::swap(value, o.value);
        return *this;
    }
    ~Owner() {
        if (value)
            Close(value);
    }
    T get() const { return value; }
    explicit operator bool() const { return value != nullptr; }
    T release() { return std::exchange(value, nullptr); }
};
using Handle = Owner<HANDLE, CloseHandle>;
inline bool deleteByHandle(HANDLE file) {
    FILE_DISPOSITION_INFO disposition{TRUE};
    return SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof disposition) != FALSE;
}
using Icon = Owner<HICON, DestroyIcon>;
using BitmapHandle = Owner<HBITMAP, DeleteObject>;
using MemoryDC = Owner<HDC, DeleteDC>;
using BrushHandle = Owner<HBRUSH, DeleteObject>;
using FontHandle = Owner<HFONT, DeleteObject>;
using Menu = Owner<HMENU, DestroyMenu>;
using Window = Owner<HWND, DestroyWindow>;
struct Selection {
    HDC dc;
    HGDIOBJ old;
    Selection(HDC h, HGDIOBJ obj) : dc(h), old(SelectObject(h, obj)) {}
    ~Selection() {
        if (old)
            SelectObject(dc, old);
    }
    Selection(const Selection&) = delete;
};
inline HINSTANCE instance() {
    return GetModuleHandleW(nullptr);
}
inline HICON appIcon() {
    return LoadIconW(instance(), MAKEINTRESOURCEW(IDI_APP));
} // shared
inline Str hex(unsigned n, int digits = 2) {
    wchar_t s[16];
    swprintf_s(s, L"%0*X", digits, n);
    return s;
}
inline Str wide(std::string_view v) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, v.data(), int(v.size()), nullptr, 0);
    Str out(n, 0);
    if (n)
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, v.data(), int(v.size()), out.data(), n);
    return out;
}
inline std::string utf8(View v) {
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, v.data(), int(v.size()), nullptr, 0, nullptr,
                                nullptr);
    std::string out(n, 0);
    if (n)
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, v.data(), int(v.size()), out.data(), n, nullptr,
                            nullptr);
    return out;
}
struct LessId {
    bool operator()(const Str& a, const Str& b) const { return _wcsicmp(a.c_str(), b.c_str()) < 0; }
};
inline Str folder(const Str& p) {
    return p.substr(0, p.find_last_of(L"\\/") + 1);
}
inline Str exePath() {
    Str p(32768, 0);
    p.resize(GetModuleFileNameW(nullptr, p.data(), DWORD(p.size())));
    return p;
}
inline DWORD idleTime() {
    LASTINPUTINFO i{sizeof(i), 0};
    return GetLastInputInfo(&i) ? GetTickCount() - i.dwTime : 0;
}
inline void warn(const Str& s) {
    MessageBoxW(nullptr, s.c_str(), L"LogiBatteryTray v2.6.1",
                MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
}
