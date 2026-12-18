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
bool isTaskbarWindow(HWND w, HWND tray) {
    return w == tray || hasWindowClass(w, {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"});
}
bool isShellFlyout(HWND w) {
    return w && (isOverflowFlyout(w) || isStartMenuClass(w) ||
                 hasWindowClass(w, {L"XamlExplorerHostIslandWindow"}) || isShellUiProcess(w));
}
bool isAboveTray(HWND tray, HWND bar) {
    int guard = 512;
    for (HWND w = GetWindow(tray, GW_HWNDPREV); w && guard--; w = GetWindow(w, GW_HWNDPREV))
        if (w == bar)
            return true;
    return false;
}
void raiseAboveTray(HWND win, HWND tray) {
    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    HWND above = GetWindow(tray, GW_HWNDPREV);
    if (above && above != win && (GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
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
bool fullscreen(HWND tray, HWND bar, HMONITOR mon, RECT m) {
    HWND fg = GetForegroundWindow();
    if (isTaskbarWindow(fg, tray))
        return false;

    // If the active foreground window on THIS monitor is an ordinary non-fullscreen app
    // (and not a dialog owned by a fullscreen window on this monitor), the taskbar is visible.
    HWND activeFullscreen = nullptr;
    const bool visibleFg = fg && fg != bar && IsWindowVisible(fg) && !IsIconic(fg);
    if (visibleFg && !isShellClass(fg) && MonitorFromWindow(fg, MONITOR_DEFAULTTONULL) == mon) {
        if (isFullscreenWindow(fg, tray, bar, m))
            activeFullscreen = fg;
        else {
            HWND root = GetAncestor(fg, GA_ROOTOWNER);
            if (root && root != fg && isFullscreenWindow(root, tray, bar, m))
                activeFullscreen = root;
            else if (!(GetWindowLongPtrW(fg, GWL_EXSTYLE) &
                       (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)))
                return false;
        }
    }
    if (activeFullscreen && !isAboveTray(activeFullscreen, tray))
        return true;
    // Ordinary windowed apps return above without opening their process on every tick.
    if (visibleFg && isShellFlyout(fg))
        return false;

    // Walk top-level windows top-to-bottom for multi-monitor fullscreen apps (e.g., PPT/game on this
    // monitor while another monitor has focus), ignoring non-activating/tool overlays and wallpaper hosts.
    int guard = 1024;
    for (HWND w = GetTopWindow(nullptr); w && guard--; w = GetWindow(w, GW_HWNDNEXT)) {
        if (w == tray || w == bar || !IsWindowVisible(w) || IsIconic(w))
            continue;
        if (w == activeFullscreen)
            return true;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked)
            continue;
        RECT r{};
        if (!getWindowVisualRect(w, r))
            continue;
        if (r.right - r.left < 200 || r.bottom - r.top < 200 || !MonitorFromRect(&r, MONITOR_DEFAULTTONULL))
            continue;
        // Start11 can stay non-activating above the fullscreen app. Check Start/Search
        // on either monitor before discarding shell classes or tool windows.
        if (isStartMenuClass(w) || hasWindowClass(w, {L"XamlExplorerHostIslandWindow"}) ||
            (w != fg && isShellUiProcess(w)))
            return false;
        if (activeFullscreen || isShellClass(w))
            continue;
        LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if (ex & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW))
            continue;
        if (coversMonitor(r, m))
            return true;
        if (!(ex & WS_EX_TOPMOST) && MonitorFromWindow(w, MONITOR_DEFAULTTONULL) == mon) {
            HWND root = GetAncestor(w, GA_ROOTOWNER);
            if (!root || root == w || !isFullscreenWindow(root, tray, bar, m))
                return false;
        }
    }
    return activeFullscreen != nullptr;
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
    if (event >= EVENT_OBJECT_CREATE && (!w || object != OBJID_WINDOW || child != CHILDID_SELF))
        return;
    if (event == EVENT_OBJECT_LOCATIONCHANGE && w != self->watchedTray && w != self->watchedFg)
        return;
    if (event == EVENT_OBJECT_REORDER && w != self->watchedTray)
        return;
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
    if (tray != watchedTray) {
        locationHook = EventHook{};
        trayReorderHook = EventHook{};
        watchedTray = nullptr;
        if (tray) {
            DWORD trayPid = 0;
            DWORD thread = GetWindowThreadProcessId(tray, &trayPid);
            if (thread && trayPid) {
                locationHook = watch(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, trayPid, thread);
                trayReorderHook = watch(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER, trayPid, thread);
                if (locationHook || trayReorderHook)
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
    HMONITOR mon = tray ? MonitorFromWindow(tray, MONITOR_DEFAULTTONEAREST) : nullptr;
    if (!settings.ShowTaskbarBar || !tray || !IsWindowVisible(tray) || !GetWindowRect(tray, &r) ||
        !mon || !GetMonitorInfoW(mon, &mi) ||
        r.top >= mi.rcMonitor.bottom - 6 || r.bottom <= mi.rcMonitor.top + 6 || r.bottom <= r.top ||
        fullscreen(tray, win, mon, mi.rcMonitor)) {
        if (IsWindowVisible(win)) {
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
        if (!isAboveTray(tray, win))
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
