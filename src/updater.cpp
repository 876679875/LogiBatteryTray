#include "updater.h"
#include "json.h"
#include "settings.h"
#include "upgrade_manager.h"
#include <bcrypt.h>
#include <winhttp.h>
#include <winver.h>

std::optional<Version> productVersion(const Str& path) {
    DWORD unused = 0, n = GetFileVersionInfoSizeW(path.c_str(), &unused);
    if (!n)
        return {};
    std::vector<BYTE> data(n);
    if (!GetFileVersionInfoW(path.c_str(), 0, n, data.data()))
        return {};
    void* ptr = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(data.data(), L"\\", &ptr, &len) || len < sizeof(VS_FIXEDFILEINFO))
        return {};
    auto info = static_cast<VS_FIXEDFILEINFO*>(ptr);
    if (info->dwSignature != VS_FFI_SIGNATURE)
        return {};
    struct Translation {
        WORD lang, code;
    };
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", &ptr, &len))
        return {};
    auto translations = static_cast<Translation*>(ptr);
    for (size_t i = 0; i < len / sizeof(Translation); i++) {
        auto item = translations[i];
        Str query = L"\\StringFileInfo\\" + hex(item.lang, 4) + hex(item.code, 4) + L"\\ProductName";
        UINT chars = 0;
        if (VerQueryValueW(data.data(), query.c_str(), &ptr, &chars) &&
            chars == std::size(L"LogiBatteryTray") &&
            View(static_cast<wchar_t*>(ptr), chars - 1) == L"LogiBatteryTray")
            return Version{HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                           HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS)};
    }
    return {};
}

Version currentVersion() {
    static const auto current = productVersion(exePath()).value_or(Version{});
    return current;
}

Str formatVersion(Version v) {
    Str out = L"v" + std::to_wstring(v.major) + L"." + std::to_wstring(v.minor);
    if (v.build || v.rev)
        out += L"." + std::to_wstring(v.build);
    if (v.rev)
        out += L"." + std::to_wstring(v.rev);
    return out;
}

Str currentVersionTag() {
    static const Str tag = [] {
        auto v = currentVersion();
        return v == Version{} ? Str(L"v2.6.1") : formatVersion(v);
    }();
    return tag;
}

std::optional<Version> parseVersion(View text) {
    if (text.starts_with(L'v') || text.starts_with(L'V'))
        text.remove_prefix(1);
    WORD parts[4]{};
    for (size_t i = 0; i < std::size(parts); ++i) {
        size_t end = text.find(L'.');
        auto digits = text.substr(0, end);
        if (digits.empty())
            return {};
        unsigned value = 0;
        for (auto c : digits) {
            if (c < L'0' || c > L'9')
                return {};
            value = value * 10 + unsigned(c - L'0');
            if (value > MAXWORD)
                return {};
        }
        parts[i] = WORD(value);
        if (end == View::npos) {
            if (i == 0)
                return {};
            return Version{parts[0], parts[1], parts[2], parts[3]};
        }
        text.remove_prefix(end + 1);
    }
    return {};
}

namespace {
constexpr View repository = L"876679875/LogiBatteryTray";
const Str releases = L"https://github.com/" + Str(repository) + L"/releases/";
const Str downloadPrefix = releases + L"download/";
constexpr View officialManifestHost = L"github.com";
const Str officialManifestPath = L"/" + Str(repository) + L"/releases/latest/download/update.json";
constexpr View cdnManifestHost = L"cdn.jsdelivr.net";
const Str cdnManifestPath = L"/gh/" + Str(repository) + L"@main/update.json";
constexpr std::array<View, 4> downloadMirrorHosts = {
    L"edgeone.gh-proxy.org",
    L"cdn.gh-proxy.org",
    L"hk.gh-proxy.org",
    L"gh-proxy.com",
};
constexpr size_t manifestLimit = 256 * 1024, downloadLimit = 32 * 1024 * 1024;

bool validRelease(const UpdateRelease& rel) {
    // Release assets use unescaped ASCII path components. Reject alternate streams,
    // encoded separators, query strings and ambiguous dot segments as well.
    constexpr View safe = L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";
    const auto& file = rel.file;
    if (file.size() < 22 || file.size() > 250 || _wcsnicmp(file.c_str(), L"LogiBatteryTray_v", 17) ||
        _wcsicmp(file.c_str() + file.size() - 4, L".exe") || file.find(L"..") != Str::npos ||
        file.find_first_not_of(safe) != Str::npos)
        return false;
    if (rel.tag.empty() || rel.tag.size() > 48 || rel.tag.find_first_not_of(safe) != Str::npos ||
        rel.tag == L"." || rel.tag.find(L"..") != Str::npos)
        return false;
    if (rel.sha256.size() != 64 || rel.sha256.find_first_not_of(L"0123456789abcdefABCDEF") != Str::npos)
        return false;
    return !_wcsnicmp(rel.url.c_str(), downloadPrefix.c_str(), downloadPrefix.size()) &&
           View(rel.url).substr(downloadPrefix.size()) == rel.tag + L"/" + file;
}

std::optional<UpdateRelease> decodeManifest(std::string_view bytes) {
    if (bytes.empty() || bytes.size() > manifestLimit)
        return {};
    try {
        auto source = wide(bytes);
        json::Parser parser{source, true};
        auto root = parser.value();
        parser.space();
        json::require(parser.input.empty() && root.kind == json::Json::Object);
        auto field = [&](const wchar_t* key) {
            auto it = root.fields.find(key);
            json::require(it != root.fields.end() && it->second.kind == json::Json::String);
            return std::move(it->second.text);
        };
        auto version = parseVersion(field(L"version"));
        if (!version)
            return {};
        UpdateRelease rel{*version, field(L"tag"), field(L"file"), field(L"url"), field(L"sha256"), {}};
        if (root.fields.contains(L"notes"))
            rel.notes = field(L"notes");
        if (!validRelease(rel))
            return {};
        CharLowerBuffW(rel.sha256.data(), DWORD(rel.sha256.size()));
        return rel;
    } catch (const json::Invalid&) {
        return {};
    }
}

class Sha256 {
    Owner<BCRYPT_HASH_HANDLE, BCryptDestroyHash> hash;

  public:
    Sha256() {
        BCRYPT_HASH_HANDLE h{};
        if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &h, nullptr, 0, nullptr, 0, 0) >= 0)
            hash = decltype(hash)(h);
    }
    bool append(const void* data, size_t size) {
        auto p = static_cast<const BYTE*>(data);
        while (size) {
            ULONG n = ULONG(std::min<size_t>(size, MAXDWORD));
            if (!hash || !p || BCryptHashData(hash.get(), const_cast<BYTE*>(p), n, 0) < 0)
                return false;
            size -= n;
            p += n;
        }
        return true;
    }
    Str finish() {
        BYTE digest[32]{};
        if (!hash || BCryptFinishHash(hash.get(), digest, sizeof digest, 0) < 0)
            return {};
        constexpr auto digits = L"0123456789abcdef";
        Str result;
        for (auto b : digest) {
            result += digits[b >> 4];
            result += digits[b & 15];
        }
        return result;
    }
};

bool cancelled(HANDLE event, HANDLE secondary = nullptr) {
    if (event && WaitForSingleObject(event, 0) != WAIT_TIMEOUT)
        return true;
    return secondary && WaitForSingleObject(secondary, 0) != WAIT_TIMEOUT;
}
using Internet = Owner<HINTERNET, WinHttpCloseHandle>;

// Only one operation is outstanding. WinHTTP owns the buffer until HANDLE_CLOSING,
// including when the worker abandons a read because the process is shutting down.
struct RequestState {
    Handle done{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::atomic<DWORD> status{}, bytes{};
    BYTE buffer[64 * 1024]{};

    static void CALLBACK callback(HINTERNET, DWORD_PTR context, DWORD code, void*, DWORD count) {
        auto state = reinterpret_cast<RequestState*>(context);
        if (code == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
            delete state;
        } else if (state && code != WINHTTP_CALLBACK_STATUS_HANDLE_CREATED) {
            state->bytes = count;
            state->status = code;
            SetEvent(state->done.get());
        }
    }
    bool wait(HANDLE cancel, HANDLE secondaryCancel, DWORD expected, DWORD timeoutMs) const {
        HANDLE events[3]{done.get()};
        DWORD count = 1;
        if (cancel)
            events[count++] = cancel;
        if (secondaryCancel)
            events[count++] = secondaryCancel;
        DWORD rc = WaitForMultipleObjects(count, events, FALSE, timeoutMs);
        return rc == WAIT_OBJECT_0 && status == expected;
    }
};

// Create a fresh lightweight WinHTTP session per transfer so system proxy toggles take effect immediately.
template <class Sink>
Str fetchEndpoint(View host, View path, size_t limit, HANDLE cancel, HANDLE secondaryCancel,
                  DWORD connectMs, DWORD recvMs, DWORD totalMs, bool rejectHtml, Sink sink) {
    constexpr auto networkError = L"无法连接更新服务器，请检查网络或代理设置。";
    const auto deadline = GetTickCount64() + totalMs;
    if (cancelled(cancel, secondaryCancel))
        return L"更新已取消。";
    Str userAgent = L"LogiBatteryTray/" + currentVersionTag().substr(1);
    auto open = [&](DWORD proxy) {
        return Internet(WinHttpOpen(userAgent.c_str(), proxy, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
    };
    Internet session = open(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY);
    if (!session)
        session = open(WINHTTP_ACCESS_TYPE_DEFAULT_PROXY);
    if (!session || !WinHttpSetTimeouts(session.get(), int(connectMs), int(connectMs),
                                        int(recvMs), int(recvMs)))
        return networkError;
    Str hostStr(host), pathStr(path);
    Internet connection(WinHttpConnect(session.get(), hostStr.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection)
        return networkError;
    Internet request(WinHttpOpenRequest(connection.get(), L"GET", pathStr.c_str(), nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    auto h = request.get();
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    auto state = std::make_unique<RequestState>();
    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(state.get());
    constexpr DWORD flags = WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE | WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE |
                            WINHTTP_CALLBACK_FLAG_READ_COMPLETE | WINHTTP_CALLBACK_FLAG_REQUEST_ERROR |
                            WINHTTP_CALLBACK_FLAG_HANDLES;
    if (!h || !state->done ||
        !WinHttpSetOption(h, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy) ||
        !WinHttpSetOption(h, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context) ||
        WinHttpSetStatusCallback(h, RequestState::callback, flags, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
        return networkError;
    auto pending = state.release();
    auto wait = [&](DWORD expected) {
        auto now = GetTickCount64();
        return now < deadline && pending->wait(cancel, secondaryCancel, expected, DWORD(deadline - now)) &&
               GetTickCount64() < deadline;
    };
    if (!WinHttpSendRequest(h, L"Cache-Control: no-cache\r\n", DWORD(-1), nullptr, 0, 0, context) ||
        !wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE) ||
        !WinHttpReceiveResponse(h, nullptr) || !wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE))
        return cancelled(cancel, secondaryCancel) ? L"更新已取消。" : networkError;
    DWORD code = 0, size = sizeof code;
    if (!WinHttpQueryHeaders(h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                             &code, &size, nullptr) || code != 200)
        return L"无法获取更新文件（HTTP " + std::to_wstring(code) + L"）。";
    if (rejectHtml) {
        wchar_t ct[128]{};
        DWORD ctSize = sizeof ct;
        if (WinHttpQueryHeaders(h, WINHTTP_QUERY_CONTENT_TYPE, nullptr, ct, &ctSize, nullptr)) {
            Str ctStr(ct, ctSize / sizeof(wchar_t));
            CharLowerBuffW(ctStr.data(), DWORD(ctStr.size()));
            if (ctStr.find(L"text/html") != Str::npos)
                return L"镜像返回了错误网页而非更新程序。";
        }
    }
    for (;;) {
        if (cancelled(cancel, secondaryCancel) || GetTickCount64() >= deadline ||
            !WinHttpReadData(h, pending->buffer, sizeof pending->buffer, nullptr) ||
            !wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE))
            return cancelled(cancel, secondaryCancel) ? L"更新已取消。" : L"下载中断，请稍后重试。";
        DWORD n = pending->bytes;
        if (!n)
            return {};
        if (n > limit)
            return L"更新文件过大，已停止下载。";
        limit -= n;
        if (!sink(pending->buffer, n))
            return L"无法写入或校验更新文件，请检查磁盘空间。";
    }
}
} // namespace

std::optional<UpdateRelease> parseUpdateManifest(std::string_view bytes, Version current) {
    auto rel = decodeManifest(bytes);
    return rel && rel->version > current ? std::move(rel) : std::nullopt;
}

std::vector<std::pair<Str, Str>> buildDownloadEndpoints(const UpdateRelease& rel) {
    std::vector<std::pair<Str, Str>> endpoints;
    if (!validRelease(rel))
        return endpoints;
    endpoints.emplace_back(Str(officialManifestHost), rel.url.substr(View(L"https://github.com").size()));
    for (auto mirror : downloadMirrorHosts)
        endpoints.emplace_back(Str(mirror), L"/" + rel.url);
    return endpoints;
}

Str sha256Hex(const void* data, size_t size) {
    Sha256 hash;
    return hash.append(data, size) ? hash.finish() : Str{};
}

std::optional<UpdateCheckResult> update_detail::ManifestRace::decide(ULONGLONG now) {
    if (official && official->status == UpdateCheckResult::Available)
        return official;
    if (cdn && cdn->status == UpdateCheckResult::Available)
        return cdn;
    if (official && official->status == UpdateCheckResult::UpToDate)
        return official;
    if (cdn && cdn->status == UpdateCheckResult::UpToDate) {
        deadline = std::min(deadline, now + 3500);
        if (official || now >= deadline)
            return cdn;
    } else if (cdn && official)
        return official->error.empty() ? cdn : official;
    return {};
}

UpdateCheckResult checkForUpdate(HANDLE cancelEvent) {
    if (cancelled(cancelEvent))
        return {UpdateCheckResult::Error, {}, L"更新已取消。"};
    auto local = currentVersion();
    if (local == Version{})
        return {UpdateCheckResult::Error, {}, L"无法读取当前程序版本信息。"};

    // 并发竞速查询官方实时源（github.com）与官方托管 CDN（cdn.jsdelivr.net）：
    // 任一源发现新版立即返回；若 CDN 先返回“已是最新”，额外给官方源短暂确认窗口后直接返回，不傻等超时。
    std::mutex mutex;
    Handle wake(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    Handle raceCancel(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!wake || !raceCancel)
        return {UpdateCheckResult::Error, {}, L"无法初始化更新检查任务。"};

    update_detail::ManifestRace race{GetTickCount64() + 10000, {}, {}};
    auto runProbe = [&](View host, View path, std::optional<UpdateCheckResult>& slot) {
        std::string bytes;
        Str error = fetchEndpoint(host, path, manifestLimit, cancelEvent, raceCancel.get(),
                                  4000, 8000, 10000, false, [&](const BYTE* data, DWORD n) {
                                      bytes.append(reinterpret_cast<const char*>(data), n);
                                      return true;
                                  });
        UpdateCheckResult res;
        if (!error.empty()) {
            res = {UpdateCheckResult::Error, {}, std::move(error)};
        } else if (auto rel = decodeManifest(bytes)) {
            if (rel->version <= local)
                res = {UpdateCheckResult::UpToDate, {}, {}};
            else
                res = {UpdateCheckResult::Available, std::move(rel), {}};
        } else {
            res = {UpdateCheckResult::Error, {}, L"更新清单无效或格式不匹配。"};
        }
        {
            std::lock_guard lock(mutex);
            slot = std::move(res);
        }
        SetEvent(wake.get());
    };

    std::jthread tCdn([&] { runProbe(cdnManifestHost, cdnManifestPath, race.cdn); });
    std::jthread tOfficial([&] { runProbe(officialManifestHost, officialManifestPath, race.official); });

    UpdateCheckResult finalResult{UpdateCheckResult::Error, {}, L"无法连接更新服务器，请检查网络或代理设置。"};
    for (;;) {
        ULONGLONG now = GetTickCount64();
        {
            std::lock_guard lock(mutex);
            if (auto result = race.decide(now)) {
                finalResult = std::move(*result);
                break;
            }
        }
        if (cancelled(cancelEvent)) {
            finalResult = {UpdateCheckResult::Error, {}, L"更新已取消。"};
            break;
        }
        if (now >= race.deadline)
            break;
        DWORD waitMs = std::min<DWORD>(150, DWORD(race.deadline - now));
        HANDLE events[2]{wake.get(), cancelEvent};
        WaitForMultipleObjects(cancelEvent ? 2 : 1, events, FALSE, waitMs);
    }

    SetEvent(raceCancel.get());
    tCdn.join();
    tOfficial.join();
    return finalResult;
}

Handle update_detail::createPartial(const Str& target, Str& path) {
    static std::atomic_uint sequence{};
    path = target + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
           std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(sequence++) + L".part";
    return Handle(CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr));
}

void update_detail::cleanPartials(const Str& dir) {
    WIN32_FIND_DATAW entry{};
    Owner<HANDLE, FindClose> find(FindFirstFileW((dir + L"LogiBatteryTray_v*.exe*.part").c_str(), &entry));
    if (!find)
        return;
    do {
        // Only our old fixed name or a numeric download suffix is eligible.
        View name(entry.cFileName);
        constexpr View prefix = L"LogiBatteryTray_", extension = L".exe";
        if (!name.starts_with(L"LogiBatteryTray_v") || !name.ends_with(L".part"))
            continue;
        name.remove_suffix(View(L".part").size());
        auto end = name.find(extension);
        if (end == View::npos || !parseVersion(name.substr(prefix.size(), end - prefix.size())))
            continue;
        auto suffix = name.substr(end + extension.size());
        if (!suffix.empty() && (!suffix.starts_with(L'.') ||
                                suffix.find_first_not_of(L".0123456789") != View::npos ||
                                std::count(suffix.begin(), suffix.end(), L'.') != 3 ||
                                suffix.ends_with(L'.') || suffix.find(L"..") != View::npos))
            continue;
        auto file = upgrade::openFile(dir + entry.cFileName, DELETE | FILE_READ_ATTRIBUTES, 0);
        if (file)
            deleteByHandle(file.get());
    } while (FindNextFileW(find.get(), &entry));
}

namespace {
// Keep the original file identity across the transition from writing to a read-only pin.
struct PartialFile {
    Str path;
    Handle writer, identity;
    explicit PartialFile(const Str& target) : writer(update_detail::createPartial(target, path)) {}
    ~PartialFile() {
        if (writer)
            deleteByHandle(writer.get());
        else if (identity) {
            auto file = upgrade::reopenChecked(path, identity.get(), DELETE | FILE_READ_ATTRIBUTES);
            if (file)
                deleteByHandle(file.get());
        }
    }
    Handle seal() {
        if (!FlushFileBuffers(writer.get()))
            return {};
        identity = Handle(ReOpenFile(writer.get(), GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0));
        if (!identity)
            return {};
        writer = {};
        return upgrade::reopenChecked(path, identity.get(), GENERIC_READ, FILE_SHARE_READ);
    }
};

Str fileHash(HANDLE file, HANDLE cancel) {
    Sha256 hash;
    BYTE buffer[64 * 1024];
    DWORD n = 0;
    size_t remaining = downloadLimit;
    while (!cancelled(cancel) && ReadFile(file, buffer, sizeof buffer, &n, nullptr)) {
        if (!n)
            return hash.finish();
        if (n > remaining || !hash.append(buffer, n))
            break;
        remaining -= n;
    }
    return {};
}
} // namespace

DownloadResult downloadUpdate(const UpdateRelease& rel, HANDLE cancelEvent) {
    Str target = folder(exePath()) + rel.file;
    if (!validRelease(rel) || currentVersion() == Version{} || rel.version <= currentVersion() ||
        !_wcsicmp(target.c_str(), exePath().c_str()))
        return {{}, L"更新文件名、地址或版本无效。", {}};
    if (cancelled(cancelEvent))
        return {{}, L"更新已取消。", {}};

    update_detail::cleanPartials(folder(target));
    auto endpoints = buildDownloadEndpoints(rel);
    Str lastError = L"无法下载更新文件，请检查网络或代理设置。";

    for (const auto& [host, path] : endpoints) {
        if (cancelled(cancelEvent))
            return {{}, L"更新已取消。", {}};

        PartialFile part(target);
        if (!part.writer)
            return {{}, L"无法创建临时文件，请检查程序目录的写入权限或文件占用情况。", {}};

        Sha256 hash;
        Str error = fetchEndpoint(host, path, downloadLimit, cancelEvent, nullptr, 4000, 12000, 45000, true,
                                  [&](const BYTE* data, DWORD n) {
                                      DWORD written = 0;
                                      return hash.append(data, n) &&
                                             WriteFile(part.writer.get(), data, n, &written, nullptr) &&
                                             written == n;
                                  });
        if (!error.empty()) {
            lastError = std::move(error);
            if (cancelled(cancelEvent))
                return {{}, L"更新已取消。", {}};
            continue;
        }

        auto digest = hash.finish();
        if (_wcsicmp(digest.c_str(), rel.sha256.c_str())) {
            lastError = L"更新文件 SHA-256 校验失败。";
            continue;
        }

        auto locked = part.seal();
        // Recheck bytes under the read lock before interpreting any version resources.
        if (!locked || fileHash(locked.get(), cancelEvent) != digest || productVersion(part.path) != rel.version) {
            lastError = L"更新文件校验失败，请检查文件版本和产品名称。";
            continue;
        }
        Handle movable(ReOpenFile(locked.get(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, 0));
        locked = {};
        if (!movable || cancelled(cancelEvent) ||
            !MoveFileExW(part.path.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
            return {{}, L"无法保存更新文件，请检查程序目录权限或文件占用情况。", {}};
        part.identity = {};
        auto pin = upgrade::reopenChecked(target, movable.get(), GENERIC_READ, FILE_SHARE_READ);
        if (!pin)
            return {{}, L"更新文件已变化或无法读取，已停止安装。", {}};
        return {target, {}, std::move(pin)};
    }
    return {{}, lastError, {}};
}

bool launchUpdateAndExit(const Str& newExePath) {
    Str command = L"\"" + newExePath + L"\" --apply-update \"" + exePath() + L"\" " +
                  std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(newExePath.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        nullptr, &startup, &process))
        return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

void applyPendingUpdate(const Str& oldExePath, DWORD oldPid) {
    // Online updates always stay in the portable directory. Never accept a command
    // line pointing elsewhere or to an alternate stream.
    auto dir = folder(exePath());
    if (_wcsicmp(folder(oldExePath).c_str(), dir.c_str()) ||
        oldExePath.find(L':', dir.size()) != Str::npos)
        return;
    if (oldPid && oldPid != GetCurrentProcessId()) {
        Handle process(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, oldPid));
        if (process && !_wcsicmp(upgrade::image(process.get()).c_str(), oldExePath.c_str()) &&
            WaitForSingleObject(process.get(), 10000) != WAIT_OBJECT_0)
            return;
    }
    if (!autoStart().empty() && !setAutoStart(true))
        return;
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (attempt)
            Sleep(150);
        auto pin = upgrade::openFile(oldExePath, GENERIC_READ);
        if (!pin) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND)
                return;
            continue;
        }
        if (!upgrade::older(oldExePath) ||
            !upgrade::reopenChecked(oldExePath, pin.get(), FILE_READ_ATTRIBUTES))
            return;
        if (!upgrade::deletePinned(oldExePath, pin, 20 - attempt, 150))
            upgrade::deferDelete(oldExePath, std::move(pin));
        return;
    }
}
