#pragma once
#include "renderer.h"
constexpr UINT WM_BAR_MENU = WM_APP + 2, WM_SETTINGS_CHANGED = WM_APP + 3;
class TaskbarBar {
    HWND parent;
    Settings& settings;
    Devices items;
    Str tip;
    Window bar, tooltip;
    bool hover = false, drag = false, moved = false, leftDown = false, rightDown = false;
    int height = 48, width = 0, bh = 0;
    LONG start = 0, origin = 0;
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    void redraw();
    void dock(bool force);
    void mouse(UINT);

  public:
    TaskbarBar(HWND owner, Settings& s);
    void update(Devices devices, Str text);
    void afterMenu();
    explicit operator bool() const { return bool(bar); }
};
