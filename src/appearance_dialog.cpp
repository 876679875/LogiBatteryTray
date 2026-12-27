#include "appearance_dialog.h"
#include "taskbar_bar.h"
#include "color_picker.h"
namespace {
constexpr Str Settings::*colors[] = {&Settings::NormalColorHex, &Settings::OutlineColorHex,
                                     &Settings::ChargingColorHex, &Settings::LowColorHex,
                                     &Settings::OfflineColorHex};
constexpr std::pair<int, bool Settings::*> checks[] = {
    {IDC_BOLD, &Settings::FontBold},
    {IDC_BAR, &Settings::ShowTaskbarBar},
    {IDC_NUMBER, &Settings::ShowBatteryNumber},
    {IDC_PERCENT, &Settings::ShowPercentSign},
    {IDC_AUTO_INK, &Settings::AutoAdaptNormalColor},
    {IDC_AUTO_LINE, &Settings::AutoAdaptOutlineColor},
    {IDC_ALERT, &Settings::EnableLowBatteryNotification}};
int CALLBACK enumerateFont(const LOGFONTW* font, const TEXTMETRICW*, DWORD, LPARAM lp) {
    auto combo = HWND(lp);
    if (font->lfFaceName[0] != L'@' &&
        SendMessageW(combo, CB_FINDSTRINGEXACT, WPARAM(-1), LPARAM(font->lfFaceName)) == CB_ERR)
        SendMessageW(combo, CB_ADDSTRING, 0, LPARAM(font->lfFaceName));
    return 1;
}
struct Dialog {
    HWND notifyOwner, w{};
    Settings& s;
    Dialog(HWND owner, Settings& settings) : notifyOwner(owner), s(settings) {}
    bool syncing = true, pickingColor = false;
    COLORREF custom[16]{};
    ui::DialogUi view;
    bool automatic(int i) const {
        return (i == 0 && s.AutoAdaptNormalColor) || (i == 1 && s.AutoAdaptOutlineColor);
    }
    COLORREF swatch(int i) const {
        return automatic(i) ? automaticInk(view.previewLight(s)).ToCOLORREF() : rgb(s.*colors[i]);
    }
    void redraw() const {
        view.refreshPreview(IDC_PREVIEW);
        for (int i = 0; i < int(std::size(colors)); ++i)
            view.invalidate(IDC_COLOR + i);
        for (int i = 0; i < int(std::size(presets)); ++i)
            view.invalidate(IDC_PRESET + i);
    }
    void refresh() {
        syncing = true;
        SendDlgItemMessageW(w, IDC_SKIN, CB_SETCURSEL, int(s.skin), 0);
        SendDlgItemMessageW(w, IDC_THEME, CB_SETCURSEL,
                            s.IconTheme == themes[1]   ? 1
                            : s.IconTheme == themes[2] ? 2
                                                       : 0,
                            0);
        auto idx = SendDlgItemMessageW(w, IDC_FAMILY, CB_FINDSTRINGEXACT, WPARAM(-1),
                                       LPARAM(s.FontFamilyName.c_str()));
        if (idx == CB_ERR)
            idx = SendDlgItemMessageW(w, IDC_FAMILY, CB_ADDSTRING, 0, LPARAM(s.FontFamilyName.c_str()));
        SendDlgItemMessageW(w, IDC_FAMILY, CB_SETCURSEL, idx, 0);
        for (auto [id, member] : checks)
            CheckDlgButton(w, id, s.*member ? BST_CHECKED : BST_UNCHECKED);
        SendDlgItemMessageW(w, IDC_FONT_PX_SPIN, UDM_SETPOS32, 0, s.BarFontSize);
        SendDlgItemMessageW(w, IDC_THRESHOLD_SPIN, UDM_SETPOS32, 0, s.LowBatteryThreshold);
        syncing = false;
    }
    void init() {
        view.init(w, s);
        for (auto name : skinNames)
            SendDlgItemMessageW(w, IDC_SKIN, CB_ADDSTRING, 0, LPARAM(name));
        for (auto theme : {L"跟随系统", L"深色任务栏", L"浅色任务栏"})
            SendDlgItemMessageW(w, IDC_THEME, CB_ADDSTRING, 0, LPARAM(theme));
        LOGFONTW lf{};
        lf.lfCharSet = DEFAULT_CHARSET;
        MemoryDC dc(CreateCompatibleDC(nullptr));
        EnumFontFamiliesExW(dc.get(), &lf, enumerateFont, LPARAM(GetDlgItem(w, IDC_FAMILY)), 0);
        SendDlgItemMessageW(w, IDC_FONT_PX_SPIN, UDM_SETRANGE32, 10, 20);
        SendDlgItemMessageW(w, IDC_THRESHOLD_SPIN, UDM_SETRANGE32, 5, 50);
        refresh();
    }
    void command(int id, int code) {
        if (syncing)
            return;
        if (id == IDOK || id == IDCANCEL) {
            DestroyWindow(w);
            return;
        }
        if (ui::isBackdrop(id) && code == BN_CLICKED) {
            view.backdrop = id;
            redraw();
            return;
        }
        if (id == IDC_FONT_PX || id == IDC_THRESHOLD) {
            if (code == EN_KILLFOCUS) {
                refresh();
                return;
            }
            if (code != EN_CHANGE)
                return;
            BOOL valid = FALSE;
            int value = int(GetDlgItemInt(w, id, &valid, FALSE));
            bool font = id == IDC_FONT_PX;
            if (!valid || value < (font ? 10 : 5) || value > (font ? 20 : 50))
                return;
            (font ? s.BarFontSize : s.LowBatteryThreshold) = value;
        } else if (code == CBN_SELCHANGE) {
            int index = int(SendDlgItemMessageW(w, id, CB_GETCURSEL, 0, 0));
            if (index < 0)
                return;
            if (id == IDC_SKIN)
                s.skin = Skin(index);
            else if (id == IDC_THEME) {
                s.IconTheme = themes[index];
                view.syncBackdrop(s);
            } else if (id == IDC_FAMILY) {
                auto length = SendDlgItemMessageW(w, id, CB_GETLBTEXTLEN, index, 0);
                if (length <= 0)
                    return;
                Str face(size_t(length) + 1, 0);
                SendDlgItemMessageW(w, id, CB_GETLBTEXT, index, LPARAM(face.data()));
                face.resize(size_t(length));
                s.FontFamilyName = std::move(face);
            }
        } else if (code == BN_CLICKED) {
            if (id >= IDC_PRESET && id < IDC_PRESET + 6)
                s.preset(id - IDC_PRESET);
            else if (id >= IDC_COLOR && id < IDC_COLOR + 5) {
                if (pickingColor)
                    return;
                HWND owner = w;
                Str picked;
                COLORREF palette[16];
                std::copy_n(custom, 16, palette);
                pickingColor = true;
                bool ok = chooseColor(owner, picked, swatch(id - IDC_COLOR), palette);
                if (!IsWindow(owner) || GetWindowLongPtrW(owner, DWLP_USER) != LONG_PTR(this))
                    return;
                pickingColor = false;
                std::copy_n(palette, 16, custom);
                if (!ok)
                    return;
                s.*colors[id - IDC_COLOR] = std::move(picked);
                if (id == IDC_COLOR)
                    s.AutoAdaptNormalColor = false;
                if (id == IDC_COLOR + 1)
                    s.AutoAdaptOutlineColor = false;
            } else if (id == IDC_RESET_POS)
                s.BarGapFromTray = -2;
            else if (id == IDC_DEFAULTS) {
                Settings d;
                d.AutoCheckUpdates = s.AutoCheckUpdates;
                d.PrimaryDeviceId = s.PrimaryDeviceId;
                d.ShowSeparateIcons = s.ShowSeparateIcons;
                d.PollIntervalSeconds = s.PollIntervalSeconds;
                d.DeviceAliases = s.DeviceAliases;
                d.HiddenDeviceIds = s.HiddenDeviceIds;
                d.BarHiddenDeviceIds = s.BarHiddenDeviceIds;
                d.DeviceStyles = s.DeviceStyles;
                s = std::move(d);
                view.syncBackdrop(s);
            } else
                for (auto [key, member] : checks)
                    if (id == key)
                        s.*member = IsDlgButtonChecked(w, id) == BST_CHECKED;
            refresh();
        } else
            return;
        redraw();
        SendMessageW(notifyOwner, WM_SETTINGS_CHANGED, WPARAM(w), 0);
    }
    void draw(const DRAWITEMSTRUCT& item) const {
        int id = int(item.CtlID);
        if (id == IDC_PREVIEW)
            view.preview(item, s);
        else if (id >= IDC_COLOR && id < IDC_COLOR + int(std::size(colors))) {
            int i = id - IDC_COLOR;
            drawColorButton(item, swatch(i), automatic(i) ? L"自动" : s.*colors[i], true);
        } else
            view.button(item, s.matchesPreset(id - IDC_PRESET));
    }
};
INT_PTR CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto d = ui::dialogState<Dialog>(w, msg, lp);
    if (msg == WM_INITDIALOG) {
        d->w = w;
        d->init();
        return TRUE;
    }
    if (!d)
        return FALSE;
    if (msg == WM_CLOSE) {
        DestroyWindow(w);
        return TRUE;
    }
    if (msg == WM_SYNC_SETTINGS) {
        d->refresh();
        d->redraw();
        return TRUE;
    }
    if (msg == WM_COMMAND) {
        d->command(LOWORD(wp), HIWORD(wp));
        return TRUE;
    }
    if (msg == WM_DRAWITEM) {
        d->draw(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));
        return TRUE;
    }
    return d->view.message(msg, wp, lp);
}
} // namespace
HWND openAppearanceDialog(HWND owner, Settings& s, HWND existing) {
    return ui::openDialog<Dialog>(existing, IDD_APPEARANCE, proc, owner, s);
}
