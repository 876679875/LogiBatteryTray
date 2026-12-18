#pragma once
#include "renderer.h"

constexpr UINT WM_SYNC_SETTINGS = WM_APP + 11, WM_DIALOG_CLOSED = WM_APP + 12;

namespace ui {
template <class State, class... Args>
HWND openDialog(HWND existing, int resource, DLGPROC proc, Args&&... args) {
    if (IsWindow(existing)) {
        SendMessageW(existing, WM_SYNC_SETTINGS, 0, 0);
        if (IsIconic(existing))
            ShowWindow(existing, SW_RESTORE);
        SetForegroundWindow(existing);
        return existing;
    }
    // WM_INITDIALOG takes ownership only if creation gets that far.
    auto state = std::make_unique<State>(std::forward<Args>(args)...);
    HWND w = CreateDialogParamW(instance(), MAKEINTRESOURCEW(resource), nullptr, proc, LPARAM(&state));
    if (w)
        ShowWindow(w, SW_SHOW);
    return w;
}
template <class State> State* dialogState(HWND w, UINT msg, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        auto state = reinterpret_cast<std::unique_ptr<State>*>(lp)->release();
        SetWindowLongPtrW(w, DWLP_USER, LONG_PTR(state));
        return state;
    }
    auto state = reinterpret_cast<State*>(GetWindowLongPtrW(w, DWLP_USER));
    if (msg == WM_NCDESTROY && state) {
        SetWindowLongPtrW(w, DWLP_USER, 0);
        SendMessageW(state->notifyOwner, WM_DIALOG_CLOSED, WPARAM(w), 0);
        delete state;
        return nullptr;
    }
    return state;
}
using namespace Gdiplus;
constexpr COLORREF canvas = RGB(243, 245, 248), white = RGB(255, 255, 255);
constexpr COLORREF primary = RGB(31, 41, 55), muted = RGB(107, 114, 128);
inline thread_local HWND hoveredButton{};
inline bool isHovered(HWND w) {
    return w && w == hoveredButton;
}
inline LRESULT CALLBACK buttonProc(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    switch (msg) {
    case WM_MOUSEMOVE:
        if (IsWindowEnabled(w) && !isHovered(w)) {
            TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, w, 0};
            if (TrackMouseEvent(&track)) {
                if (hoveredButton)
                    InvalidateRect(hoveredButton, nullptr, FALSE);
                hoveredButton = w;
                InvalidateRect(w, nullptr, FALSE);
            }
        }
        break;
    case WM_ENABLE:
        if (wp)
            break;
        [[fallthrough]];
    case WM_MOUSELEAVE:
    case WM_CAPTURECHANGED:
    case WM_NCDESTROY:
        if (isHovered(w)) {
            hoveredButton = nullptr;
            InvalidateRect(w, nullptr, FALSE);
        }
        if (msg == WM_NCDESTROY)
            RemoveWindowSubclass(w, buttonProc, id);
        break;
    case WM_SETCURSOR:
        if (IsWindowEnabled(w)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    }
    return DefSubclassProc(w, msg, wp, lp);
}
inline BOOL CALLBACK trackButton(HWND w, LPARAM) {
    wchar_t name[32]{};
    if ((GetWindowLongW(w, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW &&
        GetClassNameW(w, name, 32) && !_wcsicmp(name, L"Button"))
        SetWindowSubclass(w, buttonProc, 1, 0);
    return TRUE;
}
struct ButtonColors {
    Color fill, edge;
};
inline ButtonColors buttonColors(const DRAWITEMSTRUCT& item, bool active = false) {
    bool disabled = (item.itemState & ODS_DISABLED) != 0;
    bool pressed = (item.itemState & ODS_SELECTED) != 0;
    bool hover = !disabled && !pressed && isHovered(item.hwndItem);
    if (disabled)
        return {Color(0xfff3f4f6), Color(0xffe5e7eb)};
    if (item.CtlID == IDOK) {
        Color accent(pressed ? 0xff0055a1 : hover ? 0xff1475c9 : 0xff0067c0);
        return {accent, accent};
    }
    if (active)
        return {Color(pressed ? 0xffcfe2ff : hover ? 0xffdcebff : 0xffebf4ff),
                Color(hover ? 0xff005a9e : 0xff0067c0)};
    return {Color(pressed ? 0xffdfebfa : hover ? 0xffeef4fc : 0xffffffff),
            Color(pressed ? 0xff7aa4d6 : hover ? 0xff94b4da : 0xffd3dbe6)};
}
inline Color color(COLORREF value) {
    return Color(GetRValue(value), GetGValue(value), GetBValue(value));
}
inline float scale(HWND w) {
    return float(GetDpiForWindow(w)) / 96.f;
}
inline void rounded(Graphics& g, RectF bounds, float radius, const Brush& fill,
                    Color border = Color(0u), float stroke = 0) {
    bounds.Inflate(-stroke / 2, -stroke / 2);
    float d = std::min({radius * 2 - stroke, bounds.Width, bounds.Height});
    GraphicsPath path;
    path.AddArc(bounds.X, bounds.Y, d, d, 180, 90);
    path.AddArc(bounds.GetRight() - d, bounds.Y, d, d, 270, 90);
    path.AddArc(bounds.GetRight() - d, bounds.GetBottom() - d, d, d, 0, 90);
    path.AddArc(bounds.X, bounds.GetBottom() - d, d, d, 90, 90);
    path.CloseFigure();
    g.FillPath(&fill, &path);
    if (stroke > 0) {
        Pen edge(border, stroke);
        g.DrawPath(&edge, &path);
    }
}
inline void label(Graphics& g, const wchar_t* text, RectF box, Color ink, float size,
                  bool emphasis = false, StringAlignment align = StringAlignmentCenter) {
    LOGFONTW lf{};
    lf.lfHeight = -int(std::round(size));
    lf.lfWeight = emphasis ? FW_SEMIBOLD : FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, L"Microsoft YaHei UI");
    HDC dc = g.GetHDC();
    Font font(dc, &lf);
    g.ReleaseHDC(dc);
    StringFormat fmt;
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    fmt.SetAlignment(align);
    fmt.SetLineAlignment(StringAlignmentCenter);
    SolidBrush brush(ink);
    g.DrawString(text, -1, &font, box, &fmt, &brush);
}
inline bool isBackdrop(int id) {
    return id >= IDC_BACK_DARK && id <= IDC_BACK_LIGHT;
}
inline bool isPill(int id) {
    return isBackdrop(id) || (id >= IDC_PRESET && id < IDC_PRESET + int(std::size(presets)));
}
template <class Draw>
void buffered(const DRAWITEMSTRUCT& item, COLORREF background, Draw draw) {
    auto r = item.rcItem;
    int width = r.right - r.left, height = r.bottom - r.top;
    if (width <= 0 || height <= 0)
        return;
    Bitmap buffer(width, height, PixelFormat32bppPARGB);
    {
        Graphics g(&buffer);
        g.Clear(color(background));
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        RectF box(0, 0, float(width), float(height));
        float dpi = scale(item.hwndItem);
        draw(g, box, dpi);
        if ((item.itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS) {
            box.Inflate(-3 * dpi, -3 * dpi);
            SolidBrush clear(Color(0u));
            rounded(g, box, isPill(item.CtlID) ? box.Height / 2 : 3 * dpi, clear,
                    item.CtlID == IDOK ? color(white) : color(primary), dpi);
        }
    }
    Graphics target(item.hDC);
    target.DrawImage(&buffer, r.left, r.top, width, height);
}
struct DialogUi {
    HWND w{};
    int backdrop = IDC_BACK_DARK;
    BrushHandle canvasBrush{CreateSolidBrush(canvas)}, cardBrush{CreateSolidBrush(white)};
    RECT bounds(HWND child) const {
        RECT r{};
        GetWindowRect(child, &r);
        MapWindowPoints(nullptr, w, reinterpret_cast<POINT*>(&r), 2);
        return r;
    }
    bool onCard(HWND child) const {
        auto r = bounds(child);
        POINT p{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
        for (int id = IDC_CARD_PREVIEW; id <= IDC_CARD_ALERT; ++id) {
            if (HWND card = GetDlgItem(w, id)) {
                auto rect = bounds(card);
                if (PtInRect(&rect, p))
                    return true;
            }
        }
        return false;
    }
    void paint(HDC dc) const {
        RECT client{};
        GetClientRect(w, &client);
        FillRect(dc, &client, canvasBrush.get());
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        float dpi = scale(w);
        SolidBrush fill(color(white));
        RECT title{10, 5, 210, 22};
        MapDialogRect(w, &title);
        for (int id = IDC_CARD_PREVIEW; id <= IDC_CARD_ALERT; ++id) {
            HWND card = GetDlgItem(w, id);
            if (!card)
                continue;
            auto r = bounds(card);
            RectF box(float(r.left), float(r.top), float(r.right - r.left), float(r.bottom - r.top));
            rounded(g, box, 8 * dpi, fill, Color(0xffe1e6ee), dpi);
            wchar_t text[64]{};
            if (GetWindowTextW(card, text, 64))
                label(g, text, {float(r.left + title.left), float(r.top + title.top),
                                float(title.right - title.left), float(title.bottom - title.top)},
                      color(primary), 14 * dpi, true, StringAlignmentNear);
        }
    }
    void button(const DRAWITEMSTRUCT& item, bool active = false) const {
        bool pill = isPill(item.CtlID);
        active = active || int(item.CtlID) == backdrop;
        buffered(item, onCard(item.hwndItem) ? white : canvas, [&](Graphics& g, RectF box, float dpi) {
            bool accent = item.CtlID == IDOK;
            auto [fill, edge] = buttonColors(item, active);
            Color ink = (item.itemState & ODS_DISABLED) ? Color(0xff9ca3af) :
                        accent ? color(white) : active ? Color(0xff00529b) : color(primary);
            SolidBrush face(fill);
            rounded(g, box, pill ? box.Height / 2 : 6 * dpi, face, edge, (active ? 1.5f : 1.f) * dpi);
            wchar_t text[64]{};
            GetWindowTextW(item.hwndItem, text, 64);
            label(g, text, box, ink, 13 * dpi, accent || active);
        });
    }
    SIZE content{};
    UINT initialDpi{};
    void scroll(int axis, int action, int steps = 1) {
        SCROLLINFO si{};
        si.cbSize = sizeof si;
        si.fMask = SIF_ALL;
        if (!GetScrollInfo(w, axis, &si))
            return;
        int pos = si.nPos, line = MulDiv(24, int(GetDpiForWindow(w)), 96);
        switch (action) {
        case SB_TOP: pos = 0; break;
        case SB_BOTTOM: pos = si.nMax; break;
        case SB_LINEUP: pos -= steps * line; break;
        case SB_LINEDOWN: pos += steps * line; break;
        case SB_PAGEUP: pos -= int(si.nPage); break;
        case SB_PAGEDOWN: pos += int(si.nPage); break;
        case SB_THUMBTRACK: pos = si.nTrackPos; break;
        default: return;
        }
        SetScrollPos(w, axis, pos, TRUE);
        int delta = si.nPos - GetScrollPos(w, axis);
        if (delta) {
            ScrollWindow(w, axis == SB_HORZ ? delta : 0, axis == SB_VERT ? delta : 0, nullptr, nullptr);
            InvalidateRect(w, nullptr, FALSE);
        }
    }
    void fit() {
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        if (!GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi))
            return;
        RECT r{};
        GetWindowRect(w, &r);
        auto area = mi.rcWork;
        UINT dpi = GetDpiForWindow(w);
        int rowHeight = MulDiv(23, int(dpi), 96);
        for (int id : {IDC_SKIN, IDC_THEME, IDC_FAMILY, IDC_DEV_SKIN, IDC_DEV_ICON, IDC_DEV_NUM})
            if (HWND combo = GetDlgItem(w, id))
                SendMessageW(combo, CB_SETITEMHEIGHT, WPARAM(-1), rowHeight);
        if (HWND list = GetDlgItem(w, IDC_LIST))
            SendMessageW(list, LB_SETITEMHEIGHT, 0, rowHeight);
        LONG cx = MulDiv(content.cx, dpi, initialDpi), cy = MulDiv(content.cy, dpi, initialDpi);
        RECT frame{0, 0, cx, cy};
        AdjustWindowRectExForDpi(&frame, GetWindowLongW(w, GWL_STYLE), FALSE,
                                 GetWindowLongW(w, GWL_EXSTYLE), dpi);
        LONG width = frame.right - frame.left, height = frame.bottom - frame.top;
        if (height > area.bottom - area.top)
            width += GetSystemMetricsForDpi(SM_CXVSCROLL, dpi);
        if (width > area.right - area.left)
            height += GetSystemMetricsForDpi(SM_CYHSCROLL, dpi);
        width = std::min(width, area.right - area.left);
        height = std::min(height, area.bottom - area.top);
        SetWindowPos(w, nullptr, std::clamp(r.left, area.left, area.right - width),
                     std::clamp(r.top, area.top, area.bottom - height), width, height,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        // A scrollbar reduces the opposite dimension. Recheck after both have settled.
        for (int axis : {SB_VERT, SB_HORZ, SB_VERT}) {
            RECT client{};
            GetClientRect(w, &client);
            SCROLLINFO si{sizeof si, SIF_RANGE | SIF_PAGE | SIF_POS, 0,
                          (axis == SB_VERT ? cy : cx) - 1,
                          UINT(axis == SB_VERT ? client.bottom : client.right), 0, 0};
            SetScrollInfo(w, axis, &si, TRUE);
        }
    }

    void syncBackdrop(const Settings& s) {
        backdrop = s.light() ? IDC_BACK_LIGHT : IDC_BACK_DARK;
    }
    bool previewLight(const Settings& s) const {
        return s.IconTheme == themes[0] ? backdrop == IDC_BACK_LIGHT : s.light();
    }
    void invalidate(int id) const {
        InvalidateRect(GetDlgItem(w, id), nullptr, FALSE);
    }
    void refreshPreview(int id) const {
        invalidate(id);
        for (int key = IDC_BACK_DARK; key <= IDC_BACK_LIGHT; ++key)
            invalidate(key);
    }
    void preview(const DRAWITEMSTRUCT& item, const Settings& s, const Device* selected = nullptr) const {
        buffered(item, white, [&](Graphics& g, RectF box, float dpi) {
            bool dark = backdrop == IDC_BACK_DARK;
            SolidBrush solid(Color(dark ? 0xff1f242d : 0xffe9eef5));
            LinearGradientBrush sky(box, Color(0xff5e9be0), Color(0xff8ec5f4), 12.f);
            const Brush* background = &solid;
            if (backdrop == IDC_BACK_BLUE)
                background = &sky;
            rounded(g, box, 7 * dpi, *background);
            Color ink = dark ? Color(0xffe2e8f0) : color(primary);
            if (item.CtlID == IDC_DEV_PREVIEW && !selected) {
                label(g, L"暂无可预览的设备", box, ink, 13 * dpi);
                return;
            }
            Settings previewSettings = s;
            if (s.IconTheme == themes[0])
                previewSettings.IconTheme = themes[previewLight(s) ? 2 : 1];
            // Device samples always include a 15% warning even when the user's threshold is lower.
            if (selected)
                previewSettings.LowBatteryThreshold = std::max(15, s.LowBatteryThreshold);
            const wchar_t* captions[] = {L"正常放电", L"充电中", L"低电量", L"休眠 / 离线"};
            const wchar_t* deviceCaptions[] = {L"正常 78%", L"充电 79%", L"低电 15%", L"休眠 64%"};
            Pen divider(dark ? Color(48, 255, 255, 255) : Color(38, 31, 41, 55), dpi);
            float cell = box.Width / 4;
            for (int i = 0; i < 4; ++i) {
                auto d = exampleDevice(i, std::min(15, previewSettings.LowBatteryThreshold));
                if (selected) {
                    d.id = selected->id;
                    d.type = selected->type;
                }
                auto bmp = renderBar({d}, int(std::round(48 * dpi)), previewSettings);
                float x = cell * i;
                if (i)
                    g.DrawLine(&divider, x, box.Height * .19f, x, box.Height * .81f);
                float fitRatio = std::min(1.f, cell / float(bmp->GetWidth()));
                int width = int(std::round(float(bmp->GetWidth()) * fitRatio));
                int height = int(std::round(float(bmp->GetHeight()) * fitRatio));
                g.DrawImage(bmp.get(), int(x + cell / 2) - width / 2,
                            int(box.Height * .34f) - height / 2, width, height);
                label(g, selected ? deviceCaptions[i] : captions[i],
                      {x, box.Height * .54f, cell, box.Height * .33f}, ink, 12 * dpi);
            }
        });
    }
    void init(HWND dialog, const Settings& s) {
        w = dialog;
        EnumChildWindows(w, trackButton, 0);
        syncBackdrop(s);
        SendMessageW(w, WM_SETICON, ICON_BIG, LPARAM(appIcon()));
        SendMessageW(w, WM_SETICON, ICON_SMALL, LPARAM(appIcon()));
        // Numeric attributes keep builds compatible with pre-Windows 11 SDKs.
        constexpr DWORD cornerPreference = 33, borderColor = 34, captionColor = 35;
        constexpr DWORD corners = 2;
        constexpr COLORREF border = RGB(218, 223, 232);
        DwmSetWindowAttribute(w, cornerPreference, &corners, sizeof corners);
        DwmSetWindowAttribute(w, captionColor, &canvas, sizeof canvas);
        DwmSetWindowAttribute(w, borderColor, &border, sizeof border);
        RECT client{};
        GetClientRect(w, &client);
        content = {client.right, client.bottom};
        initialDpi = GetDpiForWindow(w);
        fit();
    }
    INT_PTR message(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            paint(BeginPaint(w, &ps));
            EndPaint(w, &ps);
            return TRUE;
        }
        case WM_PRINTCLIENT:
            paint(HDC(wp));
            return TRUE;
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HWND child = HWND(lp);
            bool card = msg != WM_CTLCOLORDLG && onCard(child);
            int id = GetDlgCtrlID(child);
            bool hint = id == IDC_HINT_SAVE || id == IDC_HINT_ALIAS || id == IDC_HINT_ICON;
            SetTextColor(HDC(wp), hint ? muted : primary);
            SetBkColor(HDC(wp), card ? white : canvas);
            return INT_PTR(card ? cardBrush.get() : canvasBrush.get());
        }
        case WM_DPICHANGED:
        case WM_DISPLAYCHANGE:
        case WM_SETTINGCHANGE:
            scroll(SB_VERT, SB_TOP);
            scroll(SB_HORZ, SB_TOP);
            PostMessageW(w, WM_APP, 0, 0);
            break;
        case WM_APP:
            fit();
            InvalidateRect(w, nullptr, FALSE);
            return TRUE;
        case WM_VSCROLL:
        case WM_HSCROLL:
            if (!lp) {
                scroll(msg == WM_VSCROLL ? SB_VERT : SB_HORZ, LOWORD(wp));
                return TRUE;
            }
            break;
        case WM_MOUSEWHEEL:
            scroll(SB_VERT, GET_WHEEL_DELTA_WPARAM(wp) > 0 ? SB_LINEUP : SB_LINEDOWN, 3);
            return TRUE;
        }
        return FALSE;
    }
};
} // namespace ui
