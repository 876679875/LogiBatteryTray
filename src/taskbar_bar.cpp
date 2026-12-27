#include "taskbar_bar.h"
namespace {
constexpr UINT WM_DOCK_SYNC = WM_APP + 10;
// Out-of-context events are delivered on the UI thread that installed the hooks.
thread_local TaskbarBar* eventTarget = nullptr;

bool hasWindowClass(HWND w, std::initializer_list<View> classes) {
    wchar_t name[128]{};
    if (!w || !GetClassNameW(w, name, 128))
        return false;
    return std::find(classes.begin(), classes.end(), View(name)) != classes.end();
}
bool isStartMenuClass(HWND w) {
    return hasWindowClass(w, {L"START8", L"DV2ControlHost", L"ImmersiveLauncher",
                              L"OpenShell.CStartMenu", L"ClassicStartMenu.CStartMenu"});
}
bool isShellUiProcess(HWND w) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (!pid)
        return false;
    Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!proc)
        return false;
    wchar_t path[1024];
    wchar_t* exe = path;
    Str longPath;
    DWORD len = DWORD(std::size(path));
    if (!QueryFullProcessImageNameW(proc.get(), 0, exe, &len)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            return false;
        longPath.resize(32768);
        exe = longPath.data();
        len = DWORD(longPath.size());
        if (!QueryFullProcessImageNameW(proc.get(), 0, exe, &len))
            return false;
    }
    auto slash = View(exe, len).find_last_of(L"\\/");
    const auto* file = slash == View::npos ? exe : exe + slash + 1;
    static constexpr const wchar_t* names[] = {
        L"StartMenuExperienceHost.exe", L"ShellExperienceHost.exe", L"ShellHost.exe", L"SearchHost.exe",
        L"SearchApp.exe", L"Start11_64.exe", L"Start11.exe", L"Start10_64.exe", L"Start10.exe",
        L"Start8_64.exe", L"Start8.exe", L"StartMenu.exe", L"StartIsBackCfg.exe"};
    return std::any_of(std::begin(names), std::end(names),
                       [file](auto name) { return !_wcsicmp(file, name); });
}
bool isOverflowFlyout(HWND w) {
    return hasWindowClass(w, {L"NotifyIconOverflowWindow", L"TopLevelWindowForOverflowXamlIsland"});
}
bool isAboveTray(HWND tray, HWND bar) {
    if (!tray || !bar || tray == bar)
        return false;
    int guard = 16384;
    for (HWND w = GetTopWindow(nullptr); w && guard--; w = GetWindow(w, GW_HWNDNEXT)) {
        if (w == bar)
            return true;
        if (w == tray)
            return false;
    }
    return false;
}
void raiseAboveTray(HWND win, HWND tray) {
    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    HWND above = GetWindow(tray, GW_HWNDPREV);
    if (above == win)
        return;
    if (above && (GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
        // A higher shell band can make SetWindowPos succeed without moving us above the tray.
        if (SetWindowPos(win, above, 0, 0, 0, 0, flags) && isAboveTray(tray, win))
            return;
    }
    SetWindowPos(win, HWND_TOPMOST, 0, 0, 0, 0, flags);
}
bool isShellClass(HWND w) {
    return isStartMenuClass(w) ||
           hasWindowClass(w, {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"Progman", L"WorkerW",
                              L"NotifyIconOverflowWindow", L"XamlExplorerHostIslandWindow",
                              L"EdgeUiInputTopWndClass", L"DummyDWMListenerWindow",
                              L"TopLevelWindowForOverflowXamlIsland", L"LogiBatteryBar", L"#32768"});
}
bool getWindowVisualRect(HWND w, RECT& r) {
    if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) &&
        r.right > r.left && r.bottom > r.top)
        return true;
    return GetWindowRect(w, &r) && r.right > r.left && r.bottom > r.top;
}
bool coversRect(const RECT& r, const RECT& target) {
    return r.left <= target.left + 2 && r.top <= target.top + 2 &&
           r.right >= target.right - 2 && r.bottom >= target.bottom - 2;
}
bool isTransparentOverlay(HWND w, LONG_PTR exStyle) {
    if (exStyle & WS_EX_TRANSPARENT)
        return true;
    RECT rgn{};
    if (GetWindowRgnBox(w, &rgn) == NULLREGION)
        return true;
    if (exStyle & WS_EX_LAYERED) {
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(w, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0)
            return true;
        constexpr LONG_PTR passiveOverlay = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        if ((exStyle & passiveOverlay) == passiveOverlay)
            return true;
    }
    return false;
}
// Mirror Shell_TrayWnd's actual Z-order occlusion on its own monitor:
// Explorer hides the primary taskbar behind fullscreen apps (both topmost and non-topmost) by
// placing Shell_TrayWnd below them in ZBID_DESKTOP, and reveals it (e.g. on Win key or windowed
// focus) by raising Shell_TrayWnd above them. Scanning only windows above `tray` keeps the bar
// strictly in sync with the primary taskbar even when secondary taskbars or apps are clicked.
bool taskbarOccluded(HWND tray, HWND bar, RECT monitorRect, RECT trayRect) {
    const bool trayTopmost = (GetWindowLongPtrW(tray, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    int guard = 16384;
    for (HWND w = GetTopWindow(nullptr); w && guard--; w = GetWindow(w, GW_HWNDNEXT)) {
        if (w == tray)
            return false;
        if (w == bar || !IsWindowVisible(w) || IsIconic(w))
            continue;
        if (isTransparentOverlay(w, GetWindowLongPtrW(w, GWL_EXSTYLE)))
            continue;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked)
            continue;
        RECT r{};
        if (!getWindowVisualRect(w, r))
            continue;
        if (!coversRect(r, monitorRect) && !(!trayTopmost && coversRect(r, trayRect)))
            continue;
        if (isShellClass(w) || isShellUiProcess(w))
            continue;
        return true;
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
    BOOL disable = TRUE;
    DwmSetWindowAttribute(bar.get(), DWMWA_TRANSITIONS_FORCEDISABLED, &disable, sizeof disable);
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
    eventTarget = this;
    foregroundHook = watch(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND);
    minimizeHook = watch(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND);
    visibilityHook = watch(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE);
    cloakHook = watch(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED);
    reorderHook = watch(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER);
    SetTimer(bar.get(), 1, 100, nullptr);
}
TaskbarBar::~TaskbarBar() {
    if (eventTarget == this)
        eventTarget = nullptr;
    if (bar)
        SetWindowLongPtrW(bar.get(), GWLP_USERDATA, 0);
}
TaskbarBar::EventHook TaskbarBar::watch(DWORD first, DWORD last, DWORD pid, DWORD thread) {
    return EventHook(SetWinEventHook(first, last, nullptr, onWinEvent, pid, thread,
                                     WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
}
void CALLBACK TaskbarBar::onWinEvent(HWINEVENTHOOK, DWORD event, HWND w, LONG object, LONG child,
                                     DWORD, DWORD) {
    auto self = eventTarget;
    if (!self || self->syncQueued || !self->settings.ShowTaskbarBar)
        return;
    // Top-level Z-order changes (including Explorer promoting/demoting Shell_TrayWnd) report
    // EVENT_OBJECT_REORDER on GetDesktopWindow() with OBJID_CLIENT rather than OBJID_WINDOW.
    if (event == EVENT_OBJECT_REORDER) {
        if (w && w != GetDesktopWindow() && w != self->watchedTray)
            return;
    } else if (event >= EVENT_OBJECT_CREATE) {
        if (!w || object != OBJID_WINDOW || child != CHILDID_SELF)
            return;
        if (event == EVENT_OBJECT_LOCATIONCHANGE && w != self->watchedTray && w != self->watchedFg)
            return;
    }
    self->syncQueued = PostMessageW(self->bar.get(), WM_DOCK_SYNC, 0, 0) != FALSE;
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
    if (drag && !(GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000))
        endDrag(moved);
    if (tray != watchedTray) {
        locationHook = EventHook{};
        watchedTray = nullptr;
        if (tray) {
            DWORD trayPid = 0;
            DWORD thread = GetWindowThreadProcessId(tray, &trayPid);
            if (thread && trayPid) {
                locationHook = watch(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, trayPid, thread);
                if (locationHook)
                    watchedTray = tray;
            }
        }
    }
    HWND fg = GetForegroundWindow();
    if (fg == win || fg == tray)
        fg = nullptr;
    if (fg != watchedFg) {
        fgLocationHook = EventHook{};
        watchedFg = nullptr;
        if (fg) {
            DWORD fgPid = 0;
            DWORD thread = GetWindowThreadProcessId(fg, &fgPid);
            if (thread && fgPid) {
                fgLocationHook = watch(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, fgPid, thread);
                if (fgLocationHook)
                    watchedFg = fg;
            }
        }
    }
    RECT r{};
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    bool visible = settings.ShowTaskbarBar && tray && IsWindowVisible(tray) && GetWindowRect(tray, &r) &&
                   r.bottom > r.top && r.right > r.left;
    if (visible) {
        bool supportedNow = r.bottom - r.top <= r.right - r.left;
        if (horizontal != supportedNow) {
            horizontal = supportedNow;
            if (parent)
                PostMessageW(parent, WM_BAR_SUPPORT_CHANGED, 0, 0);
        }
        auto mon = MonitorFromWindow(tray, MONITOR_DEFAULTTONEAREST);
        const auto& m = mi.rcMonitor;
        if (GetMonitorInfoW(mon, &mi) && r.left >= m.left - 1 && r.top >= m.top - 1 &&
            r.right <= m.right + 1 && r.bottom <= m.bottom + 1)
            trayMonitor = mon;
        else if (!trayMonitor || !GetMonitorInfoW(trayMonitor, &mi))
            visible = GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi) != FALSE;
    }
    if (!visible || !horizontal ||
        r.top >= mi.rcMonitor.bottom - 6 || r.bottom <= mi.rcMonitor.top + 6 ||
        r.left >= mi.rcMonitor.right - 6 || r.right <= mi.rcMonitor.left + 6 ||
        taskbarOccluded(tray, win, mi.rcMonitor, r)) {
        if (IsWindowVisible(win)) {
            endDrag(moved);
            ShowWindow(win, SW_HIDE);
            hover = false;
        }
        return;
    }
    int target = std::clamp(int(r.bottom - r.top), 30, 120);
    const bool showing = !IsWindowVisible(win);
    if (force || target != height || showing) {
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
    if (showing || !GetWindowRect(win, &cur) || cur.left != x || cur.top != y ||
        cur.right - x != width || cur.bottom - y != bh) {
        // Preserve the menu's position when showing or following a moving taskbar.
        SetWindowPos(win, nullptr, x, y, width, bh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (showing || !isAboveTray(tray, win))
            raiseAboveTray(win, tray);
    } else if (!isAboveTray(tray, win)) {
        GUITHREADINFO info{};
        info.cbSize = sizeof info;
        bool inMenu = GetGUIThreadInfo(0, &info) && (info.flags & GUI_INMENUMODE);
        if (!inMenu && !isOverflowFlyout(GetForegroundWindow()))
            raiseAboveTray(win, tray);
    }
}
void TaskbarBar::afterMenu() {
    if (!bar)
        return;
    dock(false);
    SetTimer(bar.get(), 2, 60, nullptr);
}
void TaskbarBar::endDrag(bool save) {
    drag = moved = leftDown = rightDown = false;
    if (GetCapture() == bar.get())
        ReleaseCapture();
    if (save)
        PostMessageW(parent, WM_SETTINGS_CHANGED, 0, 0);
    POINT p{};
    RECT r{};
    if (hover && (!GetCursorPos(&p) || !GetWindowRect(bar.get(), &r) || !PtInRect(&r, p))) {
        hover = false;
        redraw();
    }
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
        endDrag(moved);
    } else if (msg == WM_LBUTTONUP) {
        bool menu = leftDown && !moved;
        endDrag(moved);
        if (!menu)
            return;
        if (hover) {
            hover = false;
            redraw();
        }
        SendMessageW(tooltip.get(), TTM_POP, 0, 0);
        PostMessageW(parent, WM_BAR_MENU, WPARAM(p.x), LPARAM(p.y));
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
        case WM_DOCK_SYNC:
            self->syncQueued = false;
            self->dock(false);
            return 0;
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
