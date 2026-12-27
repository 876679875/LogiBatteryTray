#include "upgrade_manager.h"
#include "settings.h"
#include "updater.h"
#include <tlhelp32.h>
#include <condition_variable>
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
Handle reopenChecked(const Str& path, HANDLE original, DWORD access, DWORD share) {
    auto file = openFile(path, access, share);
    if (!file || !original)
        return {};
    FILE_ID_INFO before{}, after{};
    if (GetFileInformationByHandleEx(original, FileIdInfo, &before, sizeof before) &&
        GetFileInformationByHandleEx(file.get(), FileIdInfo, &after, sizeof after)) {
        if (before.VolumeSerialNumber != after.VolumeSerialNumber ||
            memcmp(&before.FileId, &after.FileId, sizeof before.FileId))
            return {};
    } else {
        DWORD error = GetLastError();
        if (error != ERROR_INVALID_PARAMETER && error != ERROR_NOT_SUPPORTED)
            return {};
        BY_HANDLE_FILE_INFORMATION a{}, b{};
        if (!GetFileInformationByHandle(original, &a) || !GetFileInformationByHandle(file.get(), &b) ||
            a.dwVolumeSerialNumber != b.dwVolumeSerialNumber || a.nFileIndexHigh != b.nFileIndexHigh ||
            a.nFileIndexLow != b.nFileIndexLow)
            return {};
    }
    return file;
}

bool deletePinned(const Str& path, Handle& pinnedHandle, int attempts, DWORD delayMs) {
    constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_DELETE;
    for (int i = 0; pinnedHandle && i < attempts; ++i) {
        if (i)
            Sleep(delayMs);
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(pinnedHandle.get(), &info) || info.nNumberOfLinks != 1 ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
            existsOrUnknown(folder(path) + L"LogiBatteryTray.dll"))
            return false;
        Handle del(ReOpenFile(pinnedHandle.get(), DELETE, share, 0));
        if (!del)
            del = reopenChecked(path, pinnedHandle.get(), DELETE | FILE_READ_ATTRIBUTES);
        if (!del)
            continue;
        if (!deleteByHandle(del.get())) {
            if (!(info.dwFileAttributes & FILE_ATTRIBUTE_READONLY))
                continue;
            // The read pin has no write access. Change attributes on the same file object.
            Handle attr(ReOpenFile(pinnedHandle.get(), FILE_WRITE_ATTRIBUTES, share, 0));
            if (!attr)
                attr = reopenChecked(path, pinnedHandle.get(), FILE_WRITE_ATTRIBUTES | FILE_READ_ATTRIBUTES);
            FILE_BASIC_INFO basic{};
            basic.FileAttributes = info.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY;
            if (!basic.FileAttributes)
                basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
            if (!attr || !SetFileInformationByHandle(attr.get(), FileBasicInfo, &basic, sizeof basic))
                continue;
            if (!deleteByHandle(del.get())) {
                basic.FileAttributes = info.dwFileAttributes;
                SetFileInformationByHandle(attr.get(), FileBasicInfo, &basic, sizeof basic);
                continue;
            }
        }
        del = {};
        pinnedHandle = {};
        return true;
    }
    return false;
}

namespace {
struct CleanupState {
    using Clock = std::chrono::steady_clock;
    struct Item {
        Str path;
        Handle pin;
        Clock::time_point deadline;
    };
    std::mutex mutex;
    std::condition_variable_any wake;
    std::vector<Item> items, batch;

    bool contains(const Str& path) {
        std::lock_guard lock(mutex);
        // Only the worker accesses the pins in the active batch.
        for (const auto& item : batch)
            if (equal(item.path, path))
                return true;
        return std::any_of(items.begin(), items.end(), [&](const Item& item) {
            return equal(item.path, path) && reopenChecked(path, item.pin.get(), FILE_READ_ATTRIBUTES);
        });
    }
    void run(std::stop_token stop) {
        std::unique_lock lock(mutex);
        while (wake.wait(lock, stop, [&] { return !items.empty(); })) {
            wake.wait_for(lock, stop, std::chrono::seconds(1), [] { return false; });
            if (stop.stop_requested())
                break;
            batch.swap(items);
            lock.unlock();
            for (auto& item : batch) {
                if (stop.stop_requested())
                    break;
                if (Clock::now() < item.deadline)
                    deletePinned(item.path, item.pin, 1, 0);
            }
            lock.lock();
            for (auto& item : batch)
                if (item.pin && Clock::now() < item.deadline)
                    items.push_back(std::move(item));
            batch.clear();
        }
    }
};
std::shared_ptr<CleanupState> cleanup;
std::jthread worker;
} // namespace

void deferDelete(Str path, Handle pin) {
    if (!cleanup) {
        cleanup = std::make_shared<CleanupState>();
        worker = std::jthread([state = cleanup](std::stop_token stop) { state->run(stop); });
    }
    std::lock_guard lock(cleanup->mutex);
    cleanup->items.push_back({std::move(path), std::move(pin),
                              CleanupState::Clock::now() + std::chrono::seconds(30)});
    cleanup->wake.notify_one();
}

// Startup and shutdown are serialized on the main thread. Stop before releasing the instance mutex.
void stopCleanup() {
    if (!worker.joinable())
        return;
    worker.request_stop();
    CancelSynchronousIo(worker.native_handle());
    if (WaitForSingleObject(worker.native_handle(), 2000) == WAIT_OBJECT_0)
        worker.join();
    else
        worker.detach();
    cleanup.reset();
}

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
            // Check that the version lookup still refers to our write-excluding pin.
            auto lock = openFile(path, GENERIC_READ);
            if (!lock || !older(path))
                return;
            auto file = reopenChecked(path, lock.get(), GENERIC_READ);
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
    // An online update can already have queued this same executable before discovery.
    if (upgrade::cleanup && upgrade::cleanup->contains(old.path))
        return false;
    if (upgrade::deletePinned(old.path, old.file, 20, 150))
        return true;
    upgrade::deferDelete(old.path, std::move(old.file));
    return false;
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
    for (auto& v : old) {
        Str path = folder(v.path) + L"settings.json";
        if (source.empty() && !exists(target) && exists(path) && !equal(path, target))
            source = path;
    }
    Handle original;
    if (!source.empty()) {
        constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        auto readable = openFile(source, GENERIC_READ, share);
        // Keep only an identity pin while the old process saves its settings on exit.
        if (readable)
            original = reopenChecked(source, readable.get(), FILE_READ_ATTRIBUTES, share);
        if (!original) {
            warn(L"无法安全读取旧设置：\n" + source);
            return false;
        }
        if (existsOrUnknown(target + L".bak")) {
            warn(L"目标备份已存在或无法访问，已保留旧版：\n" + target + L".bak");
            return false;
        }
    }
    for (auto& v : old)
        if (!stop(v)) {
            warn(L"无法安全关闭旧版，请手动退出：\n" + v.path);
            return false;
        }
    if (!owned && !take(3000))
        return false;
    // Also check configurations that stay in place or appeared during shutdown.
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
        settings = reopenChecked(source, original.get(), GENERIC_READ);
        if (!settings || !migration.copy(settings.get(), target)) {
            warn(L"旧设置已变化、格式不兼容或无法复制和备份，已保留旧文件：\n" + source +
                 L"\n目标位置：\n" + target);
            return false;
        }
    }
    if (!run.empty() && !setAutoStart(true)) {
        warn(L"无法更新开机自动启动路径，已保留旧文件。");
        return true;
    }
    const Str sourceDir = folder(source);
    bool canRemoveSettings = bool(settings);
    for (auto& v : old) {
        if (!removeLegacy(v) && equal(folder(v.path), sourceDir))
            canRemoveSettings = false;
    }
    if (canRemoveSettings) {
        WIN32_FIND_DATAW item{};
        Owner<HANDLE, FindClose> any(
            FindFirstFileW((sourceDir + L"LogiBatteryTray*.exe").c_str(), &item));
        if (!any && GetLastError() == ERROR_FILE_NOT_FOUND) {
            auto del = reopenChecked(source, settings.get(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ);
            if (!del || !deleteByHandle(del.get()))
                warn(L"无法删除旧设置，已保留：\n" + source);
        }
    }
    return true;
}
