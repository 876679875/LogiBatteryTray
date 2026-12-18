#pragma once
#include "dialog_ui.h"
#include <commdlg.h>

inline COLORREF rgb(const Str& s) {
    auto n = wcstoul(s.c_str() + 1, nullptr, 16);
    return RGB(n >> 16, n >> 8, n);
}
inline bool chooseColor(HWND owner, Str& value, COLORREF initial, COLORREF (&custom)[16]) {
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof cc;
    cc.hwndOwner = owner;
    cc.rgbResult = initial;
    cc.lpCustColors = custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&cc))
        return false;
    value = L"#" + hex(GetRValue(cc.rgbResult)) + hex(GetGValue(cc.rgbResult)) + hex(GetBValue(cc.rgbResult));
    return true;
}
inline void drawColorButton(const DRAWITEMSTRUCT& item, COLORREF swatch, const Str& status,
                            bool showLabel) {
    ui::buffered(item, ui::white, [&](Gdiplus::Graphics& g, Gdiplus::RectF box, float dpi) {
        using namespace Gdiplus;
        bool disabled = (item.itemState & ODS_DISABLED) != 0;
        auto [fill, edge] = ui::buttonColors(item);
        SolidBrush face(fill);
        ui::rounded(g, box, 6 * dpi, face, edge, dpi);
        float size = std::min(24 * dpi, box.Height - 10 * dpi);
        SolidBrush chip(disabled ? Color(0xffe5e7eb) : ui::color(swatch));
        ui::rounded(g, {10 * dpi, (box.Height - size) / 2, size, size}, 5 * dpi, chip,
                    Color(0xffcbd5e1), dpi);
        float x = size + 18 * dpi;
        RectF line(x, 0, box.Width - x, box.Height);
        Color ink = disabled ? Color(0xff9ca3af) : ui::color(ui::primary);
        if (showLabel) {
            wchar_t title[32]{};
            GetWindowTextW(item.hwndItem, title, 32);
            line.Height = 17 * dpi;
            line.Y = box.Height / 2 - line.Height;
            ui::label(g, title, line, ink, 12 * dpi, false, StringAlignmentNear);
            line.Y += line.Height;
            if (!disabled)
                ink = ui::color(ui::muted);
        }
        ui::label(g, status.c_str(), line, ink, 12 * dpi, false, StringAlignmentNear);
    });
}
