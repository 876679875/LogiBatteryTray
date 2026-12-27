#include "device_manager_dialog.h"
#include "color_picker.h"
#include "taskbar_bar.h"
#include "tray_app.h"
namespace {
struct Manager {
    HWND notifyOwner;
    Settings& s;
    Settings copy;
    std::set<Str, LessId> editedBars;
    Manager(HWND owner, Settings& settings, Devices list)
        : notifyOwner(owner), s(settings), copy(settings), devices(std::move(list)) {}
    Devices devices;
    int selected = -1;
    bool pickingColor = false;
    Str normalColor;
    COLORREF custom[16]{};
    ui::DialogUi view;
    COLORREF swatch() const {
        if (!normalColor.empty())
            return rgb(normalColor);
        if (!copy.AutoAdaptNormalColor)
            return rgb(copy.NormalColorHex);
        return automaticInk(view.previewLight(copy)).ToCOLORREF();
    }
    void refreshColor(HWND w) const {
        SetDlgItemTextW(w, IDC_DEV_COLOR, normalColor.empty() ? L"跟随全局" : normalColor.c_str());
        InvalidateRect(GetDlgItem(w, IDC_DEV_COLOR), nullptr, FALSE);
        EnableWindow(GetDlgItem(w, IDC_DEV_COLOR_RESET), !normalColor.empty());
    }
    void measure(HWND w) const {
        HWND list = GetDlgItem(w, IDC_LIST);
        MemoryDC dc(CreateCompatibleDC(nullptr));
        Selection font(dc.get(), HFONT(SendMessageW(list, WM_GETFONT, 0, 0)));
        LONG width = 0;
        for (int i = 0, count = int(SendMessageW(list, LB_GETCOUNT, 0, 0)); i < count; ++i) {
            int n = int(SendMessageW(list, LB_GETTEXTLEN, i, 0));
            if (n <= 0)
                continue;
            Str text(size_t(n) + 1, 0);
            SendMessageW(list, LB_GETTEXT, i, LPARAM(text.data()));
            SIZE size{};
            if (GetTextExtentPoint32W(dc.get(), text.data(), n, &size))
                width = std::max(width, size.cx);
        }
        SendMessageW(list, LB_SETHORIZONTALEXTENT, width + 12, 0);
    }
    void store(HWND w) {
        if (selected < 0)
            return;
        const auto& id = devices[selected].id;
        int length = GetWindowTextLengthW(GetDlgItem(w, IDC_ALIAS));
        Str text(size_t(length) + 1, 0);
        text.resize(GetDlgItemTextW(w, IDC_ALIAS, text.data(), length + 1));
        if (text.find_first_not_of(L" \t") == Str::npos)
            copy.DeviceAliases.erase(id);
        else
            copy.DeviceAliases[id] = text;
        if (IsDlgButtonChecked(w, IDC_HIDE) == BST_CHECKED)
            copy.HiddenDeviceIds.insert(id);
        else
            copy.HiddenDeviceIds.erase(id);
        if (IsDlgButtonChecked(w, IDC_DEV_BAR) == BST_CHECKED)
            copy.BarHiddenDeviceIds.erase(id);
        else
            copy.BarHiddenDeviceIds.insert(id);
        auto index = [w](int control) {
            return std::max(0, int(SendDlgItemMessageW(w, control, CB_GETCURSEL, 0, 0)));
        };
        DeviceStyle style;
        if (int skin = index(IDC_DEV_SKIN))
            style.skin = Skin(skin - 1);
        if (int num = index(IDC_DEV_NUM))
            style.showNumber = num == 1;
        style.icon = DeviceIcon(index(IDC_DEV_ICON));
        style.normalColorHex = normalColor;
        if (style.isDefault())
            copy.DeviceStyles.erase(id);
        else
            copy.DeviceStyles[id] = std::move(style);
    }
    void updateBarEnabled(HWND w) const {
        EnableWindow(GetDlgItem(w, IDC_DEV_BAR), selected >= 0 && IsDlgButtonChecked(w, IDC_HIDE) != BST_CHECKED);
    }
    void select(HWND w) {
        store(w);
        selected = int(SendDlgItemMessageW(w, IDC_LIST, LB_GETCURSEL, 0, 0));
        view.invalidate(IDC_DEV_PREVIEW);
        if (selected < 0)
            return;
        const auto& id = devices[selected].id;
        auto it = copy.DeviceAliases.find(id);
        SetDlgItemTextW(w, IDC_ALIAS, it == copy.DeviceAliases.end() ? L"" : it->second.c_str());
        CheckDlgButton(w, IDC_HIDE, copy.HiddenDeviceIds.contains(id) ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(w, IDC_DEV_BAR, copy.BarHiddenDeviceIds.contains(id) ? BST_UNCHECKED : BST_CHECKED);
        updateBarEnabled(w);
        DeviceStyle style;
        if (auto saved = copy.styleFor(id))
            style = *saved;
        SendDlgItemMessageW(w, IDC_DEV_SKIN, CB_SETCURSEL, style.skin ? int(*style.skin) + 1 : 0, 0);
        SendDlgItemMessageW(w, IDC_DEV_ICON, CB_SETCURSEL, int(style.icon), 0);
        SendDlgItemMessageW(w, IDC_DEV_NUM, CB_SETCURSEL, !style.showNumber ? 0 : *style.showNumber ? 1 : 2, 0);
        normalColor = style.normalColorHex;
        refreshColor(w);
    }
    void populate(HWND w, const Str& previous) {
        selected = -1;
        int index = 0;
        SendDlgItemMessageW(w, IDC_LIST, LB_RESETCONTENT, 0, 0);
        for (const auto& d : devices) {
            Str label = d.name + L"  ·  PID " + hex(d.pid, 4) + L" / " + hex(d.slot) +
                        (d.online ? L"" : L"  (离线)");
            auto row = SendDlgItemMessageW(w, IDC_LIST, LB_ADDSTRING, 0, LPARAM(label.c_str()));
            if (d.id == previous)
                index = int(row);
        }
        for (int id : {IDC_LIST, IDC_ALIAS, IDC_HIDE, IDC_DEV_BAR, IDC_DEV_SKIN, IDC_DEV_ICON, IDC_DEV_NUM,
                       IDC_DEV_COLOR, IDC_DEV_COLOR_RESET})
            EnableWindow(GetDlgItem(w, id), !devices.empty());
        if (devices.empty()) {
            SendDlgItemMessageW(w, IDC_LIST, LB_ADDSTRING, 0,
                                LPARAM(L"尚未发现设备，请唤醒设备后重新扫描。"));
            SetDlgItemTextW(w, IDC_ALIAS, L"");
        } else {
            SendDlgItemMessageW(w, IDC_LIST, LB_SETCURSEL, index, 0);
            select(w);
        }
        measure(w);
    }
    void sync(HWND w) {
        if (s.IconTheme != copy.IconTheme)
            view.syncBackdrop(s);
        Settings updated = s;
        updated.DeviceAliases = std::move(copy.DeviceAliases);
        updated.HiddenDeviceIds = std::move(copy.HiddenDeviceIds);
        updated.DeviceStyles = std::move(copy.DeviceStyles);
        // The tray menu can change bar visibility while this draft is open.
        for (const auto& id : editedBars) {
            if (copy.BarHiddenDeviceIds.contains(id))
                updated.BarHiddenDeviceIds.insert(id);
            else
                updated.BarHiddenDeviceIds.erase(id);
        }
        copy = std::move(updated);
        if (selected >= 0)
            CheckDlgButton(w, IDC_DEV_BAR, copy.BarHiddenDeviceIds.contains(devices[selected].id)
                                               ? BST_UNCHECKED : BST_CHECKED);
        view.refreshPreview(IDC_DEV_PREVIEW);
        view.invalidate(IDC_DEV_COLOR);
    }
};
INT_PTR CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto m = ui::dialogState<Manager>(w, msg, lp);
    if (msg == WM_INITDIALOG) {
        m->view.init(w, m->copy);
        SendDlgItemMessageW(w, IDC_ALIAS, EM_SETLIMITTEXT, 100, 0);
        SendDlgItemMessageW(w, IDC_DEV_SKIN, CB_ADDSTRING, 0, LPARAM(L"跟随全局"));
        for (auto name : skinNames)
            SendDlgItemMessageW(w, IDC_DEV_SKIN, CB_ADDSTRING, 0, LPARAM(name));
        for (auto name : {L"自动识别", L"鼠标", L"键盘", L"耳机"})
            SendDlgItemMessageW(w, IDC_DEV_ICON, CB_ADDSTRING, 0, LPARAM(name));
        for (auto name : {L"跟随全局", L"显示数字", L"仅显示图标"})
            SendDlgItemMessageW(w, IDC_DEV_NUM, CB_ADDSTRING, 0, LPARAM(name));
        m->populate(w, {});
        return TRUE;
    }
    if (!m)
        return FALSE;
    if (msg == WM_CLOSE) {
        DestroyWindow(w);
        return TRUE;
    }
    if (msg == WM_SYNC_SETTINGS) {
        m->sync(w);
        return TRUE;
    }
    if (msg == WM_APP)
        m->measure(w);
    if (msg == WM_DRAWITEM) {
        const auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if (wp == IDC_DEV_COLOR)
            drawColorButton(item, m->swatch(), m->normalColor.empty() ? L"跟随全局" : m->normalColor, false);
        else if (wp == IDC_DEV_PREVIEW)
            m->view.preview(item, m->copy, m->selected < 0 ? nullptr : &m->devices[m->selected]);
        else
            m->view.button(item);
        return TRUE;
    }
    if (msg == WM_COMMAND) {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (id == IDOK || id == IDCANCEL) {
            if (id == IDOK) {
                m->store(w);
                auto& draft = m->copy;
                if (std::none_of(m->devices.begin(), m->devices.end(), [&](const Device& d) {
                        return !draft.HiddenDeviceIds.contains(d.id) && !draft.BarHiddenDeviceIds.contains(d.id);
                    }))
                    if (auto primary = primaryDevice(m->devices, draft))
                        draft.BarHiddenDeviceIds.erase(primary->id);
                m->s.DeviceAliases = std::move(m->copy.DeviceAliases);
                m->s.HiddenDeviceIds = std::move(m->copy.HiddenDeviceIds);
                m->s.BarHiddenDeviceIds = std::move(m->copy.BarHiddenDeviceIds);
                m->s.DeviceStyles = std::move(m->copy.DeviceStyles);
                SendMessageW(m->notifyOwner, WM_SETTINGS_CHANGED, WPARAM(w), 0);
            }
            DestroyWindow(w);
        } else if (ui::isBackdrop(id) && code == BN_CLICKED) {
            m->view.backdrop = id;
            m->view.refreshPreview(IDC_DEV_PREVIEW);
            m->view.invalidate(IDC_DEV_COLOR);
        } else if (id == IDC_LIST && code == LBN_SELCHANGE)
            m->select(w);
        else if (id == IDC_HIDE && code == BN_CLICKED)
            m->updateBarEnabled(w);
        else if (id == IDC_DEV_BAR && code == BN_CLICKED && m->selected >= 0) {
            m->editedBars.insert(m->devices[m->selected].id);
            m->store(w);
        } else if ((code == CBN_SELCHANGE && (id == IDC_DEV_SKIN || id == IDC_DEV_ICON || id == IDC_DEV_NUM)) ||
                 (code == BN_CLICKED && (id == IDC_DEV_COLOR || id == IDC_DEV_COLOR_RESET))) {
            if (id == IDC_DEV_COLOR) {
                if (m->pickingColor || m->selected < 0)
                    return TRUE;
                Str targetId = m->devices[m->selected].id, picked;
                COLORREF custom[16];
                std::copy_n(m->custom, 16, custom);
                m->pickingColor = true;
                bool ok = chooseColor(w, picked, m->swatch(), custom);
                if (!IsWindow(w) || GetWindowLongPtrW(w, DWLP_USER) != LONG_PTR(m))
                    return TRUE;
                m->pickingColor = false;
                if (m->selected < 0 || m->devices[m->selected].id != targetId)
                    return TRUE;
                std::copy_n(custom, 16, m->custom);
                if (!ok)
                    return TRUE;
                m->normalColor = std::move(picked);
            }
            if (id == IDC_DEV_COLOR_RESET)
                m->normalColor.clear();
            m->store(w);
            m->refreshColor(w);
            m->view.invalidate(IDC_DEV_PREVIEW);
        }
        return TRUE;
    }
    return m->view.message(msg, wp, lp);
}
} // namespace
HWND openDeviceManagerDialog(HWND owner, Settings& s, Devices devices, HWND existing) {
    if (IsWindow(existing)) {
        auto m = reinterpret_cast<Manager*>(GetWindowLongPtrW(existing, DWLP_USER));
        if (!m || m->pickingColor) {
            SetForegroundWindow(GetLastActivePopup(existing));
            return existing;
        }
        m->store(existing);
        Str previous = m->selected < 0 ? Str{} : m->devices[m->selected].id;
        m->devices = std::move(devices);
        m->populate(existing, previous);
    }
    return ui::openDialog<Manager>(existing, IDD_DEVICES, proc, owner, s, std::move(devices));
}
