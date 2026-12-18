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
const Str manifestUrl = releases + L"latest/download/update.json";
const Str downloadPrefix = releases + L"download/";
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

bool cancelled(HANDLE event) {
    return event && WaitForSingleObject(event, 0) != WAIT_TIMEOUT;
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
    bool wait(HANDLE cancel, DWORD expected) const {
        HANDLE events[] = {cancel, done.get()};
        DWORD rc = cancel ? WaitForMultipleObjects(2, events, FALSE, 60000)
                          : WaitForSingleObject(done.get(), 60000);
        return rc == (cancel ? WAIT_OBJECT_0 + 1 : WAIT_OBJECT_0) && status == expected;
    }
};

// Reuse WinHTTP's proxy and connection pools. Each operation keeps its own
// reference so a bounded UI shutdown cannot close a worker's active session.
struct GitHubSession {
    Internet session, connection;
    GitHubSession() {
        auto open = [](DWORD proxy) {
            return Internet(WinHttpOpen(L"LogiBatteryTray/2.1", proxy, WINHTTP_NO_PROXY_NAME,
                                        WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
        };
        session = open(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY);
        if (!session)
            session = open(WINHTTP_ACCESS_TYPE_DEFAULT_PROXY);
        if (session && WinHttpSetTimeouts(session.get(), 10000, 10000, 15000, 30000))
            connection = Internet(WinHttpConnect(session.get(), L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    }
};
std::shared_ptr<GitHubSession> githubSession() {
    static std::mutex mutex;
    static std::shared_ptr<GitHubSession> client;
    std::lock_guard guard(mutex);
    if (!client || !client->connection)
        client = std::make_shared<GitHubSession>();
    return client;
}

template <class Sink>
Str fetch(const Str& url, size_t limit, HANDLE cancel, Sink sink) {
    constexpr auto networkError = L"无法连接 GitHub，请检查网络或代理设置。";
    if (cancelled(cancel))
        return L"更新已取消。";
    auto client = githubSession();
    if (!client->connection)
        return networkError;
    // Both callers supply a validated github.com URL. Never take a host from the manifest.
    auto path = url.substr(View(L"https://github.com").size());
    Internet request(WinHttpOpenRequest(client->connection.get(), L"GET", path.c_str(), nullptr,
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
    if (!WinHttpSendRequest(h, nullptr, 0, nullptr, 0, 0, context) ||
        !pending->wait(cancel, WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE) ||
        !WinHttpReceiveResponse(h, nullptr) || !pending->wait(cancel, WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE))
        return networkError;
    DWORD code = 0, size = sizeof code;
    if (!WinHttpQueryHeaders(h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                             &code, &size, nullptr) || code != 200)
        return L"无法获取更新文件（HTTP " + std::to_wstring(code) + L"）。";
    for (;;) {
        if (cancelled(cancel) || !WinHttpReadData(h, pending->buffer, sizeof pending->buffer, nullptr) ||
            !pending->wait(cancel, WINHTTP_CALLBACK_STATUS_READ_COMPLETE))
            return L"下载中断，请稍后重试。";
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

Str sha256Hex(const void* data, size_t size) {
    Sha256 hash;
    return hash.append(data, size) ? hash.finish() : Str{};
}

UpdateCheckResult checkForUpdate(HANDLE cancelEvent) {
    std::string bytes;
    Str error = fetch(manifestUrl, manifestLimit, cancelEvent, [&](const BYTE* data, DWORD n) {
        bytes.append(reinterpret_cast<const char*>(data), n);
        return true;
    });
    if (!error.empty())
        return {UpdateCheckResult::Error, {}, error};
    auto rel = decodeManifest(bytes);
    if (!rel || currentVersion() == Version{})
        return {UpdateCheckResult::Error, {}, L"更新清单无效或无法读取版本信息。"};
    if (rel->version <= currentVersion())
        return {UpdateCheckResult::UpToDate, {}, {}};
    return {UpdateCheckResult::Available, std::move(rel), {}};
}

namespace {
// Keep the original file identity across the transition from writing to a read-only pin.
struct PartialFile {
    Str path;
    Handle writer, identity;
    explicit PartialFile(const Str& target)
        : path(target + L".part"),
          writer(CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                             FILE_ATTRIBUTE_NORMAL, nullptr)) {}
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
        identity = Handle(ReOpenFile(writer.get(), FILE_READ_ATTRIBUTES,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0));
        if (!identity)
            return {};
        writer = {};
        return upgrade::reopenChecked(path, identity.get(), GENERIC_READ);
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
    PartialFile part(target);
    if (!part.writer)
        return {{}, L"无法创建临时文件，请检查程序目录的写入权限或文件占用情况。", {}};

    Sha256 hash;
    Str error = fetch(rel.url, downloadLimit, cancelEvent, [&](const BYTE* data, DWORD n) {
        DWORD written = 0;
        return hash.append(data, n) && WriteFile(part.writer.get(), data, n, &written, nullptr) && written == n;
    });
    if (!error.empty())
        return {{}, error, {}};
    auto digest = hash.finish();
    if (_wcsicmp(digest.c_str(), rel.sha256.c_str()))
        return {{}, L"更新文件 SHA-256 校验失败。", {}};

    auto locked = part.seal();
    // Recheck bytes under the read lock before interpreting any version resources.
    if (!locked || fileHash(locked.get(), cancelEvent) != digest || productVersion(part.path) != rel.version)
        return {{}, L"更新文件校验失败，请检查文件版本和产品名称。", {}};
    Handle movable(ReOpenFile(locked.get(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, 0));
    locked = {};
    if (!movable || cancelled(cancelEvent) ||
        !MoveFileExW(part.path.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
        return {{}, L"无法保存更新文件，请检查程序目录权限或文件占用情况。", {}};
    part.identity = {};
    auto pin = upgrade::reopenChecked(target, movable.get(), GENERIC_READ);
    if (!pin)
        return {{}, L"更新文件已变化或无法读取，已停止安装。", {}};
    return {target, {}, std::move(pin)};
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
    if (!autoStart().empty())
        setAutoStart(true);
    Handle pin;
    for (int attempt = 0; attempt < 15; ++attempt) {
        if (attempt)
            Sleep(150);
        if (!pin) {
            auto lock = upgrade::openFile(oldExePath, GENERIC_READ);
            if (!lock) {
                if (GetLastError() == ERROR_FILE_NOT_FOUND)
                    return;
                continue;
            }
            if (!upgrade::older(oldExePath))
                return;
            pin = Handle(ReOpenFile(lock.get(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, 0));
            if (!pin)
                continue;
        }
        auto file = upgrade::reopenChecked(oldExePath, pin.get(), DELETE | FILE_READ_ATTRIBUTES);
        if (file && deleteByHandle(file.get()))
            return;
    }
}
