#include "taskbar_bar.h"
namespace {
bool isShellFlyout(HWND w, HMONITOR mon) {
    if (!w)
        return false;
    if (MonitorFromWindow(w, MONITOR_DEFAULTTONULL) != mon)
        return false;
    wchar_t cls[128]{};
    GetClassNameW(w, cls, 128);
    View name(cls);
    if (name == L"XamlExplorerHostIslandWindow" || name == L"NotifyIconOverflowWindow" ||
        name == L"TopLevelWindowForOverflowXamlIsland")
        return true;
    if (name != L"Windows.UI.Core.CoreWindow")
        return false;
    // Distinguish actual Windows Start/Search/Shell CoreWindow hosts from normal UWP apps
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (!pid)
        return false;
    Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!proc)
        return false;
    Str exe(32768, 0);
    DWORD len = DWORD(exe.size());
    if (!QueryFullProcessImageNameW(proc.get(), 0, exe.data(), &len))
        return false;
    exe.resize(len);
    auto slash = exe.find_last_of(L"\\/");
    Str file = slash == Str::npos ? exe : exe.substr(slash + 1);
    return !_wcsicmp(file.c_str(), L"StartMenuExperienceHost.exe") ||
           !_wcsicmp(file.c_str(), L"ShellExperienceHost.exe") ||
           !_wcsicmp(file.c_str(), L"SearchHost.exe") ||
           !_wcsicmp(file.c_str(), L"SearchApp.exe");
}
void raiseAboveTray(HWND win, HWND tray) {
    HWND above = GetWindow(tray, GW_HWNDPREV);
    HWND after = (above && above != win && (GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TOPMOST))
                     ? above
                     : HWND_TOPMOST;
    if (!SetWindowPos(win, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) &&
        after != HWND_TOPMOST)
        SetWindowPos(win, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}
bool isAboveTray(HWND tray, HWND bar) {
    int guard = 512;
    for (HWND w = GetWindow(tray, GW_HWNDPREV); w && guard--; w = GetWindow(w, GW_HWNDPREV))
        if (w == bar)
            return true;
    return false;
}
bool isShellClass(HWND w) {
    wchar_t name[128]{};
    GetClassNameW(w, name, 128);
    for (auto cls :
         {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"Progman", L"WorkerW", L"NotifyIconOverflowWindow",
          L"XamlExplorerHostIslandWindow", L"EdgeUiInputTopWndClass",
          L"DummyDWMListenerWindow", L"TopLevelWindowForOverflowXamlIsland", L"LogiBatteryBar", L"#32768"})
        if (View(name) == cls)
            return true;
    return false;
}
bool getWindowVisualRect(HWND w, RECT& r) {
    if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) &&
        r.right > r.left && r.bottom > r.top)
        return true;
    return GetWindowRect(w, &r) && r.right > r.left && r.bottom > r.top;
}
bool coversMonitor(const RECT& r, const RECT& m) {
    return r.left <= m.left + 2 && r.top <= m.top + 2 && r.right >= m.right - 2 && r.bottom >= m.bottom - 2;
}
bool isFullscreenWindow(HWND w, HWND tray, HWND bar, RECT m) {
    if (!w || w == tray || w == bar || !IsWindowVisible(w) || IsIconic(w))
        return false;
    LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
    if (ex & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW))
        return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked)
        return false;
    if (isShellClass(w))
        return false;
    RECT r{};
    return getWindowVisualRect(w, r) && coversMonitor(r, m);
}
bool fullscreen(HWND tray, HWND bar, HMONITOR mon, RECT m, bool& aboveTray) {
    aboveTray = isAboveTray(tray, bar);
    HWND fg = GetForegroundWindow();
    if (fg == tray || isShellFlyout(fg, mon))
        return false;

    // If the active foreground window on THIS monitor is an ordinary non-fullscreen app
    // (and not a dialog owned by a fullscreen window on this monitor), the taskbar is visible.
    if (fg && fg != bar && IsWindowVisible(fg) && !IsIconic(fg) && !isShellClass(fg) &&
        MonitorFromWindow(fg, MONITOR_DEFAULTTONULL) == mon) {
        if (isFullscreenWindow(fg, tray, bar, m))
            return true;
        HWND root = GetAncestor(fg, GA_ROOTOWNER);
        if (root && root != fg && isFullscreenWindow(root, tray, bar, m))
            return true;
        LONG_PTR fgEx = GetWindowLongPtrW(fg, GWL_EXSTYLE);
        if (!(fgEx & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)))
            return false;
    }

    // Walk top-level windows top-to-bottom for multi-monitor fullscreen apps (e.g., PPT/game on this
    // monitor while another monitor has focus), ignoring non-activating/tool overlays and wallpaper hosts.
    int guard = 1024;
    for (HWND w = GetTopWindow(nullptr); w && guard--; w = GetWindow(w, GW_HWNDNEXT)) {
        if (w == tray || w == bar || !IsWindowVisible(w) || IsIconic(w))
            continue;
        LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if (ex & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW))
            continue;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked)
            continue;
        if (isShellClass(w) || isShellFlyout(w, mon))
            continue;
        RECT r{};
        if (!getWindowVisualRect(w, r))
            continue;
        if (r.right - r.left < 200 || r.bottom - r.top < 200)
            continue;
        if (coversMonitor(r, m))
            return true;
        if (!(ex & WS_EX_TOPMOST) && MonitorFromWindow(w, MONITOR_DEFAULTTONULL) == mon) {
            HWND root = GetAncestor(w, GA_ROOTOWNER);
            if (!root || root == w || !isFullscreenWindow(root, tray, bar, m))
                return false;
        }
    }
    return false;
}
struct DockRange {
    LONG left, right, base;
    // Keep the default pixel offset exact. Compress only the far end of oversized trays.
    static LONG mapGap(LONG v, LONG limit, LONG extent, bool encode) {
        if (extent <= limit || v <= limit / 2)
            return v;
        LONG mid = limit / 2;
        return mid + MulDiv(v - mid, (encode ? limit : extent) - mid, (encode ? extent : limit) - mid);
    }
    LONG convert(LONG v, bool encode) const {
        return v < 0 ? -mapGap(-v, 400, right - base, encode) : mapGap(v, 8000, base - left, encode);
    }
    LONG x(int gap) const { return std::clamp(base - convert(gap, false), left, right); }
    int gap(LONG pos) const {
        return int(std::clamp(convert(base - std::clamp(pos, left, right), true), -400L, 8000L));
    }
};
} // namespace
TaskbarBar::TaskbarBar(HWND owner, Settings& s) : parent(owner), settings(s) {
    WNDCLASSW wc{};
    wc.hInstance = instance();
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"LogiBatteryBar";
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    RegisterClassW(&wc);
    bar = Window(CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                                 wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance(),
                                 nullptr));
    if (!bar)
        return;
    SetWindowLongPtrW(bar.get(), GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    tooltip = Window(CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr,
                                     WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, bar.get(),
                                     nullptr, instance(), nullptr));
    TTTOOLINFOW t{};
    t.cbSize = sizeof t;
    t.hwnd = bar.get();
    t.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    t.uId = UINT_PTR(bar.get());
    t.lpszText = tip.data();
    SendMessageW(tooltip.get(), TTM_ADDTOOLW, 0, LPARAM(&t));
    SendMessageW(tooltip.get(), TTM_SETMAXTIPWIDTH, 0, 600);
    SendMessageW(tooltip.get(), TTM_SETDELAYTIME, TTDT_INITIAL, 300);
    SetTimer(bar.get(), 1, 400, nullptr);
}
void TaskbarBar::update(Devices devices, Str text) {
    if (!bar)
        return;
    items = std::move(devices);
    tip = std::move(text);
    TTTOOLINFOW t{};
    t.cbSize = sizeof t;
    t.hwnd = bar.get();
    t.uFlags = TTF_IDISHWND;
    t.uId = UINT_PTR(bar.get());
    t.lpszText = tip.data();
    SendMessageW(tooltip.get(), TTM_UPDATETIPTEXTW, 0, LPARAM(&t));
    dock(true);
}
void TaskbarBar::redraw() {
    auto bmp = renderBar(items, height, settings, hover);
    width = int(bmp->GetWidth());
    bh = int(bmp->GetHeight());
    BITMAPINFO bi{};
    auto& hdr = bi.bmiHeader;
    hdr.biSize = sizeof hdr;
    hdr.biPlanes = 1;
    hdr.biBitCount = 32;
    hdr.biWidth = width;
    hdr.biHeight = -bh;
    void* pixels = nullptr;
    MemoryDC dc(CreateCompatibleDC(nullptr));
    BitmapHandle dib(CreateDIBSection(dc.get(), &bi, DIB_RGB_COLORS, &pixels, nullptr, 0));
    if (!dc || !dib || !pixels)
        return;
    Gdiplus::BitmapData data{};
    Gdiplus::Rect rect(0, 0, width, bh);
    if (bmp->LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &data) != Gdiplus::Ok)
        return;
    for (int y = 0; y < bh; y++)
        memcpy(static_cast<BYTE*>(pixels) + y * width * 4, static_cast<BYTE*>(data.Scan0) + y * data.Stride,
               size_t(width) * 4);
    bmp->UnlockBits(&data);
    Selection selected(dc.get(), dib.get());
    SIZE size{width, bh};
    POINT src{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(bar.get(), nullptr, nullptr, &size, dc.get(), &src, 0, &blend, ULW_ALPHA);
}
void TaskbarBar::dock(bool force) {
    HWND win = bar.get(), tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    RECT r{};
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    HMONITOR mon = tray ? MonitorFromWindow(tray, MONITOR_DEFAULTTONEAREST) : nullptr;
    bool aboveTray = false;
    if (!settings.ShowTaskbarBar || !tray || !IsWindowVisible(tray) || !GetWindowRect(tray, &r) ||
        !mon || !GetMonitorInfoW(mon, &mi) ||
        r.top >= mi.rcMonitor.bottom - 6 || r.bottom <= mi.rcMonitor.top + 6 || r.bottom <= r.top ||
        fullscreen(tray, win, mon, mi.rcMonitor, aboveTray)) {
        if (IsWindowVisible(win)) {
            ShowWindow(win, SW_HIDE);
            hover = false;
        }
        return;
    }
    int target = std::clamp(int(r.bottom - r.top), 30, 120);
    if (force || target != height || !IsWindowVisible(win)) {
        height = target;
        redraw();
    }
    RECT notify{};
    auto child = FindWindowExW(tray, nullptr, L"TrayNotifyWnd", nullptr);
    LONG anchor = child && GetWindowRect(child, &notify) && notify.left > r.left
                      ? notify.left
                      : r.right - MulDiv(240, height, 48);
    DockRange range{r.left + 4, std::max(r.left + 4, r.right - width - 4), anchor - width};
    LONG x = range.x(settings.BarGapFromTray), y = r.top + (r.bottom - r.top - bh) / 2;
    if (drag && moved) {
        POINT p{};
        GetCursorPos(&p);
        x = std::clamp(origin + p.x - start, range.left, range.right);
        settings.BarGapFromTray = range.gap(x);
    }
    RECT cur{};
    if (!GetWindowRect(win, &cur) || cur.left != x || cur.top != y || cur.right - x != width ||
        cur.bottom - y != bh)
        SetWindowPos(win, HWND_TOPMOST, x, y, width, bh, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    else if (!IsWindowVisible(win)) {
        ShowWindow(win, SW_SHOWNOACTIVATE);
        if (!aboveTray)
            raiseAboveTray(win, tray);
    } else if (!aboveTray) {
        GUITHREADINFO info{};
        info.cbSize = sizeof info;
        bool inMenu = GetGUIThreadInfo(0, &info) && (info.flags & GUI_INMENUMODE);
        if (!inMenu && !isShellFlyout(GetForegroundWindow(), mon))
            raiseAboveTray(win, tray);
    }
}
void TaskbarBar::afterMenu() {
    if (!bar)
        return;
    dock(false);
    SetTimer(bar.get(), 2, 60, nullptr);
}
void TaskbarBar::mouse(UINT msg) {
    POINT p{};
    GetCursorPos(&p);
    HWND win = bar.get();
    if (msg == WM_LBUTTONDOWN) {
        leftDown = true;
        moved = false;
        if (!settings.LockBarPosition) {
            RECT r{};
            GetWindowRect(win, &r);
            origin = r.left;
            start = p.x;
            drag = true;
            SetCapture(win);
        }
    } else if (msg == WM_RBUTTONDOWN) {
        rightDown = true;
    } else if (msg == WM_MOUSEMOVE) {
        if (!hover) {
            hover = true;
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, win, 0};
            TrackMouseEvent(&t);
            redraw();
        }
        if (drag && (moved || std::abs(p.x - start) >= 4)) {
            moved = true;
            dock(false);
        }
    } else if (msg == WM_MOUSELEAVE) {
        if (!drag) {
            leftDown = rightDown = false;
            if (hover) {
                hover = false;
                redraw();
            }
        }
    } else if (msg == WM_CAPTURECHANGED) {
        if (drag && moved)
            PostMessageW(parent, WM_SETTINGS_CHANGED, 0, 0);
        drag = moved = leftDown = rightDown = false;
    } else if (msg == WM_LBUTTONUP) {
        bool wasDown = std::exchange(leftDown, false);
        bool save = drag && moved;
        drag = moved = false;
        if (GetCapture() == win)
            ReleaseCapture();
        if (!wasDown && !save)
            return;
        if (hover) {
            hover = false;
            redraw();
        }
        SendMessageW(tooltip.get(), TTM_POP, 0, 0);
        PostMessageW(parent, save ? WM_SETTINGS_CHANGED : WM_BAR_MENU, WPARAM(p.x), LPARAM(p.y));
    } else if (msg == WM_RBUTTONUP) {
        bool wasDown = std::exchange(rightDown, false);
        if (!wasDown || drag)
            return;
        if (hover) {
            hover = false;
            redraw();
        }
        SendMessageW(tooltip.get(), TTM_POP, 0, 0);
        PostMessageW(parent, WM_BAR_MENU, WPARAM(p.x), LPARAM(p.y));
    }
}
LRESULT CALLBACK TaskbarBar::proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto self = reinterpret_cast<TaskbarBar*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (self)
        switch (msg) {
        case WM_TIMER:
            if (wp == 2)
                KillTimer(w, 2);
            self->dock(false);
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_CAPTURECHANGED:
            self->mouse(msg);
            return 0;
        case WM_CLOSE:
            return 0;
        }
    return DefWindowProcW(w, msg, wp, lp);
}
