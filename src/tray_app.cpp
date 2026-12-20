#include "tray_app.h"
#include "updater.h"
#include "taskbar_bar.h"
#include "appearance_dialog.h"
#include "dialog_ui.h"
#include "device_manager_dialog.h"
#include <dbt.h>
namespace {
constexpr UINT notifyMsg = WM_APP + 4, pollDone = WM_APP + 5;
constexpr UINT WM_UPDATE_CHECKED = WM_APP + 6, WM_UPDATE_READY = WM_APP + 7;
enum Timer : UINT_PTR {
    Poll = 1, Activity, PeriodicUpdate, Wake, Retry, Hardware, Balloon, ReleaseColdPages, StartupUpdate
};
enum Command : UINT {
    Refresh = 1,
    Rescan,
    Appearance,
    Manage,
    Bar,
    IconOnly,
    AlsoTray,
    Lock,
    Reset,
    Separate,
    Alert,
    Startup,
    CheckUpdates,
    AutoUpdates,
    InstallUpdate,
    Quit,
    SkinBase = 100,
    PresetBase = 110,
    Interval = 120,
    DeviceBase = 200
};
constexpr int intervals[] = {30, 60, 180, 300};
// The hook only requests rounded corners. USER32 owns menu placement and scrolling.
LRESULT CALLBACK menuHook(int code, WPARAM wp, LPARAM lp) {
    if (code >= 0) {
        auto& event = *reinterpret_cast<CWPSTRUCT*>(lp);
        if (event.message == WM_CREATE || event.message == WM_SHOWWINDOW) {
            wchar_t cls[32]{};
            GetClassNameW(event.hwnd, cls, 32);
            if (View(cls) == L"#32768") {
                DWORD round = 2;
                DwmSetWindowAttribute(event.hwnd, 33, &round, sizeof round);
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
void add(HMENU menu, UINT id, const Str& title, bool checked = false) {
    AppendMenuW(menu, MF_STRING | (checked ? MF_CHECKED : 0) | (id ? 0 : MF_GRAYED), id, title.c_str());
}
void separator(HMENU menu) {
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
}
HMENU submenu(HMENU parent, const wchar_t* title) {
    Menu child(CreatePopupMenu());
    if (!child || !AppendMenuW(parent, MF_POPUP, UINT_PTR(child.get()), title))
        return nullptr;
    return child.release();
}
Str menuText(Str text) {
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == L'&')
            text.insert(i++, 1, L'&');
        else if (text[i] < 32)
            text[i] = L' ';
    }
    return text;
}
UINT track(HWND owner, HMENU menu, POINT pt) {
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi))
        return 0;
    auto work = mi.rcWork;
    bool left = pt.x >= (work.left + work.right) / 2;
    bool above = pt.y >= (work.top + work.bottom) / 2;
    TPMPARAMS params{sizeof params, {pt.x, pt.y, pt.x + 1, pt.y + 1}};
    if (pt.y >= work.bottom || pt.y < work.top)
        params.rcExclude = {work.left, above ? work.bottom : mi.rcMonitor.top,
                            work.right, above ? mi.rcMonitor.bottom : work.top};
    else if (pt.x >= work.right || pt.x < work.left)
        params.rcExclude = {left ? work.right : mi.rcMonitor.left, work.top,
                            left ? mi.rcMonitor.right : work.left, work.bottom};
    pt.x = std::clamp(pt.x, work.left, work.right - 1);
    pt.y = std::clamp(pt.y, work.top, work.bottom - 1);
    MENUINFO info{};
    info.cbSize = sizeof info;
    info.fMask = MIM_MAXHEIGHT | MIM_APPLYTOSUBMENUS;
    info.cyMax = DWORD(std::max(1L, work.bottom - work.top - 12));
    SetMenuInfo(menu, &info);
    SetForegroundWindow(owner);
    Owner<HHOOK, UnhookWindowsHookEx> hook(
        SetWindowsHookExW(WH_CALLWNDPROC, menuHook, nullptr, GetCurrentThreadId()));
    UINT flags = TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_WORKAREA |
                 (above ? TPM_BOTTOMALIGN : TPM_TOPALIGN) | (left ? TPM_RIGHTALIGN : TPM_LEFTALIGN);
    UINT result = UINT(TrackPopupMenuEx(menu, flags, pt.x, pt.y, owner, &params));
    PostMessageW(owner, WM_NULL, 0, 0);
    return result;
}
Devices shownDevices(const Devices& visible, const Settings& s, size_t primary) {
    Devices shown;
    if (s.ShowSeparateIcons)
        for (const auto& d : visible)
            if (!s.BarHiddenDeviceIds.contains(d.id))
                shown.push_back(d);
    if (shown.empty() && !visible.empty())
        shown.push_back(visible[primary]);
    return shown;
}
bool isShown(const Devices& shown, const Str& id) {
    return std::any_of(shown.begin(), shown.end(), [&](const Device& d) {
        return !_wcsicmp(d.id.c_str(), id.c_str());
    });
}
bool selectDevice(Settings& s, const Devices& shown, const Str& id) {
    if (!s.ShowSeparateIcons) {
        s.PrimaryDeviceId = id;
    } else if (isShown(shown, id)) {
        if (shown.size() == 1)
            return false;
        s.BarHiddenDeviceIds.insert(id);
    } else {
        // Keep the fallback primary selected when adding another device.
        if (shown.size() == 1)
            s.BarHiddenDeviceIds.erase(shown.front().id);
        s.BarHiddenDeviceIds.erase(id);
    }
    return true;
}
struct TrayIcon {
    NOTIFYICONDATAW data{};
    explicit TrayIcon(HWND w, UINT id) {
        data.cbSize = sizeof data;
        data.hWnd = w;
        data.uID = id;
        data.uCallbackMessage = notifyMsg;
    }
    ~TrayIcon() { Shell_NotifyIconW(NIM_DELETE, &data); }
    TrayIcon(const TrayIcon&) = delete;
    bool show(HICON icon, const Str& tip) {
        data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        data.hIcon = icon;
        wcsncpy_s(data.szTip, tip.c_str(), _TRUNCATE);
        bool ok = Shell_NotifyIconW(NIM_MODIFY, &data) || Shell_NotifyIconW(NIM_ADD, &data);
        data.hIcon = nullptr;
        return ok;
    }
};
enum class UpdateAction { Automatic, Manual, Download };
struct UpdateJob {
    Handle cancel{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    UpdateAction action;
    explicit UpdateJob(UpdateAction value) : action(value) {}
    std::atomic<bool> finished = false;
    UpdateCheckResult check;
    DownloadResult download;
};
class Controller {
    HWND w, appearanceWnd{}, deviceWnd{};
    Settings s = Settings::load();
    TaskbarBar bar;
    std::unique_ptr<HidClient> client;
    std::jthread worker, updateWorker;
    std::shared_ptr<UpdateJob> updateJob;
    std::optional<UpdateRelease> availableUpdate;
    std::set<Str> notifiedTags;
    Devices devices;
    std::vector<std::unique_ptr<TrayIcon>> icons;
    std::unique_ptr<TrayIcon> temporary;
    LowAlerts alerts;
    bool busy = false, queued = false, queuedFull = false, queuedRetry = false, pendingFull = false,
         wasIdle = false, menuBusy = false, promptOpen = false, saveError = false;
    ULONGLONG nextProbe = 0;
    DWORD backoff = 5000;
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    Devices visible() const {
        Devices result;
        for (auto d : devices) {
            if (s.HiddenDeviceIds.contains(d.id))
                continue;
            if (auto a = s.DeviceAliases.find(d.id); a != s.DeviceAliases.end())
                d.name = a->second;
            result.push_back(std::move(d));
        }
        return result;
    }
    size_t primary(const Devices& v) const {
        size_t best = 0;
        int score = -1;
        for (size_t i = 0; i < v.size(); i++) {
            auto& d = v[i];
            if (!_wcsicmp(s.PrimaryDeviceId.c_str(), d.id.c_str()))
                return i;
            int rank = 0;
            if (d.type == 3) {
                auto original = std::find_if(devices.begin(), devices.end(), [&](const Device& item) {
                    return item.id == d.id;
                });
                Str model = original == devices.end() ? d.name : original->name;
                CharUpperBuffW(model.data(), DWORD(model.size()));
                rank = model.find(L"PRO X") != Str::npos || model.find(L"SUPERLIGHT") != Str::npos ? 2 : 1;
            }
            if (rank > score) {
                best = i;
                score = rank;
            }
        }
        return best;
    }
    bool offline() const {
        auto v = visible();
        return v.empty() ? devices.empty() : !v[primary(v)].online;
    }
    void schedule(bool full) {
        pendingFull |= full;
        if (idleTime() >= 120000) {
            wasIdle = true;
            return;
        }
        SetTimer(w, Wake, 450, nullptr);
    }
    void refresh(bool full, bool retry = false) {
        if (idleTime() >= 120000) {
            wasIdle = true;
            pendingFull |= full;
            return;
        }
        if (busy) {
            queued = true;
            queuedFull |= full;
            queuedRetry |= retry;
            return;
        }
        busy = true;
        worker = std::jthread([hid = client.get(), window = w, full, retry] {
            hid->poll(full);
            PostMessageW(window, pollDone, retry, 0);
        });
    }
    void notify() {
        Str message;
        std::vector<Str> ids;
        for (const auto& d : devices) {
            if (!alerts.due(d, s))
                continue;
            const auto& name = s.DeviceAliases.contains(d.id) ? s.DeviceAliases.at(d.id) : d.name;
            if (!message.empty())
                message += L"\n";
            message += name.substr(0, 48) + L"  " + std::to_wstring(d.percent) + L"%";
            ids.push_back(d.id);
        }
        if (!ids.empty() && balloon(L"罗技设备电量偏低", message + L"\n请及时充电或更换电池。"))
            alerts.delivered(ids);
    }
    bool balloon(const Str& title, const Str& message) {
        const bool create = icons.empty() && !temporary;
        if (create)
            temporary = std::make_unique<TrayIcon>(w, 0x7000);
        auto data = (icons.empty() ? temporary : icons.front())->data;
        data.uFlags = NIF_INFO;
        data.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON;
        data.hBalloonIcon = appIcon();
        wcsncpy_s(data.szInfoTitle, title.c_str(), _TRUNCATE);
        wcsncpy_s(data.szInfo, message.c_str(), _TRUNCATE);
        if (!icons.empty())
            return Shell_NotifyIconW(NIM_MODIFY, &data) != FALSE;

        // Explorer can drop a separate balloon sent immediately after adding the icon.
        data.uFlags |= NIF_MESSAGE | NIF_ICON | NIF_TIP;
        data.hIcon = data.hBalloonIcon;
        wcscpy_s(data.szTip, L"LogiBatteryTray");
        if (!Shell_NotifyIconW(create ? NIM_ADD : NIM_MODIFY, &data)) {
            temporary.reset();
            return false;
        }
        SetTimer(w, Balloon, 30000, nullptr);
        return true;
    }
    void scheduleUpdates() {
        if (s.AutoCheckUpdates) {
            SetTimer(w, StartupUpdate, 30000, nullptr);
            SetTimer(w, PeriodicUpdate, 6 * 3600 * 1000, nullptr);
        } else {
            KillTimer(w, StartupUpdate);
            KillTimer(w, PeriodicUpdate);
        }
    }
    void showWarning(const Str& text) {
        bool nested = std::exchange(promptOpen, true);
        warn(text);
        promptOpen = nested;
        if (!nested)
            finishUpdate();
    }
    void beginUpdate(UpdateAction action) {
        if (updateJob || (action == UpdateAction::Download && !availableUpdate))
            return;
        auto job = std::make_shared<UpdateJob>(action);
        if (!job->cancel) {
            if (action != UpdateAction::Automatic)
                showWarning(L"无法启动更新任务。");
            return;
        }
        updateJob = job;
        auto release = action == UpdateAction::Download ? availableUpdate : std::nullopt;
        updateWorker = std::jthread([job, window = w, release = std::move(release)] {
            if (release)
                job->download = downloadUpdate(*release, job->cancel.get());
            else
                job->check = checkForUpdate(job->cancel.get());
            job->finished = true;
            if (WaitForSingleObject(job->cancel.get(), 0) == WAIT_TIMEOUT)
                PostMessageW(window, release ? WM_UPDATE_READY : WM_UPDATE_CHECKED, 0, 0);
        });
    }
    void finishUpdate() {
        // Menus and message boxes pump messages in a nested loop.
        if (menuBusy || promptOpen || !updateJob || !updateJob->finished)
            return;
        auto job = std::move(updateJob);
        if (job->action == UpdateAction::Download) {
            auto& result = job->download;
            if (!result.error.empty())
                showWarning(result.error);
            else if (launchUpdateAndExit(result.path))
                PostQuitMessage(0);
            else
                showWarning(L"无法启动新版本，请检查文件权限。");
        } else {
            auto& result = job->check;
            if (result.status != UpdateCheckResult::Error)
                availableUpdate = std::move(result.release);
            if (job->action == UpdateAction::Manual) {
                const Str verTag = currentVersionTag();
                const Str title = L"LogiBatteryTray " + verTag + L" · 检查更新";
                constexpr UINT flags = MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST;
                promptOpen = true;
                if (result.status == UpdateCheckResult::Error)
                    showWarning(result.error);
                else if (!availableUpdate) {
                    const Str upToDateMsg = L"当前已是最新版本 (" + verTag + L")。";
                    MessageBoxW(nullptr, upToDateMsg.c_str(), title.c_str(), MB_OK | flags);
                } else {
                    Str prompt = L"发现新版本 " + availableUpdate->tag;
                    if (!availableUpdate->notes.empty())
                        prompt += L"\n\n" + availableUpdate->notes.substr(0, 400);
                    prompt += L"\n\n是否立即下载并安装？";
                    if (MessageBoxW(nullptr, prompt.c_str(), title.c_str(), MB_YESNO | flags) == IDYES)
                        beginUpdate(UpdateAction::Download);
                }
                promptOpen = false;
            } else if (s.AutoCheckUpdates && result.status == UpdateCheckResult::Available &&
                       !notifiedTags.contains(availableUpdate->tag) &&
                       balloon(L"发现新版本 " + availableUpdate->tag,
                               L"点击任务栏电量条菜单即可自动下载并更新。"))
                notifiedTags.insert(availableUpdate->tag);
        }
    }
    void paint() {
        auto v = visible();
        Str tip;
        if (v.empty())
            tip = devices.empty() ? L"罗技电量监控\n未检测到在线设备" : L"所有设备已隐藏，点击管理设备";
        for (auto& d : v) {
            if (!tip.empty())
                tip += L"\n";
            tip += d.description();
        }
        auto selected = primary(v);
        auto shown = shownDevices(v, s, selected);
        if (shown.empty())
            shown.emplace_back();
        bar.update(shown, tip);
        bool barActive = s.ShowTaskbarBar && bar;
        size_t count = barActive ? (s.ShowTrayIconWithBar ? 1 : 0) : shown.size();
        icons.resize(count);
        int size = std::max(16, GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem()));
        for (size_t i = 0; i < count; i++) {
            if (!icons[i])
                icons[i] = std::make_unique<TrayIcon>(w, UINT(i + 1));
            auto& d = barActive && !v.empty() ? v[selected] : shown[i];
            auto icon = renderIcon(d, size, s);
            bool showAll = count == 1 || shown.size() < v.size();
            icons[i]->show(icon ? icon.get() : appIcon(), showAll ? tip : d.description());
        }
        notify();
    }
    void changed(HWND sender = nullptr) {
        for (HWND dialog : {appearanceWnd, deviceWnd})
            if (dialog && dialog != sender)
                SendMessageW(dialog, WM_SYNC_SETTINGS, 0, 0);
        if (!s.save() && !saveError) {
            saveError = true;
            showWarning(L"无法保存设置，请检查程序目录和本地应用数据目录的写入权限。");
        }
        paint();
    }
    void popup(POINT point) {
        if (menuBusy || promptOpen)
            return;
        Menu menu(CreatePopupMenu());
        auto root = menu.get();
        if (updateJob && updateJob->action == UpdateAction::Download) {
            add(root, 0, L"正在下载更新...");
            separator(root);
        } else if (availableUpdate) {
            add(root, updateJob ? 0u : InstallUpdate, L"★ 发现新版本 " + availableUpdate->tag + L"（点击更新）");
            separator(root);
        }
        auto v = visible();
        const auto shown = shownDevices(v, s, primary(v));
        if (v.empty())
            add(root, 0, devices.empty() ? L"未检测到设备" : L"所有设备已隐藏");
        for (size_t i = 0; i < v.size(); i++) {
            auto d = v[i];
            if (d.name.size() > 35)
                d.name = d.name.substr(0, 32) + L"…";
            add(root, DeviceBase + UINT(i), menuText(d.description()), isShown(shown, d.id));
        }
        separator(root);
        add(root, Refresh, L"立即刷新");
        add(root, Rescan, L"重新扫描设备");
        add(root, Appearance, L"外观与颜色设置...");
        add(root, Manage, L"设备管理与独立样式...");
        auto skins = submenu(root, L"图标皮肤");
        for (UINT i = 0; i < 5; i++)
            add(skins, SkinBase + i, skinNames[i], i == UINT(s.skin));
        auto palette = submenu(root, L"快捷配色");
        for (UINT i = 0; i < 6; i++)
            add(palette, PresetBase + i, presets[i].name, s.matchesPreset(int(i)));
        auto layout = submenu(root, L"任务栏横条");
        add(layout, Bar, L"显示横条", s.ShowTaskbarBar);
        add(layout, IconOnly, L"仅显示图标", !s.ShowBatteryNumber);
        add(layout, AlsoTray, L"同时显示托盘小图标", s.ShowTrayIconWithBar);
        add(layout, Lock, L"锁定横条位置", s.LockBarPosition);
        add(layout, Reset, L"重置到 ^ 左侧");
        add(root, Separate, L"多设备并排显示", s.ShowSeparateIcons);
        add(root, Alert, L"低电量桌面提醒", s.EnableLowBatteryNotification);
        auto freq = submenu(root, L"刷新频率");
        const wchar_t* labels[] = {L"30 秒", L"1 分钟（默认）", L"3 分钟", L"5 分钟"};
        for (UINT i = 0; i < 4; i++)
            add(freq, Interval + i, labels[i], s.PollIntervalSeconds == intervals[i]);
        add(root, Startup, L"开机自动启动", !autoStart().empty());
        add(root, updateJob ? 0u : CheckUpdates,
            (updateJob && updateJob->action != UpdateAction::Download) ? L"正在检查更新..." : L"检查更新...");
        add(root, AutoUpdates, L"自动检查更新（每 6 小时）", s.AutoCheckUpdates);
        separator(root);
        add(root, 0, L"LogiBatteryTray " + currentVersionTag());
        add(root, Quit, L"退出");
        menuBusy = true;
        UINT id = track(w, root, point);
        menuBusy = false;
        bool save = true;
        switch (id) {
        case 0:
            save = false;
            break;
        case Refresh:
        case Rescan:
            refresh(id == Rescan);
            save = false;
            break;
        case Appearance:
            appearanceWnd = openAppearanceDialog(w, s, appearanceWnd);
            save = false;
            break;
        case Manage:
            deviceWnd = openDeviceManagerDialog(w, s, devices, deviceWnd);
            save = false;
            break;
        case Bar:
            s.ShowTaskbarBar = !s.ShowTaskbarBar;
            break;
        case IconOnly:
            s.ShowBatteryNumber = !s.ShowBatteryNumber;
            break;
        case AlsoTray:
            s.ShowTrayIconWithBar = !s.ShowTrayIconWithBar;
            break;
        case Lock:
            s.LockBarPosition = !s.LockBarPosition;
            break;
        case Reset:
            s.BarGapFromTray = -2;
            break;
        case Separate:
            s.ShowSeparateIcons = !s.ShowSeparateIcons;
            break;
        case Alert:
            s.EnableLowBatteryNotification = !s.EnableLowBatteryNotification;
            break;
        case Startup:
            if (!setAutoStart(autoStart().empty()))
                showWarning(L"无法修改开机自动启动项。");
            save = false;
            break;
        case CheckUpdates:
        case InstallUpdate:
            beginUpdate(id == InstallUpdate ? UpdateAction::Download : UpdateAction::Manual);
            save = false;
            break;
        case AutoUpdates:
            s.AutoCheckUpdates = !s.AutoCheckUpdates;
            scheduleUpdates();
            break;
        case Quit:
            PostQuitMessage(0);
            save = false;
            break;
        default:
            if (id >= DeviceBase && id - DeviceBase < v.size())
                save = selectDevice(s, shown, v[id - DeviceBase].id);
            else if (id >= SkinBase && id < SkinBase + 5)
                s.skin = Skin(id - SkinBase);
            else if (id >= PresetBase && id < PresetBase + 6)
                s.preset(int(id - PresetBase));
            else if (id >= Interval && id < Interval + 4) {
                s.PollIntervalSeconds = intervals[id - Interval];
                SetTimer(w, Poll, s.PollIntervalSeconds * 1000, nullptr);
            }
            break;
        }
        if (save)
            changed();
        if (id != Quit) {
            bar.afterMenu();
            finishUpdate();
        }
    }
    void timer(UINT_PTR id) {
        if (id >= Wake && id <= StartupUpdate)
            KillTimer(w, id);
        switch (id) {
        case StartupUpdate:
        case PeriodicUpdate:
            if (s.AutoCheckUpdates && !menuBusy && !promptOpen)
                beginUpdate(UpdateAction::Automatic);
            else if (s.AutoCheckUpdates && !updateJob)
                SetTimer(w, StartupUpdate, 30000, nullptr);
            break;
        case Poll:
            refresh(false);
            break;
        case Wake:
            refresh(std::exchange(pendingFull, false), true);
            break;
        case Retry:
            if (offline())
                refresh(devices.empty());
            break;
        case Hardware:
            refresh(true, true);
            break;
        case Balloon:
            temporary.reset();
            break;
        case ReleaseColdPages:
            // Once after initialization or closing settings, let the OS reclaim cold setup and font pages.
            if (!menuBusy && !promptOpen && !appearanceWnd && !deviceWnd && !busy)
                SetProcessWorkingSetSize(GetCurrentProcess(), SIZE_T(-1), SIZE_T(-1));
            break;
        case Activity: {
            auto idle = idleTime();
            if (idle >= 45000) {
                wasIdle = true;
                break;
            }
            if (idle > 2500)
                break;
            auto now = GetTickCount64();
            if (wasIdle) {
                wasIdle = false;
                backoff = 5000;
                nextProbe = now + backoff;
                schedule(devices.empty());
            } else if (!busy && now >= nextProbe && offline()) {
                nextProbe = now + backoff;
                backoff = std::min(30000UL, backoff * 2);
                schedule(devices.empty());
            }
            break;
        }
        }
    }

  public:
    explicit Controller(HWND window) : w(window), bar(w, s), client(std::make_unique<HidClient>(w)) {}
    ~Controller() {
        if (updateJob)
            SetEvent(updateJob->cancel.get());
        client->cancel();
        // Even opening a device can stall in a driver. Keep all thread state alive off the UI thread.
        std::thread drain([hid = std::move(client), poller = std::move(worker),
                           updater = std::move(updateWorker)]() mutable {
            if (updater.joinable())
                updater.join();
            if (poller.joinable())
                poller.join();
            hid.reset();
        });
        if (WaitForSingleObject(drain.native_handle(), 1000) == WAIT_OBJECT_0)
            drain.join();
        else
            drain.detach();
    }
    bool dialogMessage(MSG& msg) const {
        return (appearanceWnd && IsDialogMessageW(appearanceWnd, &msg)) ||
               (deviceWnd && IsDialogMessageW(deviceWnd, &msg));
    }
    void closeDialogs() {
        if (appearanceWnd)
            DestroyWindow(appearanceWnd);
        if (deviceWnd)
            DestroyWindow(deviceWnd);
    }
    void start() {
        scheduleUpdates();
        SetTimer(w, Poll, s.PollIntervalSeconds * 1000, nullptr);
        SetTimer(w, Activity, 1000, nullptr);
        nextProbe = GetTickCount64() + backoff;
        paint();
        refresh(true);
        SetTimer(w, ReleaseColdPages, 5000, nullptr);
    }
    LRESULT dispatch(UINT msg, WPARAM wp, LPARAM lp) {
        if (taskbarCreated && msg == taskbarCreated) {
            temporary.reset();
            paint();
            return 0;
        }
        switch (msg) {
        case WM_UPDATE_CHECKED:
        case WM_UPDATE_READY:
            finishUpdate();
            return 0;
        case WM_TIMER:
            timer(wp);
            return 0;
        case WM_BAR_MENU:
            popup({LONG(wp), LONG(lp)});
            return 0;
        case WM_DIALOG_CLOSED:
            if (HWND(wp) == appearanceWnd)
                appearanceWnd = nullptr;
            if (HWND(wp) == deviceWnd)
                deviceWnd = nullptr;
            SetTimer(w, ReleaseColdPages, 1500, nullptr);
            return 0;
        case WM_SETTINGS_CHANGED:
            changed(HWND(wp));
            return 0;
        case notifyMsg:
            if (lp == WM_RBUTTONUP || lp == WM_LBUTTONUP || lp == NIN_SELECT || lp == NIN_KEYSELECT) {
                POINT pos{};
                GetCursorPos(&pos);
                popup(pos);
            }
            if (wp == 0x7000 &&
                (lp == NIN_BALLOONTIMEOUT || lp == NIN_BALLOONUSERCLICK || lp == NIN_BALLOONHIDE))
                temporary.reset();
            return 0;
        case WM_HID_CHANGED:
        case pollDone:
            devices = client->snapshot();
            if (!offline())
                backoff = 5000;
            paint();
            if (msg == WM_HID_CHANGED) {
                if (wp)
                    schedule(wp == 2);
            } else {
                busy = false;
                if (wp && offline())
                    SetTimer(w, Retry, 1400, nullptr);
                if (std::exchange(queued, false))
                    refresh(std::exchange(queuedFull, false), std::exchange(queuedRetry, false));
            }
            return 0;
        case WM_DEVICECHANGE:
            if (wp == DBT_DEVNODES_CHANGED)
                SetTimer(w, Hardware, 1500, nullptr);
            return TRUE;
        case WM_POWERBROADCAST:
            if (wp == PBT_APMRESUMEAUTOMATIC)
                SetTimer(w, Hardware, 3000, nullptr);
            return TRUE;
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
        case WM_DISPLAYCHANGE:
            paint();
            return 0;
        case WM_CLOSE:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(w, msg, wp, lp);
    }
};
LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto controller = reinterpret_cast<Controller*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    return controller ? controller->dispatch(msg, wp, lp) : DefWindowProcW(w, msg, wp, lp);
}
} // namespace
int runTray() {
    WNDCLASSW wc{};
    wc.hInstance = instance();
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"LogiBatteryController";
    wc.hIcon = appIcon();
    RegisterClassW(&wc);
    Window window(CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"LogiBatteryTray", WS_POPUP, 0, 0, 0,
                                  0, nullptr, nullptr, instance(), nullptr));
    if (!window)
        return 1;
    Controller app(window.get());
    SetWindowLongPtrW(window.get(), GWLP_USERDATA, LONG_PTR(&app));
    app.start();
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (app.dialogMessage(msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    app.closeDialogs();
    SetWindowLongPtrW(window.get(), GWLP_USERDATA, 0);
    return int(msg.wParam);
}
