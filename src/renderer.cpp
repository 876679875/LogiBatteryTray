#include "renderer.h"
#include <shlobj.h>
using namespace Gdiplus;
namespace {
enum State { Normal, Charging, Low, Offline };
Color color(const Str& hex) {
    return Color(0xff000000u | wcstoul(hex.c_str() + 1, nullptr, 16));
}
Color alpha(BYTE a, Color c) {
    return Color(a, c.GetR(), c.GetG(), c.GetB());
}
struct Palette {
    bool light;
    Color ink, normal, charging, low, offline;
    explicit Palette(const Settings& s)
        : light(s.light()), charging(color(s.ChargingColorHex)), low(color(s.LowColorHex)),
          offline(color(s.OfflineColorHex)) {
        Color automatic = automaticInk(light);
        ink = s.AutoAdaptOutlineColor ? automatic : color(s.OutlineColorHex);
        normal = s.AutoAdaptNormalColor ? automatic : color(s.NormalColorHex);
    }
    Color paint(State state) const {
        return state == Offline ? offline : state == Low ? low : state == Charging ? charging : normal;
    }
};
struct RenderStyle {
    Skin skin;
    bool showNumber;
    DeviceIcon icon = DeviceIcon::Auto;
    Palette palette;
    RenderStyle(const Device& d, const Settings& s, const Palette& base)
        : skin(s.skin), showNumber(s.ShowBatteryNumber), palette(base) {
        if (auto ds = s.styleFor(d.id)) {
            skin = ds->skin.value_or(skin);
            showNumber = ds->showNumber.value_or(showNumber);
            icon = ds->icon;
            if (!ds->normalColorHex.empty())
                palette.normal = color(ds->normalColorHex);
        }
        if (!showNumber && skin == Skin::DigitsOnly)
            skin = Skin::FluentBattery;
        if (icon == DeviceIcon::Auto) {
            if (d.type == 0 || d.type == 2)
                icon = DeviceIcon::Keyboard;
            else if (d.type == 8 || d.type == 14 || d.type == 15)
                icon = DeviceIcon::Headset;
            else
                icon = DeviceIcon::Mouse;
        }
    }
    Size dimensions() const {
        switch (skin) {
        case Skin::Ring: return {19, 19};
        case Skin::FluentBattery: return {24, 18};
        case Skin::VerticalBattery: return {15, 20};
        case Skin::MouseGlyph:
            if (icon == DeviceIcon::Keyboard)
                return {24, 18};
            if (icon == DeviceIcon::Headset)
                return {20, 20};
            return {16, 20};
        default: return {0, 0};
        }
    }
};
State stateOf(const Device& d, const Settings& s) {
    return !d.online                                              ? Offline
           : d.charging()                                         ? Charging
           : d.percent >= 0 && d.percent <= s.LowBatteryThreshold ? Low
                                                                  : Normal;
}
void quality(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeHighQuality);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
}
void rounded(GraphicsPath& path, RectF r, float rad) {
    float d = std::min({2 * rad, r.Width, r.Height});
    if (d <= .1f) {
        path.AddRectangle(r);
        return;
    }
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    path.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    path.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    path.CloseFigure();
}
void fill(Graphics& g, RectF rect, float rad, Color c) {
    GraphicsPath path;
    rounded(path, rect, rad);
    SolidBrush b(c);
    g.FillPath(&b, &path);
}
void progressBar(Graphics& g, RectF track, int pct, State state, const Palette& p) {
    auto c = p.paint(state);
    float radius = track.Height / 2;
    if (state == Offline) {
        Pen dash(c, track.Height * .6f);
        dash.SetDashStyle(DashStyleDash);
        g.DrawLine(&dash, track.X, track.Y + radius, track.GetRight(), track.Y + radius);
        return;
    }
    fill(g, track, radius, p.light ? Color(55, 0, 0, 0) : Color(80, 255, 255, 255));
    if (pct > 0) {
        track.Width = std::max(track.Height, track.Width * float(pct) / 100);
        fill(g, track, radius, c);
    }
}
RectF center(RectF r, float sx, float sy) {
    r.Inflate(r.Width * (sx - 1) / 2, r.Height * (sy - 1) / 2);
    return r;
}
void badge(Graphics& g, RectF r, bool bolt, Color c, Color halo, float stroke) {
    float x = r.X, y = r.Y, w = r.Width, h = r.Height;
    GraphicsPath path;
    if (bolt) {
        PointF points[] = {
            {x + w * .62f, y},     {x + w * .06f, y + h * .56f}, {x + w * .45f, y + h * .56f},
            {x + w * .35f, y + h}, {x + w * .94f, y + h * .43f}, {x + w * .55f, y + h * .43f}};
        path.AddPolygon(points, 6);
    } else {
        float stem = std::max(3.2f, w * .46f), dot = std::max(3.4f, stem * 1.08f);
        rounded(path, {x + (w - stem) / 2, y, stem, h * .58f}, stem / 2);
        path.AddEllipse(x + (w - dot) / 2, y + h - dot, dot, dot);
    }
    Pen pen(halo, stroke);
    pen.SetLineJoin(LineJoinRound);
    g.DrawPath(&pen, &path);
    SolidBrush brush(c);
    g.FillPath(&brush, &path);
}
void drawAccessory(Graphics& g, float w, float h, DeviceIcon icon, int pct, State state, const Palette& p) {
    bool keyboard = icon == DeviceIcon::Keyboard, offline = state == Offline;
    Color c = p.paint(state), outline = offline || state == Low ? c : p.ink;
    float sw = std::max(4.f, h * .08f);
    Pen pen(outline, sw);
    if (offline)
        pen.SetDashStyle(DashStyleDash);
    GraphicsPath shape;
    RectF body(sw * .75f, sw * .75f, w - sw * 1.5f, h - sw * 1.5f);
    if (keyboard)
        rounded(shape, body, h * .17f);
    else {
        Pen band(outline, sw * 1.3f);
        if (offline)
            band.SetDashStyle(DashStyleDash);
        g.DrawArc(&band, w * .1f, h * .08f, w * .8f, h * .86f, 180.f, 180.f);
        body.Y = h * .46f;
        body.Height = h - body.Y - sw * .75f;
        for (float x : {body.X, body.GetRight() - w * .27f})
            rounded(shape, {x, body.Y, w * .27f, body.Height}, w * .11f);
    }
    SolidBrush backing(p.light ? Color(38, 0, 0, 0) : Color(95, 12, 18, 28));
    g.FillPath(&backing, &shape);
    auto saved = g.Save();
    g.SetClip(&shape, CombineModeIntersect);
    RectF level = body;
    if (keyboard)
        level.Width *= float(pct) / 100;
    else {
        level.Height *= float(pct) / 100;
        level.Y = body.GetBottom() - level.Height;
    }
    if (!offline && pct > 0) {
        SolidBrush liquid(alpha(keyboard ? 190 : 235, c));
        g.FillRectangle(&liquid, level);
    }
    if (keyboard) {
        GraphicsPath keys;
        bool alert = state == Charging || state == Low;
        for (int row = 0; row < 2; ++row)
            for (int col = 0; col < 5; ++col) {
                if (alert && col > 0 && col < 4)
                    continue;
                rounded(keys, {w * (.14f + .15f * col), h * (.23f + .2f * row), w * .11f, h * .11f},
                        h * .025f);
            }
        if (!alert)
            rounded(keys, {w * .26f, h * .65f, w * .48f, h * .11f}, h * .04f);
        SolidBrush keyInk(outline);
        g.FillPath(&keyInk, &keys);
        if (!offline && pct > 0) {
            g.SetClip(level, CombineModeIntersect);
            bool bright = 3 * c.GetR() + 6 * c.GetG() + c.GetB() > 1350;
            SolidBrush contrast(bright ? Color(22, 28, 36) : Color(255, 255, 255));
            g.FillPath(&contrast, &keys);
        }
    }
    g.Restore(saved);
    g.DrawPath(&pen, &shape);
    if (state == Charging || state == Low) {
        RectF mark = center({0, 0, w, h}, keyboard ? .36f : .34f, keyboard ? .66f : .56f);
        if (!keyboard)
            mark.Y += h * .1f;
        badge(g, mark, state == Charging, keyboard ? Color(0xffffffffu) : c, Color(185, 12, 18, 28),
              sw * .75f);
    }
}
void drawGlyph(Graphics& g, float w, float h, const RenderStyle& style, int pct, State state) {
    Skin skin = style.skin;
    const auto& p = style.palette;
    if (skin == Skin::MouseGlyph && style.icon != DeviceIcon::Mouse) {
        drawAccessory(g, w, h, style.icon, pct, state, p);
        return;
    }
    Color c = p.paint(state), outline = state == Low || state == Offline ? c : p.ink;
    bool bolt = state == Charging;
    const float pattern[] = {2.2f, 1.5f};
    if (skin == Skin::DigitsOnly) {
        // The square tray icon has room for the digits and track, without a percent suffix.
        Str text = pct < 0 ? L"--" : std::to_wstring(pct);
        FontFamily family(L"Segoe UI");
        GraphicsPath digits;
        digits.AddString(text.c_str(), -1, &family, FontStyleBold, h, PointF(),
                         StringFormat::GenericTypographic());
        RectF ink;
        digits.GetBounds(&ink);
        if (ink.Width > 0 && ink.Height > 0) {
            float scale = std::min(w * .96f / ink.Width, h * .72f / ink.Height);
            Matrix fit(scale, 0, 0, scale, (w - ink.Width * scale) / 2 - ink.X * scale,
                       (h * .78f - ink.Height * scale) / 2 - ink.Y * scale);
            digits.Transform(&fit);
            SolidBrush brush(c);
            g.FillPath(&brush, &digits);
        }
        progressBar(g, {0, h * .84f, w, h * .14f}, pct, state, p);
        return;
    }
    if (skin == Skin::Ring) {
        float side = std::min(w, h), sw = std::max(6.5f, side * .135f), d = side - sw * 1.5f;
        RectF ring{(w - d) / 2, (h - d) / 2, d, d};
        if (state == Offline) {
            SolidBrush backing(p.light ? Color(28, 0, 0, 0) : Color(76, 14, 18, 28));
            g.FillEllipse(&backing, ring);
            Pen dash(c, sw);
            const float dots[] = {2.2f, 1.5f};
            dash.SetDashPattern(dots, 2);
            g.DrawEllipse(&dash, ring);
            // Small horizontal standby bar inside ring for clear sleep recognition
            float barW = d * .36f, barH = std::max(5.5f, sw * .72f);
            fill(g, {ring.X + (d - barW) / 2, ring.Y + (d - barH) / 2, barW, barH}, barH / 2, c);
            return;
        }
        Pen track(alpha(p.light ? 65 : 85, p.ink), sw);
        g.DrawEllipse(&track, ring);
        if (pct > 0) {
            Pen arc(c, sw);
            arc.SetStartCap(LineCapRound);
            arc.SetEndCap(LineCapRound);
            g.DrawArc(&arc, ring, -90.f, std::max(18.f, 3.6f * float(pct)));
        }
        if (bolt)
            badge(g, center(ring, .52f, .64f), true, p.ink, Color(110, 10, 20, 14), sw * .4f);
        else if (state == Low)
            badge(g, center(ring, .32f, .52f), false, c, Color(120, 10, 10, 14), sw * .35f);
        else {
            SolidBrush dot(alpha(200, c));
            g.FillEllipse(&dot, center(ring, .24f, .24f));
        }
        return;
    }
    bool mouse = skin == Skin::MouseGlyph, horiz = skin == Skin::FluentBattery;
    float sw = horiz ? std::max(5.2f, h * .088f) : std::max(4.8f, w * (mouse ? .088f : .095f));
    RectF body, cap;
    float radius, capRadius = 0;
    if (horiz) {
        body = {sw * .6f, h * .14f, w * .83f, h * .72f};
        radius = body.Height * .24f;
        cap = {body.GetRight() + sw * .45f, (h - body.Height * .42f) / 2, w * .09f, body.Height * .42f};
        capRadius = cap.Width * .45f;
    } else if (mouse) {
        body = {sw * .8f, sw * .7f, w - sw * 1.6f, h - sw * 1.4f};
        radius = body.Width * .48f;
    } else {
        cap = {w * .28f, sw * .35f, w * .44f, h * .1f};
        capRadius = cap.Height * .4f;
        body = {sw * .8f, cap.GetBottom() + sw * .35f, w - sw * 1.6f, h - cap.GetBottom() - sw * 1.15f};
        radius = body.Width * .22f;
    }
    GraphicsPath shape;
    rounded(shape, body, radius);
    if (!mouse)
        fill(g, cap, capRadius, state == Offline ? alpha(230, c) : outline);
    Pen pen(outline, sw);
    if (state == Offline) {
        SolidBrush backing(p.light ? Color(28, 0, 0, 0) : Color(76, 14, 18, 28));
        g.FillPath(&backing, &shape);
        pen.SetDashPattern(pattern, 2);
        g.DrawPath(&pen, &shape);
        return;
    }
    SolidBrush interior(p.light ? Color(26, 0, 0, 0) : Color(horiz ? 42 : mouse ? 48 : 45, 12, 18, 28));
    g.FillPath(&interior, &shape);
    if (pct > 0) {
        auto inner = body;
        float inset = sw * (horiz ? 1.25f : mouse ? 1.15f : 1.2f);
        inner.Inflate(-inset, -inset);
        if (horiz) {
            inner.Width = std::max(inner.Height * .25f, inner.Width * float(pct) / 100);
            fill(g, inner, inner.Height * .16f, c);
        } else {
            float amount = std::max(inner.Width * .25f, inner.Height * float(pct) / 100);
            GraphicsPath clip;
            rounded(clip, inner, inner.Width * (mouse ? .45f : .14f));
            auto saved = g.Save();
            g.SetClip(&clip, CombineModeIntersect);
            SolidBrush liquid(mouse ? alpha(state == Normal ? 165 : 230, c) : c);
            g.FillRectangle(&liquid, inner.X, inner.GetBottom() - amount, inner.Width, amount);
            g.Restore(saved);
        }
    }
    g.DrawPath(&pen, &shape);
    if (bolt) {
        auto r = horiz   ? center(body, .34f, .84f / .72f)
                 : mouse ? center(body, .56f, .56f)
                         : center(body, .68f, .72f);
        auto halo = horiz ? (p.light ? Color(130, 255, 255, 255) : Color(120, 14, 24, 34))
                          : Color(mouse ? 135 : 140, 10, 26, 16);
        badge(g, r, true, horiz ? p.ink : Color(0xffffffffu), halo, sw * (horiz ? .75f : .65f));
    } else if (state == Low) {
        auto r = horiz   ? center(body, .18f, .64f)
                 : mouse ? center(body, .36f, .52f)
                         : center(body, .4f, .62f);
        badge(g, r, false, 0xffffffffu, Color(horiz ? 140 : 150, 45, 10, 10), sw * .55f);
    } else if (mouse) {
        float width = std::max(4.2f, body.Width * .14f);
        fill(g, {(w - width) / 2, body.Y + body.Height * .16f, width, body.Height * .2f}, width / 2,
             outline);
    }
}
ImagePtr glyph(int w, int h, const RenderStyle& style, int pct, State state) {
    Bitmap high(w * 4, h * 4, PixelFormat32bppPARGB);
    {
        Graphics g(&high);
        quality(g);
        g.Clear(Color(0u));
        float width = float(w * 4), height = float(h * 4);
        if (w == h && style.skin == Skin::MouseGlyph) {
            auto dims = style.dimensions();
            float scale = width / float(std::max(dims.Width, dims.Height));
            width = float(dims.Width) * scale;
            height = float(dims.Height) * scale;
            g.TranslateTransform((float(w * 4) - width) / 2, (float(h * 4) - height) / 2);
        }
        drawGlyph(g, width, height, style, pct, state);
    }
    auto out = std::make_unique<Bitmap>(w, h, PixelFormat32bppPARGB);
    {
        Graphics g(out.get());
        quality(g);
        g.Clear(Color(0u));
        g.DrawImage(&high, 0, 0, w, h);
    }
    return out;
}
} // namespace
Icon renderIcon(const Device& d, int size, const Settings& s) {
    RenderStyle style(d, s, Palette(s));
    auto bmp = glyph(size, size, style, d.percent, stateOf(d, s));
    HICON icon = nullptr;
    bmp->GetHICON(&icon);
    return Icon(icon);
}
ImagePtr renderBar(const Devices& items, int height, const Settings& s, bool hover) {
    Palette base(s);
    float scale = std::max(.85f, float(height) / 48);
    auto px = [scale](int n) { return int(std::nearbyint(float(n) * scale)); };
    int bh = std::max(26, height - px(8)), pad = px(8), gap = px(5), between = px(12);
    float size = std::max(10.f, float(s.BarFontSize) * scale);
    FontFamily custom(s.FontFamilyName.c_str()), fallback(L"Segoe UI");
    int style = s.FontBold ? FontStyleBold : FontStyleRegular;
    auto family = custom.GetLastStatus() == Ok &&
                          (custom.IsStyleAvailable(style) || custom.IsStyleAvailable(FontStyleRegular))
                      ? &custom
                      : &fallback;
    if (!family->IsStyleAvailable(style))
        style = FontStyleRegular;
    Font font(family, size, style, UnitPixel);
    StringFormat sf(StringFormat::GenericTypographic());
    sf.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsNoClip |
                      StringFormatFlagsMeasureTrailingSpaces);
    GraphicsPath probe;
    probe.AddString(L"88%", -1, family, style, size, PointF(), &sf);
    RectF ink;
    probe.GetBounds(&ink);
    if (ink.Height <= 0)
        ink.Height = size * .75f;
    Bitmap tmp(1, 1);
    Graphics measure(&tmp);
    quality(measure);
    struct Item {
        Str text;
        int width, w, h;
        const Device* d;
        RenderStyle appearance;
    };
    std::vector<Item> layout;
    int width = pad * 2;
    Device empty;
    for (size_t i = 0; i < std::max<size_t>(1, items.size()); i++) {
        const auto& d = items.empty() ? empty : items[i];
        RenderStyle appearance(d, s, base);
        auto dims = appearance.dimensions();
        int w = px(dims.Width), h = px(dims.Height);
        Str text;
        int item = w;
        if (appearance.showNumber) {
            text = d.percent < 0 ? L"--" : std::to_wstring(d.percent) + (s.ShowPercentSign ? L"%" : L"");
            RectF bounds;
            measure.MeasureString(text.c_str(), -1, &font, PointF(), &sf, &bounds);
            item += int(std::ceil(bounds.Width) + std::ceil(2 * scale)) + (w ? gap : px(4));
        }
        layout.push_back({std::move(text), item, w, h, &d, appearance});
        width += item + (i ? between : 0);
    }
    if (layout.size() == 1)
        width = std::max(width, px(layout.front().appearance.showNumber ? 44 : 30));
    auto out = std::make_unique<Bitmap>(width, bh, PixelFormat32bppPARGB);
    Graphics g(out.get());
    quality(g);
    g.Clear(Color(1, 0, 0, 0)); // retain hit testing even over transparent padding
    if (hover) {
        GraphicsPath pill;
        rounded(pill, {.5f, .5f, float(width - 1), float(bh - 1)}, 5 * scale);
        SolidBrush bg(base.light ? Color(30, 0, 0, 0) : Color(42, 255, 255, 255));
        Pen rim(base.light ? Color(36, 0, 0, 0) : Color(50, 255, 255, 255));
        g.FillPath(&bg, &pill);
        g.DrawPath(&rim, &pill);
    }
    int x = layout.size() == 1 ? (width - layout.front().width) / 2 : pad;
    for (const auto& item : layout) {
        auto& d = *item.d;
        const auto& p = item.appearance.palette;
        int w = item.w, h = item.h;
        auto state = stateOf(d, s);
        auto c = p.paint(state);
        float tx = float(x + 1), cy = float(bh) / 2;
        if (w) {
            auto icon = glyph(w, h, item.appearance, d.percent, state);
            int y = (bh - h) / 2;
            g.DrawImage(icon.get(), x, y, w, h);
            tx = float(x + w + gap);
            cy = float(y) + float(h) / 2;
        } else {
            float bar = std::max(2.5f, 3 * scale), spacing = std::max(3.f, 3.5f * scale);
            cy -= (bar + spacing) / 2;
            RectF track(tx, cy + ink.Height / 2 + spacing, float(item.width - 2), bar);
            progressBar(g, track, d.percent, state, p);
        }
        if (!item.text.empty()) {
            float y = std::nearbyint(cy - ink.Y - ink.Height / 2);
            SolidBrush text(state == Charging          ? base.normal
                            : state == Low && !p.light ? Color(255, 210, 210)
                                                       : c);
            if (!p.light) {
                SolidBrush shadow(Color(state == Offline ? 150 : 95, 8, 12, 20));
                g.DrawString(item.text.c_str(), -1, &font, {tx, y + .9f}, &sf, &shadow);
            }
            g.DrawString(item.text.c_str(), -1, &font, {tx, y}, &sf, &text);
        }
        x += item.width + between;
    }
    return out;
}
Device exampleDevice(int state, int low) {
    Device d;
    d.online = state != 3;
    d.charge = state == 1 ? Charge::Charging : Charge::Discharging;
    d.percent = state == 0 ? 78 : state == 1 ? 79 : state == 2 ? low : 64;
    return d;
}
bool previewSheet(const Str& path) {
    Bitmap sheet(624, 980, PixelFormat32bppPARGB);
    {
        Graphics g(&sheet);
        quality(g);
        g.Clear(Color(24, 26, 32));
        SolidBrush lightBg(Color(238, 242, 247));
        g.FillRectangle(&lightBg, 0, 0, 624, 484);
        Font font(L"Microsoft YaHei UI", 12.f, FontStyleBold, UnitPixel);
        SolidBrush darkInk(Color(31, 41, 55)), lightInk(0xffffffffu);
        Pen lightDivider(Color(36, 31, 41, 55)), darkDivider(Color(65, 255, 255, 255));
        StringFormat centered;
        centered.SetAlignment(StringAlignmentCenter);
        centered.SetLineAlignment(StringAlignmentCenter);
        const wchar_t* heads[] = {L"正常放电 (78%)", L"充电中 (79%)", L"亏电 (15%)", L"休眠 / 离线"};
        Settings s;
        s.BarFontSize = 13;
        struct Row {
            Skin skin;
            BYTE type;
            const wchar_t* name;
        };
        constexpr Row rows[] = {{Skin::Ring, 255, skinNames[0]}, {Skin::FluentBattery, 255, skinNames[1]},
                                {Skin::MouseGlyph, 3, L"设备图标 · 鼠标"}, {Skin::MouseGlyph, 0, L"设备图标 · 键盘"},
                                {Skin::MouseGlyph, 8, L"设备图标 · 耳机"}, {Skin::VerticalBattery, 255, skinNames[3]},
                                {Skin::DigitsOnly, 255, skinNames[4]}};
        for (int offset : {0, 484}) {
            bool dark = offset != 0;
            s.IconTheme = themes[dark ? 1 : 2];
            auto& ink = dark ? lightInk : darkInk;
            auto& divider = dark ? darkDivider : lightDivider;
            g.DrawString(dark ? L"深色任务栏  ·  48 px" : L"浅色任务栏  ·  48 px", -1, &font,
                         PointF(12, float(offset + 5)), &ink);
            for (int j = 0; j < 4; j++)
                g.DrawString(heads[j], -1, &font, PointF(float(208 + j * 112), float(offset + 31)),
                             &centered, &ink);
            int y = offset + 42;
            for (const auto& row : rows) {
                s.skin = row.skin;
                g.DrawLine(&divider, 12, y, 612, y);
                g.DrawString(row.name, -1, &font, PointF(12, float(y + 23)), &ink);
                for (int j = 0; j < 4; j++) {
                    auto d = exampleDevice(j);
                    d.type = row.type;
                    auto bar = renderBar({d}, 48, s);
                    int bw = int(bar->GetWidth());
                    g.DrawImage(bar.get(), 208 + j * 112 - bw / 2, y + 11, bw, 40);
                }
                y += 62;
            }
        }
    }
    auto dir = folder(path);
    if (!dir.empty())
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
    return sheet.Save(path.c_str(), &png) == Ok;
}
