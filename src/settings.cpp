#include "settings.h"
#include "json.h"
#include <cerrno>
namespace {
using namespace json;
bool read(const Json& j, Str& v) {
    if (j.kind != Json::String)
        return false;
    v = j.text;
    return true;
}
bool read(const Json& j, bool& v) {
    if (j.kind != Json::Boolean)
        return false;
    v = j.text == L"true";
    return true;
}
bool read(const Json& j, int& v) {
    if (j.kind != Json::Number)
        return false;
    wchar_t* end = nullptr;
    errno = 0;
    long value = wcstol(j.text.c_str(), &end, 10);
    require(errno != ERANGE && !*end && value >= INT_MIN && value <= INT_MAX);
    v = int(value);
    return true;
}
Str quote(View s) {
    Str r = L"\"";
    for (auto c : s) {
        if (c == L'\\' || c == L'"')
            r += L'\\';
        if (c < 32)
            r += L"\\u" + hex(c, 4);
        else
            r += c;
    }
    return r + L"\"";
}
Str format(const Str& s) {
    return quote(s);
}
Str format(int i) {
    return std::to_wstring(i);
}
Str format(bool b) {
    return b ? L"true" : L"false";
}
Str format(const std::set<Str, LessId>& ids) {
    Str entries;
    for (const auto& id : ids) {
        if (!entries.empty())
            entries += L", ";
        entries += quote(id);
    }
    return L"[" + entries + L"]";
}
template <class T, class F> void visitSettings(T& s, F field) {
#define FIELD(x) field(L## #x, s.x)
    FIELD(PrimaryDeviceId);
    FIELD(ShowSeparateIcons);
    FIELD(PollIntervalSeconds);
    FIELD(IconTheme);
    FIELD(ShowTaskbarBar);
    FIELD(ShowTrayIconWithBar);
    FIELD(ShowBatteryNumber);
    FIELD(ShowPercentSign);
    FIELD(FontFamilyName);
    FIELD(FontBold);
    FIELD(BarFontSize);
    FIELD(BarGapFromTray);
    FIELD(LockBarPosition);
    FIELD(AutoAdaptNormalColor);
    FIELD(NormalColorHex);
    FIELD(AutoAdaptOutlineColor);
    FIELD(OutlineColorHex);
    FIELD(ChargingColorHex);
    FIELD(LowColorHex);
    FIELD(OfflineColorHex);
    FIELD(LowBatteryThreshold);
    FIELD(EnableLowBatteryNotification);
    FIELD(AutoCheckUpdates);
#undef FIELD
}
void normalize(Str& c, const Str& fallback, bool strict) {
    if (c.size() == 4 && c.front() == L'#')
        c = Str(L"#") + c[1] + c[1] + c[2] + c[2] + c[3] + c[3];
    if (c.size() != 7 || c.front() != L'#' ||
        c.find_first_not_of(L"0123456789abcdefABCDEF", 1) != Str::npos) {
        require(!strict);
        c = fallback;
    } else
        c = L"#" + hex(wcstoul(c.c_str() + 1, nullptr, 16), 6);
}
constexpr const wchar_t* iconKeys[] = {L"Auto", L"Mouse", L"Keyboard", L"Headset"};
template <class T, size_t N>
std::optional<T> namedValue(const Json& j, const wchar_t* const (&keys)[N]) {
    if (j.kind == Json::String)
        for (size_t i = 0; i < N; ++i)
            if (!_wcsicmp(j.text.c_str(), keys[i]))
                return T(i);
    return {};
}
DeviceStyle readStyle(const Json& entry, bool strict) {
    DeviceStyle style;
    for (const auto& [key, value] : entry.fields) {
        if (key == L"Skin") {
            style.skin = namedValue<Skin>(value, skinKeys);
            require(!strict || style.skin.has_value());
        } else if (key == L"ShowBatteryNumber") {
            bool show;
            if (read(value, show))
                style.showNumber = show;
            else
                require(!strict);
        } else if (key == L"DeviceIcon") {
            auto icon = namedValue<DeviceIcon>(value, iconKeys);
            require(!strict || icon.has_value());
            style.icon = icon.value_or(DeviceIcon::Auto);
        } else if (key == L"NormalColorHex") {
            if (read(value, style.normalColorHex)) {
                require(!strict || style.normalColorHex.size() == 7);
                normalize(style.normalColorHex, {}, strict);
            } else
                require(!strict);
        } else
            require(!strict);
    }
    return style;
}
Str styleJson(const DeviceStyle& style) {
    Str fields;
    auto add = [&](View key, const Str& value) {
        if (!fields.empty())
            fields += L", ";
        fields += quote(key) + L": " + value;
    };
    if (style.skin)
        add(L"Skin", quote(skinKeys[int(*style.skin)]));
    if (style.showNumber)
        add(L"ShowBatteryNumber", format(*style.showNumber));
    if (style.icon != DeviceIcon::Auto)
        add(L"DeviceIcon", quote(iconKeys[int(style.icon)]));
    if (!style.normalColorHex.empty())
        add(L"NormalColorHex", quote(style.normalColorHex));
    return L"{" + fields + L"}";
}
Str fallbackDir() {
    Str p(32768, 0);
    auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", p.data(), DWORD(p.size()));
    if (!n || n >= p.size())
        return {};
    p.resize(n);
    return p + L"\\LogiBatteryTray";
}
Str tempName(const Str& file) {
    return file + L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64()) +
           L".tmp";
}
bool writeFile(const Str& file, const std::string& bytes) {
    auto tmp = tempName(file);
    bool ok = false;
    {
        Handle h(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                             nullptr));
        if (!h)
            return false;
        DWORD n = 0;
        ok = WriteFile(h.get(), bytes.data(), DWORD(bytes.size()), &n, nullptr) && n == bytes.size();
    }
    if (ok && MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(tmp.c_str());
    return false;
}
constexpr auto runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr auto runName = L"LogiBatteryTray";
} // namespace
std::optional<Settings> Settings::parse(std::string_view bytes, bool migration) {
    if (bytes.starts_with("\xef\xbb\xbf"))
        bytes.remove_prefix(3);
    Str source = wide(bytes);
    try {
        Parser parser{source};
        auto root = parser.value();
        parser.space();
        require(parser.input.empty() && root.kind == Json::Object);
        Settings s;
        auto& obj = root.fields;
        size_t recognized = 0;
        visitSettings(s, [&](auto key, auto& v) {
            auto it = obj.find(key);
            if (it == obj.end())
                return;
            ++recognized;
            if (!read(it->second, v) && migration)
                require(View(key) == L"PrimaryDeviceId" && it->second.kind == Json::Null);
        });
        if (migration) {
            // A generic key such as Skin or FontBold alone doesn't identify this application.
            require(obj.contains(L"ShowTaskbarBar") || obj.contains(L"ShowTrayIconWithBar") ||
                    obj.contains(L"BarGapFromTray") || obj.contains(L"PrimaryDeviceId") ||
                    obj.contains(L"ShowSeparateIcons") || obj.contains(L"EnableLowBatteryNotification"));
            require(recognized >= 2 || obj.contains(L"Skin"));
            require(s.IconTheme == themes[0] || s.IconTheme == themes[1] || s.IconTheme == themes[2]);
            require(!obj.contains(L"DeviceAliases") || obj.at(L"DeviceAliases").kind == Json::Object);
        }
        bool validSkin = !obj.contains(L"Skin");
        auto& sk = obj[L"Skin"];
        if (auto skin = namedValue<Skin>(sk, skinKeys)) {
            s.skin = *skin;
            validSkin = true;
        }
        if (sk.kind == Json::Number) {
            constexpr Skin legacy[] = {Skin::FluentBattery, Skin::MouseGlyph, Skin::VerticalBattery,
                                       Skin::Ring, Skin::DigitsOnly};
            int i = 0;
            read(sk, i);
            if (i >= 0 && i < 5) {
                s.skin = legacy[i];
                validSkin = true;
            }
        }
        require(!migration || validSkin);
        if (auto it = obj.find(L"DeviceStyles"); it != obj.end()) {
            require(!migration || it->second.kind == Json::Object);
            for (const auto& [id, entry] : it->second.fields) {
                if (id.empty() || entry.kind != Json::Object) {
                    require(!migration);
                    continue;
                }
                auto style = readStyle(entry, migration);
                if (!style.isDefault())
                    s.DeviceStyles[id] = std::move(style);
            }
        }
        for (auto& [k, v] : obj[L"DeviceAliases"].fields) {
            require(!migration || (!k.empty() && v.kind == Json::String));
            if (v.kind == Json::String && !v.text.empty())
                s.DeviceAliases[k] = v.text;
        }
        auto readIds = [&](const Str& key, std::set<Str, LessId>& ids) {
            auto it = obj.find(key);
            if (it == obj.end())
                return;
            require(!migration || it->second.kind == Json::Array);
            for (const auto& v : it->second.list) {
                require(!migration || (v.kind == Json::String && !v.text.empty()));
                if (v.kind == Json::String)
                    ids.insert(v.text);
            }
        };
        readIds(L"HiddenDeviceIds", s.HiddenDeviceIds);
        readIds(L"BarHiddenDeviceIds", s.BarHiddenDeviceIds);
        s.PollIntervalSeconds = s.PollIntervalSeconds < 15 ? 60 : std::min(3600, s.PollIntervalSeconds);
        s.BarFontSize = std::clamp(s.BarFontSize, 10, 20);
        s.BarGapFromTray = std::clamp(s.BarGapFromTray, -400, 8000);
        s.LowBatteryThreshold = std::clamp(s.LowBatteryThreshold, 5, 50);
        if (s.FontFamilyName.find_first_not_of(L" \t\r\n") == Str::npos)
            s.FontFamilyName = L"Segoe UI";
        Settings d;
        normalize(s.NormalColorHex, d.NormalColorHex, migration);
        normalize(s.OutlineColorHex, d.OutlineColorHex, migration);
        normalize(s.ChargingColorHex, d.ChargingColorHex, migration);
        normalize(s.LowColorHex, d.LowColorHex, migration);
        normalize(s.OfflineColorHex, d.OfflineColorHex, migration);
        return s;
    } catch (Invalid&) {
        return {};
    }
}
std::string Settings::json() const {
    Str out = L"{\n";
    visitSettings(*this, [&](auto key, const auto& v) {
        out += L"  " + quote(key) + L": " +
               (View(key) == L"PrimaryDeviceId" && PrimaryDeviceId.empty() ? L"null" : format(v)) + L",\n";
    });
    out += L"  \"Skin\": " + quote(skinKeys[int(skin)]) + L",\n  \"DeviceAliases\": {";
    bool first = true;
    for (auto& [k, v] : DeviceAliases) {
        if (!first)
            out += L", ";
        first = false;
        out += quote(k) + L": " + quote(v);
    }
    out += L"},\n  \"HiddenDeviceIds\": " + format(HiddenDeviceIds);
    out += L",\n  \"BarHiddenDeviceIds\": " + format(BarHiddenDeviceIds);
    out += L",\n  \"DeviceStyles\": {";
    first = true;
    for (const auto& [id, style] : DeviceStyles) {
        if (style.isDefault())
            continue;
        if (!first)
            out += L", ";
        first = false;
        out += quote(id) + L": " + styleJson(style);
    }
    return utf8(out + L"}\n}\n");
}
namespace {
std::string readSettings(HANDLE file) {
    LARGE_INTEGER size{}, start{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > 16 * 1024 * 1024 ||
        !SetFilePointerEx(file, start, nullptr, FILE_BEGIN))
        return {};
    std::string data(size.LowPart, 0);
    DWORD n = 0;
    if (!ReadFile(file, data.data(), size.LowPart, &n, nullptr) || n != size.LowPart)
        return {};
    return data;
}
Handle verifiedCopy(const Str& path, const std::string& data) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                             FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
        return {};
    DWORD n = 0;
    if (WriteFile(file.get(), data.data(), DWORD(data.size()), &n, nullptr) && n == data.size() &&
        FlushFileBuffers(file.get())) {
        auto saved = readSettings(file.get());
        if (saved == data && Settings::parse(saved))
            return file;
    }
    deleteByHandle(file.get());
    return {};
}
} // namespace
bool SettingsMigration::valid(HANDLE source) {
    return Settings::parse(readSettings(source), true).has_value();
}
bool SettingsMigration::copy(HANDLE source, const Str& target) {
    auto data = readSettings(source);
    FILETIME modified{};
    if (!Settings::parse(data, true) || !GetFileTime(source, nullptr, nullptr, &modified))
        return false;
    // Keep both verified files locked until the caller finishes source cleanup.
    auto dest = verifiedCopy(target, data);
    if (!dest)
        return false;
    if (!SetFileTime(dest.get(), nullptr, nullptr, &modified)) {
        deleteByHandle(dest.get());
        return false;
    }
    auto saved = verifiedCopy(target + L".bak", data);
    if (!saved) {
        deleteByHandle(dest.get());
        return false;
    }
    destination = std::move(dest);
    backup = std::move(saved);
    return true;
}
Settings loadSettings(const Str& local, const Str& fallback) {
    // Newest valid file wins. Prefer the portable file on equal timestamps.
    Settings result;
    FILETIME newest{};
    for (auto path : {&fallback, &local}) {
        if (path->empty())
            continue;
        Handle file(CreateFileW(path->c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr));
        FILETIME modified{};
        if (!file || !GetFileTime(file.get(), nullptr, nullptr, &modified) ||
            CompareFileTime(&modified, &newest) < 0)
            continue;
        if (auto s = Settings::parse(readSettings(file.get()))) {
            newest = modified;
            result = std::move(*s);
        }
    }
    return result;
}
Settings Settings::load() {
    auto dir = fallbackDir();
    return loadSettings(folder(exePath()) + L"settings.json", dir.empty() ? Str{} : dir + L"\\settings.json");
}
bool Settings::save() const {
    auto data = json();
    if (data.empty())
        return false;
    if (writeFile(folder(exePath()) + L"settings.json", data))
        return true;
    auto dir = fallbackDir();
    if (dir.empty())
        return false;
    CreateDirectoryW(dir.c_str(), nullptr);
    return writeFile(dir + L"\\settings.json", data);
}
void Settings::preset(int index) {
    auto p = presets[index];
    AutoAdaptNormalColor = AutoAdaptOutlineColor = p.adapt;
    NormalColorHex = OutlineColorHex = p.normal;
    ChargingColorHex = p.charging;
    LowColorHex = p.low;
    OfflineColorHex = p.offline;
}
bool Settings::light() const {
    if (IconTheme == themes[1])
        return false;
    if (IconTheme == themes[2])
        return true;
    DWORD v = 0, n = sizeof v;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &n);
    return v != 0;
}
Str autoStart() {
    wchar_t s[32768]{};
    DWORD n = sizeof s;
    if (RegGetValueW(HKEY_CURRENT_USER, runKey, runName, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, s,
                     &n) != ERROR_SUCCESS)
        return {};
    return s;
}
bool setAutoStart(bool enabled) {
    if (!enabled)
        return RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey, runName) == ERROR_SUCCESS;
    Str v = L"\"" + exePath() + L"\"";
    return RegSetKeyValueW(HKEY_CURRENT_USER, runKey, runName, REG_SZ, v.c_str(),
                           DWORD((v.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}
