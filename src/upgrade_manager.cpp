#include "upgrade_manager.h"
#include "settings.h"
#include "updater.h"
#include <tlhelp32.h>
namespace {
bool equal(const Str& a, const Str& b) {
    return !_wcsicmp(a.c_str(), b.c_str());
}
bool candidateName(const Str& name) {
    return name.size() >= 19 && !_wcsnicmp(name.c_str(), L"LogiBatteryTray", 15) &&
           equal(name.substr(name.size() - 4), L".exe");
}
bool exists(const Str& p) {
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}
// Fails safe (returns true) on access-denied or transient lookup errors so destructive guards never fail open.
bool existsOrUnknown(const Str& p) {
    if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES)
        return true;
    DWORD err = GetLastError();
    return err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND;
}
} // namespace
namespace upgrade {
bool older(const Str& path) {
    auto dir = folder(path);
    auto attrs = GetFileAttributesW(path.c_str());
    if (dir.empty() || attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        !candidateName(path.substr(dir.size())) || existsOrUnknown(dir + L"LogiBatteryTray.dll") ||
        equal(path, exePath()))
        return false;
    auto version = productVersion(path);
    return version && *version < currentVersion();
}
Str image(HANDLE h) {
    Str p(32768, 0);
    DWORD n = DWORD(p.size());
    if (!QueryFullProcessImageNameW(h, 0, p.data(), &n))
        return {};
    p.resize(n);
    return p;
}
} // namespace upgrade
namespace {
using upgrade::image;
using upgrade::older;
using upgrade::openFile;
using upgrade::reopenChecked;
struct Legacy {
    Str path;
    Handle file;
    std::vector<Handle> processes;
};
std::vector<Legacy> discover(const Str& run) {
    std::vector<Legacy> found;
    auto add = [&](const Str& path, Handle process = {}) {
        auto it = std::find_if(found.begin(), found.end(), [&](auto& x) {
            return equal(path, x.path) && reopenChecked(path, x.file.get(), FILE_READ_ATTRIBUTES);
        });
        if (it == found.end()) {
            // Pin the path during version checks, then retain a read handle denying writes.
            auto lock = openFile(path, GENERIC_READ);
            if (!lock || !older(path))
                return;
            Handle file(ReOpenFile(lock.get(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, 0));
            if (!file)
                return;
            found.push_back({path, std::move(file), {}});
            it = std::prev(found.end());
        }
        if (process)
            it->processes.push_back(std::move(process));
    };
    Handle processes(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    if (processes && Process32FirstW(processes.get(), &entry)) {
        do {
            DWORD pid = entry.th32ProcessID, other = 0;
            if (pid == GetCurrentProcessId() || !candidateName(entry.szExeFile) ||
                !ProcessIdToSessionId(pid, &other) || other != session)
                continue;
            Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
            if (proc) {
                Str path = image(proc.get());
                add(path, std::move(proc));
            }
        } while (Process32NextW(processes.get(), &entry));
    }
    if (!run.empty()) {
        int argc = 0;
        Owner<LPWSTR*, LocalFree> args(CommandLineToArgvW(run.c_str(), &argc));
        if (args && argc)
            add(args.get()[0]);
        if (run.front() != L'"') {
            Str lower = run;
            CharLowerBuffW(lower.data(), DWORD(lower.size()));
            auto end = lower.find(L".exe");
            if (end != Str::npos)
                add(run.substr(0, end + 4));
        }
    }
    Str dir = folder(exePath());
    WIN32_FIND_DATAW f{};
    Owner<HANDLE, FindClose> find(FindFirstFileW((dir + L"LogiBatteryTray*.exe").c_str(), &f));
    if (find)
        do {
            add(dir + f.cFileName);
        } while (FindNextFileW(find.get(), &f));
    return found;
}
struct WindowList {
    DWORD pid;
    std::vector<HWND> handles;
};
BOOL CALLBACK collectWindows(HWND window, LPARAM param) {
    auto* list = reinterpret_cast<WindowList*>(param);
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner == list->pid && list->handles.size() < 256)
        list->handles.push_back(window);
    return TRUE;
}
bool stop(const Legacy& old) {
    for (auto& proc : old.processes) {
        if (WaitForSingleObject(proc.get(), 0) == WAIT_OBJECT_0)
            continue;
        Str procPath = image(proc.get());
        if (procPath.empty() || !reopenChecked(procPath, old.file.get(), FILE_READ_ATTRIBUTES)) {
            if (WaitForSingleObject(proc.get(), 0) == WAIT_OBJECT_0)
                continue;
            return false;
        }
        DWORD pid = GetProcessId(proc.get());
        if (!pid)
            return false;
        // 1) Collect all top-level and message-only HWNDs first, then post WM_CLOSE cleanly
        WindowList targets{pid, {}};
        EnumWindows(collectWindows, LPARAM(&targets));
        int guard = 4096;
        for (HWND msg = FindWindowExW(HWND_MESSAGE, nullptr, nullptr, nullptr); msg && guard--;
             msg = FindWindowExW(HWND_MESSAGE, msg, nullptr, nullptr))
            collectWindows(msg, LPARAM(&targets));
        for (HWND h : targets.handles) {
            DWORD owner = 0;
            GetWindowThreadProcessId(h, &owner);
            if (owner == pid)
                PostMessageW(h, WM_CLOSE, 0, 0);
        }
        if (WaitForSingleObject(proc.get(), 1000) == WAIT_OBJECT_0)
            continue;
        // 2) Legacy C# WinForms v1.0/v1.1/v1.2 uses ApplicationContext without a MainForm, so WM_CLOSE
        //    alone does not exit its message loop. Re-verify file identity before forcing termination.
        procPath = image(proc.get());
        if (procPath.empty() || !reopenChecked(procPath, old.file.get(), FILE_READ_ATTRIBUTES)) {
            if (WaitForSingleObject(proc.get(), 0) == WAIT_OBJECT_0)
                continue;
            return false;
        }
        Handle term(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid));
        if (!term || !TerminateProcess(term.get(), 0)) {
            if (WaitForSingleObject(proc.get(), 0) == WAIT_OBJECT_0)
                continue;
            return false;
        }
        if (WaitForSingleObject(proc.get(), 3000) != WAIT_OBJECT_0)
            return false;
    }
    return true;
}
bool removeLegacy(Legacy& old) {
    if (existsOrUnknown(folder(old.path) + L"LogiBatteryTray.dll")) {
        warn(L"旧版目录包含额外程序组件，无法安全删除，已保留：\n" + old.path);
        return false;
    }
    bool deleted = false;
    for (int attempt = 0; attempt < 10; attempt++) {
        auto file = reopenChecked(old.path, old.file.get(), DELETE | FILE_READ_ATTRIBUTES);
        if (file && deleteByHandle(file.get())) {
            deleted = true;
            break;
        }
        Sleep(100);
    }
    if (!deleted) {
        warn(L"旧版文件正被系统占用或已变化，无法自动删除，已保留：\n" + old.path);
        return false;
    }
    old.file = {};
    return true;
}
} // namespace
bool SingleInstance::acquire() {
    mutex = Handle(CreateMutexW(nullptr, FALSE, L"Local\\LogiBatteryTray_SingleInstance_v1"));
    if (!mutex)
        return false;
    auto take = [&](DWORD timeout) {
        auto rc = WaitForSingleObject(mutex.get(), timeout);
        owned = rc == WAIT_OBJECT_0 || rc == WAIT_ABANDONED;
        return owned;
    };
    take(0);
    Str run = autoStart();
    auto old = discover(run);
    bool running = std::any_of(old.begin(), old.end(), [](auto& v) { return !v.processes.empty(); });
    if (!owned && !running)
        return false;
    if (old.empty()) {
        if (owned && !run.empty() && !setAutoStart(true))
            warn(L"无法更新开机自动启动路径。");
        return owned;
    }
    Str target = folder(exePath()) + L"settings.json", source;
    Str message = L"检测到以下旧版 LogiBatteryTray：\n";
    for (auto& v : old) {
        message += L"\n" + v.path;
        Str path = folder(v.path) + L"settings.json";
        if (source.empty() && !exists(target) && exists(path) && !equal(path, target))
            source = path;
    }
    Handle original;
    if (!source.empty()) {
        original = openFile(source, FILE_READ_ATTRIBUTES,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
        if (!original) {
            warn(L"无法安全读取旧设置：\n" + source);
            return false;
        }
        message += L"\n\n将验证并迁移设置：" + source + L"\n备份：" + target + L".bak";
    }
    message += L"\n\n是：关闭旧版、迁移设置，删除列出的旧程序和已迁移的旧设置。\n否：关闭旧版并迁移设置，保"
               L"留所有旧文件。\n取消：不更改旧版。";
    message += owned && !running ? L"继续启动 v2.2。" : L"退出本次启动。";
    int choice = MessageBoxW(nullptr, message.c_str(), L"升级到 LogiBatteryTray v2.2",
                             MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
    if (choice != IDYES && choice != IDNO)
        return owned && !running;
    for (auto& v : old)
        if (!stop(v)) {
            warn(L"无法安全关闭旧版，请手动退出：\n" + v.path);
            return false;
        }
    if (!owned && !take(3000))
        return false;
    bool clean = choice == IDYES;
    // Also check configurations that stay in place or appeared during shutdown.
    if (clean)
        for (auto& v : old) {
            Str path = folder(v.path) + L"settings.json";
            if (equal(path, source) || !existsOrUnknown(path))
                continue;
            if (!equal(path, target) && !existsOrUnknown(target)) {
                // Legacy process created a new settings.json during shutdown that wasn't planned for migration
                warn(L"旧版退出时生成了新的配置文件，为防止丢失已保留旧文件：\n" + path);
                return false;
            }
            auto file = openFile(path, GENERIC_READ);
            if (!file || !SettingsMigration::valid(file.get())) {
                warn(L"无法验证旧设置，已保留旧文件：\n" + path);
                return false;
            }
        }
    Handle settings;
    SettingsMigration migration;
    if (original) {
        settings = reopenChecked(source, original.get(), GENERIC_READ | (clean ? DELETE : 0));
        if (!settings || !migration.copy(settings.get(), target)) {
            warn(L"旧设置已变化、格式不兼容或无法复制和备份，已保留旧文件：\n" + source +
                 L"\n目标位置：\n" + target);
            return false;
        }
    }
    if (!run.empty() && !setAutoStart(true)) {
        warn(L"无法更新开机自动启动路径，已保留旧文件。");
        clean = false;
    }
    if (clean) {
        bool orphan = true;
        for (auto& v : old)
            if (!removeLegacy(v))
                orphan = false;
        if (orphan && settings) {
            WIN32_FIND_DATAW item{};
            Owner<HANDLE, FindClose> any(
                FindFirstFileW((folder(source) + L"LogiBatteryTray*.exe").c_str(), &item));
            if (!any && GetLastError() == ERROR_FILE_NOT_FOUND && !deleteByHandle(settings.get()))
                warn(L"无法删除旧设置，已保留：\n" + source);
        }
    }
    return true;
}
