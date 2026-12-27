#pragma once
#include "renderer.h"
constexpr UINT WM_BAR_MENU = WM_APP + 2, WM_SETTINGS_CHANGED = WM_APP + 3;
constexpr UINT WM_BAR_SUPPORT_CHANGED = WM_APP + 13;
class TaskbarBar {
    HWND parent;
    Settings& settings;
    Devices items;
    Str tip;
    Window bar, tooltip;
    using EventHook = Owner<HWINEVENTHOOK, UnhookWinEvent>;
    EventHook foregroundHook, minimizeHook, visibilityHook, cloakHook, reorderHook, locationHook, fgLocationHook;
    HWND watchedTray = nullptr, watchedFg = nullptr;
    HMONITOR trayMonitor{};
    bool syncQueued = false, horizontal = true;
    bool hover = false, drag = false, moved = false, leftDown = false, rightDown = false;
    int height = 48, width = 0, bh = 0;
    LONG start = 0, origin = 0;
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    static void CALLBACK onWinEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    static EventHook watch(DWORD first, DWORD last, DWORD pid = 0, DWORD thread = 0);
    void redraw();
    void dock(bool force);
    void mouse(UINT);
    void endDrag(bool save);

  public:
    TaskbarBar(HWND owner, Settings& s);
    ~TaskbarBar();
    void update(Devices devices, Str text);
    void afterMenu();
    bool supported() const { return horizontal; }
    explicit operator bool() const { return bool(bar); }
};
