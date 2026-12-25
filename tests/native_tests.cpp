#include "renderer.h"
#include "dialog_ui.h"
#include "appearance_dialog.h"
#include "device_manager_dialog.h"
#include "taskbar_bar.h"
#include "updater.h"
#include "tray_app.h"
#include "upgrade_manager.h"
#include <imm.h>
#pragma comment(lib, "imm32.lib")
#include <cassert>
#include <fstream>
#include <iostream>

void updaterTest() {
    constexpr Version local{2, 5}, newer{2, 6};
    assert(currentVersion() == local && productVersion(exePath()) == currentVersion());
    assert(formatVersion(local) == L"v2.5" && formatVersion(Version{2, 5, 1, 0}) == L"v2.5.1");
    assert(currentVersionTag() == L"v2.5");
    for (auto text : {L"2.6", L"v2.6.0", L"V2.6.0.0"})
        assert(parseVersion(text) == newer);
    assert((parseVersion(L"65535.0.17.65535") == Version{65535, 0, 17, 65535}));
    assert(parseVersion(L"2.5.0.1") > local && parseVersion(L"2.5.1") > parseVersion(L"2.5.0.65535"));
    for (auto text : {L"", L"v", L"1", L".1", L"1.", L"1..0", L"1.2.", L"1.2.3.4.", L"1.2.3.4.5",
                      L"vV1.2", L"1.2a", L"1.2-beta", L" 1.2", L"1.2 ", L"+1.2", L"1.-2", L"65536.1",
                      L"0.65536", L"0.1.65536", L"0.1.2.65536", L"1.9999999999999999999999"})
        assert(!parseVersion(text));
    assert(sha256Hex(nullptr, 0) == L"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    assert(sha256Hex("abc", 3) == L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::string large(1000000, 'a');
    assert(sha256Hex(large.data(), large.size()) ==
           L"cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    const std::string sha(64, 'A'), file = "LogiBatteryTray_v2.6.exe";
    const std::string valid = R"({"version":"2.6.0.0","tag":"v2.6","file":")" + file +
        R"(","url":"https://github.com/876679875/LogiBatteryTray/releases/download/v2.6/)" + file +
        R"(","sha256":")" + sha + R"(","notes":"修复\n\u66f4新"})";
    auto change = [&](const std::string& key, const std::string& value) {
        auto copy = valid;
        return copy.replace(copy.find(key), key.size(), value);
    };
    auto release = parseUpdateManifest(valid, local);
    assert(release && release->version == newer && release->tag == L"v2.6" &&
           release->notes == L"修复\n更新" && release->sha256 == Str(64, L'a'));
    auto endpoints = buildDownloadEndpoints(*release);
    assert(endpoints.size() == 5 && endpoints[0].first == L"github.com" &&
           endpoints[1].first == L"edgeone.gh-proxy.org" &&
           endpoints[1].second == L"/" + release->url);
    assert(parseUpdateManifest(change("github.com/876679875/LogiBatteryTray", "GitHub.COM/876679875/logibatterytray"), local));
    auto noNotes = parseUpdateManifest(valid.substr(0, valid.find(",\"notes\"")) + "}", local);
    assert(noNotes && noNotes->notes.empty());
    assert(!parseUpdateManifest(valid, newer) && !parseUpdateManifest(valid, Version{3, 0}));
    auto reject = [&](const std::string& bytes) { assert(!parseUpdateManifest(bytes, local)); };
    reject("{}");
    reject(valid + "x");
    reject(valid + std::string(256 * 1024, ' '));
    reject(change("2.6.0.0", "2.x"));
    reject(change("{", R"({"version":"2.6",)"));
    reject(change(R"("tag":"v2.6")", R"("tag":null)"));
    reject(change(R"("notes":)", R"("notes":5,"other":)"));
    for (auto key : {"version", "tag", "file", "url", "sha256"})
        reject(change(key, "missing"));
    for (auto bad : {"http://github.com", "https://github.com.evil", "https://github.com@evil",
                     "https://example.com", "https://github.com ", "https://github.com\\t"})
        reject(change("https://github.com", bad));
    reject(change("876679875", "other"));
    reject(change("download/v2.6/", "download/v2.7/"));
    reject(change(file, "LogiBatteryTray_v2.7.exe"));
    reject(change("LogiBatteryTray/releases", "OtherRepo/releases"));
    for (auto bad : {"../", ".%2e/", "%2E%2E/", "a b/", "\\n", "\\u0000", "\\u007f", "\\\\", "?"})
        reject(change("download/", std::string("download/") + bad));
    for (auto bad : {"../LogiBatteryTray_v2.exe", "LogiBatteryTray_v..exe", "LogiBatteryTray_v1/2.exe",
                     "LogiBatteryTray_v1\\\\2.exe", "LogiBatteryTray_vC:2.exe", "LogiBatteryTray_v1:2.exe",
                     "LogiBatteryTray_v.exe", "Other_v2.6.exe", "LogiBatteryTray_v2.exe.bat"}) {
        auto bytes = change(file, bad);
        bytes.replace(bytes.rfind(file), file.size(), bad);
        reject(bytes);
    }
    reject(change(sha, sha.substr(1)));
    reject(change(sha, sha + "0"));
    reject(change(sha, "g" + sha.substr(1)));
    Handle stop(CreateEventW(nullptr, TRUE, TRUE, nullptr));
    assert(stop && checkForUpdate(stop.get()).status == UpdateCheckResult::Error);
    assert(!downloadUpdate(*release, stop.get()).error.empty());
}

void hoverTest() {
    for (int id : {IDD_APPEARANCE, IDD_DEVICES}) {
        Window dialog(CreateDialogParamW(instance(), MAKEINTRESOURCEW(id), nullptr, nullptr, 0));
        assert(dialog);
        ui::DialogUi view;
        view.init(dialog.get(), Settings{});
        int count = 0;
        for (HWND child = GetWindow(dialog.get(), GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            wchar_t name[32]{};
            GetClassNameW(child, name, 32);
            bool ownerDraw = !_wcsicmp(name, L"Button") &&
                             (GetWindowLongW(child, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW;
            DWORD_PTR data = 0;
            assert(bool(GetWindowSubclass(child, ui::buttonProc, 1, &data)) == ownerDraw);
            if (!ownerDraw)
                continue;
            ++count;
            auto cursor = GetCursor();
            assert(SendMessageW(child, WM_SETCURSOR, WPARAM(child), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE)));
            assert(GetCursor() == LoadCursorW(nullptr, IDC_HAND));
            SetCursor(cursor);
            SendMessageW(child, WM_MOUSEMOVE, 0, 0);
            assert(ui::isHovered(child));
            DRAWITEMSTRUCT item{};
            item.hwndItem = child;
            item.CtlID = GetDlgCtrlID(child);
            bool accent = item.CtlID == IDOK;
            assert(ui::buttonColors(item).fill.GetValue() == (accent ? 0xff1475c9 : 0xffeef4fc));
            if (ui::isPill(item.CtlID))
                assert(ui::buttonColors(item, true).fill.GetValue() == 0xffdcebff);
            item.itemState = ODS_SELECTED;
            assert(ui::buttonColors(item).fill.GetValue() == (accent ? 0xff0055a1 : 0xffdfebfa));
            SendMessageW(child, WM_MOUSELEAVE, 0, 0);
            assert(!ui::isHovered(child));
            SendMessageW(child, WM_MOUSEMOVE, 0, 0);
            SendMessageW(child, WM_CAPTURECHANGED, 0, 0);
            assert(!ui::isHovered(child));
            SendMessageW(child, WM_MOUSEMOVE, 0, 0);
            EnableWindow(child, FALSE);
            SendMessageW(child, WM_MOUSEMOVE, 0, 0);
            assert(!ui::isHovered(child));
            item.itemState = ODS_DISABLED | ODS_SELECTED;
            assert(ui::buttonColors(item).fill.GetValue() == 0xfff3f4f6);
            EnableWindow(child, TRUE);
        }
        assert(count == (id == IDD_APPEARANCE ? 17 : 7));
        HWND ok = GetDlgItem(dialog.get(), IDOK);
        SendMessageW(ok, WM_MOUSEMOVE, 0, 0);
        dialog = {};
        assert(!ui::isHovered(ok));
    }
}

void settingsTest() {
    assert(Settings{}.skin == Skin::MouseGlyph);
    auto defaults = Settings::parse("{}");
    assert(defaults && defaults->skin == Skin::MouseGlyph && defaults->BarHiddenDeviceIds.empty());
    std::ifstream file("settings.sample.json", std::ios::binary);
    std::string sample(std::istreambuf_iterator<char>{file}, {});
    auto old = Settings::parse(sample);
    assert(old && old->skin == Skin::MouseGlyph &&
           old->PrimaryDeviceId == L"vid_046d&pid_c547&mi_02#a&2bf54a0f&0:01");
    auto migrated = Settings::parse(sample, true);
    assert(migrated && migrated->BarHiddenDeviceIds.empty() && old->BarHiddenDeviceIds.empty());
    assert(old->EnableLowBatteryNotification && old->HiddenDeviceIds.empty() && old->DeviceStyles.empty());
    old->DeviceAliases[L"mouse:FF"] = L"罗技 🚀 \t\n\"GPW2\" \\";
    old->HiddenDeviceIds.insert(L"keyboard:01");
    old->ShowBatteryNumber = false;
    old->BarGapFromTray = 7600;
    assert(defaults->AutoCheckUpdates && old->AutoCheckUpdates && migrated->AutoCheckUpdates);
    auto enabled = Settings::parse(old->json());
    assert(enabled && enabled->AutoCheckUpdates);
    old->AutoCheckUpdates = false;
    old->EnableLowBatteryNotification = false;
    auto data = old->json();
    auto restored = Settings::parse(data);
    assert(restored && restored->json() == data &&
           restored->DeviceAliases.at(L"MOUSE:ff") == old->DeviceAliases.at(L"mouse:FF"));
    auto strict = Settings::parse(data, true);
    assert(strict && !strict->AutoCheckUpdates && !restored->AutoCheckUpdates);
    assert(restored->HiddenDeviceIds.contains(L"Keyboard:01") && restored->BarGapFromTray == 7600 &&
           !restored->ShowBatteryNumber && !restored->EnableLowBatteryNotification);
    assert(!Settings::parse("{\"Skin\":") && !Settings::parse("{\"bad\":\"\\uD800\"}"));
    auto clamped = Settings::parse(
        R"({"BarGapFromTray":9000,"LowBatteryThreshold":0,"BarFontSize":35,"Skin":0,"FontFamilyName":"\uD83D\uDE80"})");
    assert(clamped && clamped->BarGapFromTray == 8000 && clamped->LowBatteryThreshold == 5 &&
           clamped->BarFontSize == 20 && clamped->skin == Skin::FluentBattery &&
           clamped->FontFamilyName == L"🚀");
    Settings p;
    assert(p.matchesPreset(0) && !p.matchesPreset(1));
    for (int i = 0; i < int(std::size(presets)); i++) {
        p.preset(i);
        for (int j = 0; j < int(std::size(presets)); j++)
            assert(p.matchesPreset(j) == (i == j));
    }
    p.ChargingColorHex = L"#123456";
    for (int j = 0; j < int(std::size(presets)); j++)
        assert(!p.matchesPreset(j));
}
void barHiddenIdsTest() {
    Settings s;
    s.BarHiddenDeviceIds = {L"Mouse:AA", L"耳机\"\\"};
    s.HiddenDeviceIds.insert(L"keyboard");
    auto data = s.json();
    assert(data.find(R"("BarHiddenDeviceIds": [)") != std::string::npos);
    for (bool strict : {false, true}) {
        auto parsed = Settings::parse(data, strict);
        assert(parsed && parsed->json() == data && parsed->BarHiddenDeviceIds == s.BarHiddenDeviceIds);
        assert(parsed->BarHiddenDeviceIds.contains(L"MOUSE:aa") && !parsed->HiddenDeviceIds.contains(L"mouse:aa"));
        assert(parsed->HiddenDeviceIds.contains(L"Keyboard") && !parsed->BarHiddenDeviceIds.contains(L"keyboard"));
        auto legacy = Settings::parse(R"({"ShowSeparateIcons":true,"Skin":"Ring"})", strict);
        assert(legacy && legacy->skin == Skin::Ring && legacy->BarHiddenDeviceIds.empty());
    }
    auto document = [](const char* ids) {
        return std::string(R"({"ShowSeparateIcons":true,"Skin":"Ring","BarHiddenDeviceIds":)") + ids + "}";
    };
    assert(Settings::parse(document("[]"), true));
    for (auto invalid : {"null", "42", "false", "{}", R"("mouse")", R"([""])", R"(["a",null])",
                         R"(["a",1])", R"([{}])", R"([[]])", R"(["a\u0000b"])"})
        assert(!Settings::parse(document(invalid), true));
}
void deviceStylesTest() {
    Settings s;
    assert(DeviceStyle{}.isDefault() && !s.styleFor(L"missing"));
    s.DeviceStyles[L"pruned"] = {};
    s.DeviceStyles[L"Mouse:AA"] = {Skin::MouseGlyph, false, DeviceIcon::Keyboard, L"#AB12CD"};
    s.DeviceStyles[L"耳机\"\\"] = {Skin::DigitsOnly, true, DeviceIcon::Headset, {}};
    s.DeviceStyles[L"number"].showNumber = false;
    s.DeviceStyles[L"icon"].icon = DeviceIcon::Mouse;
    auto data = s.json();
    assert(data.find("pruned") == std::string::npos && data.find(R"("Auto")") == std::string::npos);
    assert(data.find(R"("number": {"ShowBatteryNumber": false})") != std::string::npos);
    assert(data.find(R"("icon": {"DeviceIcon": "Mouse"})") != std::string::npos);
    assert(data.find(R"("Mouse:AA": {"Skin": "MouseGlyph")") != std::string::npos);
    for (bool strict : {false, true}) {
        auto parsed = Settings::parse(data, strict);
        assert(parsed && parsed->DeviceStyles.size() == 4 && parsed->json() == data);
        auto ds = parsed->styleFor(L"MOUSE:aa");
        assert(ds && ds->skin == Skin::MouseGlyph && ds->showNumber == false &&
               ds->icon == DeviceIcon::Keyboard && ds->normalColorHex == L"#AB12CD");
        assert(parsed->DeviceStyles.at(L"耳机\"\\").showNumber == true);
        assert(!parsed->DeviceStyles.at(L"ICON").showNumber);
    }
    auto document = [](const char* styles) {
        return std::string(R"({"ShowTaskbarBar":true,"Skin":"Ring","DeviceStyles":)") + styles + "}";
    };
    auto compact = Settings::parse(document(
        R"({"empty":{},"auto":{"DeviceIcon":"Auto"},"A":{"NormalColorHex":"#ab00Ef"}})"), true);
    assert(compact && compact->DeviceStyles.size() == 1 &&
           compact->DeviceStyles.at(L"a").normalColorHex == L"#AB00EF");
    auto partial = Settings::parse(document(
        R"({"bad":1,"":{"Skin":"Ring"},"ok":{"Skin":"bad","ShowBatteryNumber":false,"NormalColorHex":"red"}})"));
    assert(partial && partial->DeviceStyles.size() == 1 && partial->styleFor(L"ok") &&
           partial->styleFor(L"ok")->showNumber == false && !partial->styleFor(L"ok")->skin &&
           partial->styleFor(L"ok")->normalColorHex.empty());
    for (auto invalid : {"null", "42", "false", "[]", R"("oops")", R"({"":{}})", R"({"a":null})",
                         R"({"a":[]})", R"({"a\u0000b":{}})", R"({"a":{"Skin":"Ring\u0000x"}})",
                         R"({"a":{"Skin":0}})", R"({"a":{"Skin":"Unknown"}})", R"({"a":{"Skin":null}})",
                         R"({"a":{"DeviceIcon":1}})", R"({"a":{"DeviceIcon":"Speaker"}})",
                         R"({"a":{"ShowBatteryNumber":"false"}})", R"({"a":{"ShowBatteryNumber":0}})",
                         R"({"a":{"NormalColorHex":true}})", R"({"a":{"NormalColorHex":"#GG00ff"}})",
                         R"({"a":{"NormalColorHex":"112233"}})", R"({"a":{"NormalColorHex":"#11223344"}})",
                         R"({"a":{"unknown":true}})"})
        assert(!Settings::parse(document(invalid), true));
}
void grammarTest() {
    auto extra = Settings::parse(
        R"({"PollIntervalSeconds":90,"extra":[1.5,0,-0,-0.02e+3,1E-9,1e999999,12345678901234567890]})");
    assert(extra && extra->PollIntervalSeconds == 90);
    for (auto token : {"01", "-00", "+1", "-", ".1", "1.", "1.e2", "1e", "1e+", "1E--2", "1 2",
                       "NaN", "Infinity", "0x12", "1.0.1", "1e2e3", "- 1"})
        assert(!Settings::parse(std::string(R"({"extra":)") + token + "}"));
    for (auto token : {"1.5", "2e2", "2147483648", "-2147483649", "99999999999999999999"})
        assert(!Settings::parse(std::string(R"({"PollIntervalSeconds":)") + token + "}"));
    auto bounds = Settings::parse(R"({"BarGapFromTray":-2147483648,"PollIntervalSeconds":2147483647})");
    assert(bounds && bounds->BarGapFromTray == -400 && bounds->PollIntervalSeconds == 3600);
    for (auto json : {R"({"PrimaryDeviceId":"abc\u0000def"})", R"({"HiddenDeviceIds":["a\u0000"]})",
                      R"({"DeviceAliases":{"x\u0000y":"alias"}})", R"({"DeviceAliases":{"x":"a\u0000b"}})",
                      R"({"FontFamilyName":"Font\u0000suffix"})", R"({"Skin":"Ring\u0000x"})"})
        assert(!Settings::parse(json));
    auto literal = Settings::parse(R"({"PrimaryDeviceId":"a\\u0000b"})");
    assert(literal && literal->PrimaryDeviceId == L"a\\u0000b");
}
void deletePinnedTest() {
    Str dir = folder(exePath()) + L"cleanup-test-" + std::to_wstring(GetCurrentProcessId());
    assert(CreateDirectoryW(dir.c_str(), nullptr));
    Str path = dir + L"\\old.exe";
    auto create = [&] {
        Handle writer(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr));
        assert(writer);
    };
    auto gone = [&] {
        return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES &&
               GetLastError() == ERROR_FILE_NOT_FOUND;
    };
    create();
    assert(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY));
    auto reader = upgrade::openFile(path, GENERIC_READ);
    auto pin = upgrade::openFile(path, GENERIC_READ);
    assert(reader && pin && upgrade::deletePinned(path, pin, 1, 0) && !pin);
    reader = {};
    assert(gone());

    create();
    pin = upgrade::openFile(path, GENERIC_READ);
    assert(pin && !upgrade::openFile(path, GENERIC_WRITE));
    Str dll = dir + L"\\LogiBatteryTray.dll";
    assert(CopyFileW(path.c_str(), dll.c_str(), TRUE));
    assert(!upgrade::deletePinned(path, pin, 1, 0) && pin);
    assert(DeleteFileW(dll.c_str()));
    auto blocker = upgrade::openFile(path, GENERIC_READ, FILE_SHARE_READ);
    assert(blocker && !upgrade::deletePinned(path, pin, 2, 10) && pin);
    upgrade::deferDelete(path, std::move(pin));
    Sleep(1100);
    assert(!gone());
    blocker = {};
    for (int i = 0; i < 100 && !gone(); ++i)
        Sleep(50);
    assert(gone());
    create();
    blocker = upgrade::openFile(path, GENERIC_READ, FILE_SHARE_READ);
    pin = upgrade::openFile(path, GENERIC_READ);
    assert(blocker && pin);
    upgrade::deferDelete(path, std::move(pin));
    upgrade::stopCleanup();
    blocker = {};
    assert(DeleteFileW(path.c_str()));
    // Replacing a pathname must never redirect deletion to the new file.
    create();
    pin = upgrade::openFile(path, GENERIC_READ);
    Str renamed = dir + L"\\renamed.exe";
    assert(pin && MoveFileW(path.c_str(), renamed.c_str()));
    create();
    assert(upgrade::deletePinned(path, pin, 1, 0));
    assert(GetFileAttributesW(renamed.c_str()) == INVALID_FILE_ATTRIBUTES);
    assert(DeleteFileW(path.c_str()) && RemoveDirectoryW(dir.c_str()));
}

void migrationTest() {
    Str dir = folder(exePath()) + L"migration-test-" + std::to_wstring(GetCurrentProcessId());
    assert(CreateDirectoryW(dir.c_str(), nullptr));
    Str source = dir + L"\\old.json", target = dir + L"\\settings.json", backup = target + L".bak";
    auto create = [](const Str& path, const std::string& bytes) {
        Handle file(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr,
                                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        DWORD n = 0;
        assert(file && WriteFile(file.get(), bytes.data(), DWORD(bytes.size()), &n, nullptr) &&
               n == bytes.size());
        return file;
    };
    auto contents = [](const Str& path) {
        std::ifstream file(path.c_str(), std::ios::binary);
        assert(file);
        return std::string(std::istreambuf_iterator<char>{file}, {});
    };
    for (auto json : {"{}", "{", R"({"other":42})", R"({"Skin":"Ring","FontBold":true})",
                      R"({"ShowTaskbarBar":true,"Skin":9})", R"({"PrimaryDeviceId":123,"Skin":1})",
                      R"({"ShowTaskbarBar":true,"PollIntervalSeconds":"60"})",
                      R"({"ShowTaskbarBar":true,"Skin":0,"DeviceAliases":{"a":1}})"}) {
        auto file = create(source, json);
        assert(!SettingsMigration::valid(file.get()));
        SettingsMigration migration;
        assert(!migration.copy(file.get(), target));
        assert(GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES);
        assert(GetFileAttributesW(backup.c_str()) == INVALID_FILE_ATTRIBUTES);
        file = {};
        assert(contents(source) == json && DeleteFileW(source.c_str()));
    }
    const std::string legacy = "\xef\xbb\xbf"
        R"({"PrimaryDeviceId":null,"Skin":1,"PollIntervalSeconds":120,"extra":1.25e-4})";
    {
        create(source, legacy);
        auto original = upgrade::openFile(source, FILE_READ_ATTRIBUTES,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
        assert(original && MoveFileW(source.c_str(), target.c_str()));
        create(source, legacy); // Identical bytes, different file. Cleanup must reject the replacement.
        assert(!upgrade::reopenChecked(source, original.get(), GENERIC_READ | DELETE));
        assert(contents(source) == legacy && DeleteFileW(source.c_str()));
        assert(MoveFileW(target.c_str(), source.c_str()));
        auto file = upgrade::reopenChecked(source, original.get(), GENERIC_READ | DELETE, FILE_SHARE_READ);
        assert(file && !MoveFileW(source.c_str(), target.c_str()));
        assert(SettingsMigration::valid(file.get()));
        SettingsMigration migration;
        create(backup, "existing backup");
        assert(!migration.copy(file.get(), target) && contents(backup) == "existing backup");
        assert(GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES && DeleteFileW(backup.c_str()));
        create(target, "existing target");
        assert(!migration.copy(file.get(), target) && contents(target) == "existing target");
        assert(DeleteFileW(target.c_str()));
        assert(migration.copy(file.get(), target));
        assert(!DeleteFileW(target.c_str()) && !DeleteFileW(backup.c_str()));
        assert(deleteByHandle(file.get()));
    }
    assert(GetFileAttributesW(source.c_str()) == INVALID_FILE_ATTRIBUTES);
    assert(contents(target) == legacy && contents(backup) == legacy);
    assert(loadSettings(target, {}).skin == Skin::MouseGlyph);
    auto fallback = [&](const char* json) {
        auto file = create(source, json);
        FILETIME future{0, 0x02000000};
        assert(SetFileTime(file.get(), nullptr, nullptr, &future));
    };
    fallback(R"({"PollIntervalSeconds":180})");
    assert(loadSettings(target, source).PollIntervalSeconds == 180);
    assert(loadSettings(source, target).PollIntervalSeconds == 180);
    assert(DeleteFileW(source.c_str()));
    fallback("{");
    assert(loadSettings(target, source).PollIntervalSeconds == 120);
    assert(DeleteFileW(source.c_str()) && DeleteFileW(target.c_str()) && DeleteFileW(backup.c_str()));
    assert(RemoveDirectoryW(dir.c_str()));
}
void protocolTest() {
    assert(containerKey(L"\\\\?\\hid#VID_046D&PID_C547&MI_02&Col01#a&2bf54a0f&0&0000#{guid}") ==
           L"vid_046d&pid_c547&mi_02#a&2bf54a0f&0");
    Target d;
    d.feature = 0x1004;
    assert(decodeBattery(d, {0x11, 1, 5, 0, 92, 0, 0}) && d.percent == 92 && !d.approx);
    assert(decodeBattery(d, {0x11, 1, 5, 0, 0, 4, 2}) && d.percent == 50 && d.approx &&
           d.charge == Charge::Slow);
    d.soc = true;
    assert(decodeBattery(d, {0x11, 1, 5, 0, 0, 0, 0}) && d.percent == 0 && !d.approx);
    assert(decodeBattery(d, {0x11, 1, 5, 0, 0, 1, 1}) && d.percent == 0 && !d.approx && d.charging());
    d.soc = false;
    assert(decodeBattery(d, {0x11, 1, 5, 0, 0, 1, 0}) && d.percent == 5 && d.approx);
    assert(!decodeBattery(d, {0x11, 1, 5, 0, 255, 0, 1}) && d.percent == 5 && d.charging());
    assert(!decodeBattery(d, {0x11, 1, 5, 0, 255, 255, 0}));
    d = {};
    d.feature = 0x1004;
    assert(!decodeBattery(d, {0x11, 1, 5, 0, 0, 0, 3}) && d.percent == -1 && d.charge == Charge::Full);
    d.feature = 0x1001;
    assert(decodeBattery(d, {0x10, 1, 5, 0, 0x0e, 0xe3, 0x81}) && d.mv == 3811 && d.percent == 50 &&
           d.approx && d.charge == Charge::Full);
    assert(!decodeBattery(d, {}) && !decodeBattery(d, {0x11, 1, 5, 0, 255, 255, 0}) && d.percent == 50);
    d.feature = 0x1000;
    assert(decodeBattery(d, {0x11, 1, 5, 0, 42, 0, 0}) && d.percent == 42 && !d.approx);
    assert(decodeBattery(d, {0x11, 1, 5, 0, 0, 0, 1}) && d.percent == 42 && d.charging());
}
void transferTest() {
    // A private overlapped pipe exercises cancellation without opening a HID device.
    Str name = L"\\\\.\\pipe\\LogiBatteryTray-test-" + std::to_wstring(GetCurrentProcessId());
    Handle writer(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                   PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 64, 64, 0, nullptr));
    Handle reader(CreateFileW(name.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED,
                              nullptr));
    Handle cancel(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    assert(reader && writer && cancel);
    Report report{};
    assert(ReadReport(reader.get(), report, 7, cancel.get(), 5) == 0);
    DWORD n = 0;
    assert(WriteFile(writer.get(), "1234567", 7, &n, nullptr) && n == 7);
    assert(ReadReport(reader.get(), report, 7, cancel.get(), 500) == 7);
    assert(memcmp(report.data(), "1234567", 7) == 0);
    std::jthread signal([&] {
        Sleep(10);
        SetEvent(cancel.get());
    });
    assert(ReadReport(reader.get(), report, 7, cancel.get(), 1000) == -1);
}
void cycleTest() {
    LowAlerts alerts;
    Settings s;
    Device d = exampleDevice(2, 20);
    d.id = L"device";
    assert(alerts.due(d, s));
    alerts.delivered({d.id});
    d.percent = 24;
    assert(!alerts.due(d, s));
    d.percent = 18;
    assert(!alerts.due(d, s));
    d.percent = 25;
    assert(!alerts.due(d, s));
    d.percent = 18;
    assert(alerts.due(d, s));
    alerts.delivered({d.id});
    d.charge = Charge::Charging;
    assert(!alerts.due(d, s));
    d.charge = Charge::Discharging;
    assert(alerts.due(d, s));
    d.online = false;
    assert(!alerts.due(d, s));
    d.online = true;
    s.EnableLowBatteryNotification = false;
    assert(!alerts.due(d, s));
}
Devices examples(int state) {
    Devices devices(3, exampleDevice(state));
    devices[0].id = L"mouse";
    devices[0].type = 3;
    devices[1].id = L"keyboard";
    devices[1].type = 0;
    devices[2].id = L"headset";
    devices[2].type = 8;
    return devices;
}
struct DialogEvents {
    HWND appearance{}, devices{};
    int changes = 0;
    static LRESULT CALLBACK observe(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
        auto& events = *reinterpret_cast<DialogEvents*>(data);
        if (msg == WM_SETTINGS_CHANGED) {
            ++events.changes;
            HWND other = HWND(wp) == events.appearance ? events.devices : events.appearance;
            if (other)
                SendMessageW(other, WM_SYNC_SETTINGS, 0, 0);
        } else if (msg == WM_DIALOG_CLOSED) {
            assert(HWND(wp) == events.appearance || HWND(wp) == events.devices);
            (HWND(wp) == events.appearance ? events.appearance : events.devices) = nullptr;
        }
        return DefSubclassProc(w, msg, wp, lp);
    }
};
void modelessTest() {
    Settings s;
    DialogEvents events;
    Window owner(CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance(), nullptr));
    assert(owner && SetWindowSubclass(owner.get(), DialogEvents::observe, 1, DWORD_PTR(&events)));
    HWND a = events.appearance = openAppearanceDialog(owner.get(), s);
    HWND d = events.devices = openDeviceManagerDialog(owner.get(), s, examples(0));
    for (HWND w : {a, d}) {
        assert(w && IsWindowVisible(w) && IsWindowEnabled(w) && !GetWindow(w, GW_OWNER));
        assert(!(GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW));
        assert(HICON(SendMessageW(w, WM_GETICON, ICON_BIG, 0)) == appIcon());
        UpdateWindow(w);
    }
    assert(IsWindowEnabled(owner.get()));
    SetDlgItemTextW(d, IDC_ALIAS, L"Draft");
    SendDlgItemMessageW(d, IDC_DEV_SKIN, CB_SETCURSEL, 1, 0);
    SendMessageW(d, WM_COMMAND, MAKEWPARAM(IDC_DEV_SKIN, CBN_SELCHANGE), 0);
    SendDlgItemMessageW(d, IDC_DEV_BAR, BM_CLICK, 0, 0);
    s.skin = Skin::DigitsOnly;
    s.BarHiddenDeviceIds.insert(L"keyboard");
    SendMessageW(a, WM_SYNC_SETTINGS, 0, 0);
    assert(SendDlgItemMessageW(a, IDC_SKIN, CB_GETCURSEL, 0, 0) == int(s.skin));
    HWND preview = GetDlgItem(d, IDC_DEV_PREVIEW);
    ValidateRect(preview, nullptr);
    SendDlgItemMessageW(a, IDC_BOLD, BM_CLICK, 0, 0);
    assert(!s.FontBold && events.changes == 1 && GetUpdateRect(preview, nullptr, FALSE));
    assert(s.DeviceAliases.empty() && s.DeviceStyles.empty());
    ShowWindow(a, SW_MINIMIZE);
    assert(openAppearanceDialog(owner.get(), s, a) == a && !IsIconic(a));
    assert(openDeviceManagerDialog(owner.get(), s, examples(1), d) == d);
    wchar_t alias[32]{};
    GetDlgItemTextW(d, IDC_ALIAS, alias, 32);
    assert(View(alias) == L"Draft" && IsDlgButtonChecked(d, IDC_DEV_BAR) == BST_UNCHECKED);
    SendMessageW(d, WM_COMMAND, IDOK, 0);
    assert(!events.devices && !IsWindow(d) && events.changes == 2 && !s.FontBold);
    assert(s.DeviceAliases.at(L"mouse") == L"Draft" && s.DeviceStyles.at(L"mouse").skin == Skin::Ring);
    assert(s.BarHiddenDeviceIds.contains(L"mouse") && s.BarHiddenDeviceIds.contains(L"keyboard"));
    d = events.devices = openDeviceManagerDialog(owner.get(), s, {});
    assert(openDeviceManagerDialog(owner.get(), s, examples(0), d) == d);
    SetDlgItemTextW(d, IDC_ALIAS, L"Discard");
    MSG escape{GetDlgItem(d, IDC_ALIAS), WM_KEYDOWN, VK_ESCAPE};
    assert(IsDialogMessageW(d, &escape));
    assert(!events.devices && !IsWindow(d) && s.DeviceAliases.at(L"mouse") == L"Draft");
    SendMessageW(a, WM_CLOSE, 0, 0);
    assert(!events.appearance && !IsWindow(a));
    assert(RemoveWindowSubclass(owner.get(), DialogEvents::observe, 1));
    owner = {};
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}
std::array<DWORD, 24 * 24> iconPixels(const Device& d, const Settings& s) {
    auto icon = renderIcon(d, 24, s);
    ICONINFO info{};
    assert(icon && GetIconInfo(icon.get(), &info));
    BitmapHandle mask(info.hbmMask), bmp(info.hbmColor);
    MemoryDC dc(CreateCompatibleDC(nullptr));
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = bi.bmiHeader.biHeight = 24;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    std::array<DWORD, 24 * 24> pixels{};
    assert(GetDIBits(dc.get(), bmp.get(), 0, 24, pixels.data(), &bi, DIB_RGB_COLORS) == 24);
    return pixels;
}
void layoutTest() {
    Settings s;
    s.IconTheme = themes[1];
    s.skin = Skin::MouseGlyph;
    s.ShowBatteryNumber = false;
    auto devices = examples(0);
    auto& d = devices.front();
    for (auto type : {0, 2, 3, 8, 14, 15, 255}) {
        d.type = BYTE(type);
        UINT expected = type == 0 || type == 2 ? 24 : type == 3 || type == 255 ? 16 : 20;
        assert(renderBar({d}, 48, s)->GetWidth() == 16 + expected);
    }
    auto& style = s.DeviceStyles[L"MOUSE"];
    style.icon = DeviceIcon::Keyboard;
    assert(renderBar({d}, 48, s)->GetWidth() == 40);
    assert(iconPixels(d, s) == iconPixels(devices[1], s));
    style.icon = DeviceIcon::Headset;
    assert(renderBar({d}, 48, s)->GetWidth() == 36);
    assert(iconPixels(d, s) == iconPixels(devices[2], s));
    style.icon = DeviceIcon::Mouse;
    assert(iconPixels(d, s) != iconPixels(devices[1], s));
    for (int state = 0; state < 4; ++state) {
        auto mouse = examples(state).front();
        auto before = iconPixels(mouse, s);
        style.normalColorHex = L"#50A0FF";
        assert((iconPixels(mouse, s) != before) == (state == 0));
        style.normalColorHex.clear();
    }
    assert(renderBar(devices, 48, s)->GetWidth() == 16 + 16 + 24 + 20 + 2 * 12);
    style.skin = Skin::FluentBattery;
    auto battery = iconPixels(d, s);
    style.skin = Skin::DigitsOnly;
    assert(renderBar({d}, 48, s)->GetWidth() == 16 + 24); // Hidden digits fall back to FluentBattery.
    assert(iconPixels(d, s) == battery);
    style.showNumber = true;
    assert(iconPixels(d, s) != battery);
    style.normalColorHex = L"#FF0000";
    s.DeviceStyles[L"headset"] = {Skin::DigitsOnly, true, DeviceIcon::Auto, L"#00FF00"};
    d.percent = devices.back().percent = 100;
    s.BarFontSize = 18;
    auto digits = renderBar({d}, 48, s);
    auto mixed = renderBar(devices, 48, s);
    int span = int(digits->GetWidth()) - 16;
    assert(int(mixed->GetWidth()) == 16 + 2 * span + 24 + 2 * 12);
    // Each digits-only track spans its own label, with a keyboard and two gaps in between.
    auto pixel = [&](int x, int y) {
        Gdiplus::Color c;
        assert(mixed->GetPixel(x, y, &c) == Gdiplus::Ok);
        return c;
    };
    int left = 8, right = 8 + span + 48;
    bool tracks = false;
    for (int y = 24; y < 40; ++y) {
        auto a = pixel(left + 4, y), b = pixel(right + span - 5, y);
        if (a.GetAlpha() > 200 && a.GetR() > 240 && b.GetAlpha() > 200 && b.GetG() > 240) {
            assert(pixel(left + span + 6, y).GetAlpha() < 5 && pixel(right - 6, y).GetAlpha() < 5);
            tracks = true;
        }
    }
    assert(tracks);
}
void renderTest() {
    Settings s;
    s.FontFamilyName = L"Nonexistent Test Font";
    auto pass = [&] {
        for (int k = 0; k < 5; k++)
            for (int j = 0; j < 4; j++) {
                s.skin = Skin(k);
                auto d = exampleDevice(j);
                auto icon = renderIcon(d, 24, s);
                assert(icon);
                auto bmp = renderBar({d}, 48, s);
                assert(bmp->GetHeight() == 40 && bmp->GetWidth() >= 44);
                s.ShowBatteryNumber = false;
                auto group = renderBar({d, d}, 96, s, true);
                assert(group->GetHeight() == 80 && group->GetWidth() > 60);
                s.ShowBatteryNumber = true;
            }
        Settings mixed;
        mixed.skin = Skin::MouseGlyph;
        mixed.DeviceStyles[L"MOUSE"] = {Skin::DigitsOnly, true, DeviceIcon::Auto, L"#26CD8E"};
        mixed.DeviceStyles[L"keyboard"] = {Skin::Ring, false, DeviceIcon::Auto, {}};
        mixed.DeviceStyles[L"headset"].icon = DeviceIcon::Keyboard;
        s.skin = Skin::MouseGlyph;
        for (int j = 0; j < 4; ++j) {
            auto devices = examples(j);
            for (const auto* config : {&s, &mixed}) {
                auto bar = renderBar(devices, 48, *config);
                assert(bar->GetWidth() > 100 && bar->GetHeight() == 40);
                auto hover = renderBar(devices, 96, *config, true);
                assert(hover->GetWidth() > 200 && hover->GetHeight() == 80);
                for (const auto& device : devices)
                    assert(renderIcon(device, 16, *config) && renderIcon(device, 32, *config));
            }
        }
    };
    pass();
    DWORD gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS),
          user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (int i = 0; i < 10; i++)
        pass();
    assert(gdi == GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) &&
           user == GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS));
}
void taskbarSyncTest() {
    static const bool registered = [] {
        for (auto cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"START8", L"TestFullscreenApp"}) {
            WNDCLASSW wc{};
            wc.hInstance = instance();
            wc.lpfnWndProc = DefWindowProcW;
            wc.lpszClassName = cls;
            if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                return false;
        }
        return true;
    }();
    assert(registered);

    MONITORINFO mi{sizeof mi};
    assert(GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi));
    RECT m = mi.rcMonitor;
    int mw = m.right - m.left, mh = m.bottom - m.top;

    Window tray(CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"Shell_TrayWnd", L"",
                                WS_POPUP | WS_VISIBLE, m.left, m.bottom - 48, mw, 48,
                                nullptr, nullptr, instance(), nullptr));
    Window secondaryTray(CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"Shell_SecondaryTrayWnd", L"",
                                         WS_POPUP | WS_VISIBLE, m.right + 100, m.bottom - 48, 800, 48,
                                         nullptr, nullptr, instance(), nullptr));
    assert(tray && secondaryTray);

    Settings s;
    TaskbarBar bar(nullptr, s);
    assert(bar);
    Device dev;
    dev.id = L"mouse:01";
    dev.name = L"PRO X";
    dev.percent = 85;
    dev.online = true;
    bar.update({dev}, L"PRO X 85%");

    HWND barWnd = FindWindowW(L"LogiBatteryBar", nullptr);
    assert(barWnd && IsWindowVisible(barWnd));
    auto sync = [&] {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        SendMessageW(barWnd, WM_TIMER, 1, 0);
    };
    auto orderAbove = [](HWND upper, HWND lower) {
        for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
            if (w == upper)
                return true;
            if (w == lower)
                return false;
        }
        return false;
    };

    // 1. Normal desktop: bar is visible and sits above Shell_TrayWnd.
    sync();
    assert(IsWindowVisible(barWnd) && orderAbove(barWnd, tray.get()));

    // 2. Non-topmost fullscreen app covers primary monitor; Explorer demotes Shell_TrayWnd.
    Window app(CreateWindowExW(0, L"TestFullscreenApp", L"Game", WS_POPUP | WS_VISIBLE,
                               m.left, m.top, mw, mh, nullptr, nullptr, instance(), nullptr));
    assert(app);
    SetForegroundWindow(app.get());
    SetWindowPos(tray.get(), HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    sync();
    assert(!IsWindowVisible(barWnd));

    // 3. Clicking secondary monitor's taskbar (or opening Start11 on secondary monitor) while
    //    primary Shell_TrayWnd stays demoted below primary fullscreen app MUST keep bar hidden.
    SetForegroundWindow(secondaryTray.get());
    Window startMenu(CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"START8", L"",
                                     WS_POPUP | WS_VISIBLE, m.right + 120, m.bottom - 548, 360, 500,
                                     nullptr, nullptr, instance(), nullptr));
    assert(startMenu);
    sync();
    assert(!IsWindowVisible(barWnd));

    // 4. Pressing Win on primary monitor: Explorer raises Shell_TrayWnd above fullscreen app while
    //    Start11 sits above Shell_TrayWnd -> bar appears between START8 and Shell_TrayWnd.
    SetWindowPos(tray.get(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(startMenu.get(), HWND_TOPMOST, m.left + 12, m.bottom - 548, 360, 500, SWP_NOACTIVATE);
    sync();
    assert(IsWindowVisible(barWnd) && orderAbove(barWnd, tray.get()) && orderAbove(startMenu.get(), barWnd));

    // 5. Returning to fullscreen: Shell_TrayWnd drops below fullscreen app while START8 is still
    //    fading out -> bar hides immediately on the same tick as Shell_TrayWnd.
    SetWindowPos(tray.get(), HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    sync();
    assert(!IsWindowVisible(barWnd));
    ShowWindow(startMenu.get(), SW_HIDE);

    // 6. Click-through full-monitor HUD overlay (WS_EX_TRANSPARENT) above visible Shell_TrayWnd
    //    must NOT hide the battery bar.
    SetWindowPos(tray.get(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    Window hud(CreateWindowExW(WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED, L"TestFullscreenApp", L"",
                               WS_POPUP | WS_VISIBLE, m.left, m.top, mw, mh,
                               nullptr, nullptr, instance(), nullptr));
    assert(hud);
    sync();
    assert(IsWindowVisible(barWnd) && orderAbove(barWnd, tray.get()));
}
void uiTests() {
    // Exclude out-of-process input services and their lazily loaded UI from resource counts.
    ImmDisableIME(GetCurrentThreadId());
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    assert(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_WIN95_CLASSES};
    assert(InitCommonControlsEx(&controls));
    hoverTest();
    updaterTest();
    modelessTest();
    taskbarSyncTest();
    DWORD handles = 0, after = 0;
    auto gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    auto user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    assert(GetProcessHandleCount(GetCurrentProcess(), &handles));
    for (int i = 0; i < 10; ++i) {
        hoverTest();
        modelessTest();
        taskbarSyncTest();
        updaterTest();
    }
    assert(GetProcessHandleCount(GetCurrentProcess(), &after));
    std::cout << "Handles " << handles << " -> " << after
              << ", GDI " << gdi << " -> " << GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS)
              << ", USER " << user << " -> " << GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS) << std::endl;
    assert(after == handles);
    assert(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) == gdi);
    assert(GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS) == user);
    layoutTest();
    renderTest();
    Gdiplus::GdiplusShutdown(token);
}
int main() {
    settingsTest();
    barHiddenIdsTest();
    deviceStylesTest();
    grammarTest();
    migrationTest();
    protocolTest();
    transferTest();
    deletePinnedTest();
    DWORD before{}, after{};
    assert(GetProcessHandleCount(GetCurrentProcess(), &before));
    deletePinnedTest();
    assert(GetProcessHandleCount(GetCurrentProcess(), &after));
    std::cout << "Cleanup handles " << before << " -> " << after << std::endl;
    assert(before == after);
    cycleTest();
    // Keep real modeless windows and foreground changes off the user's desktop.
    auto name = L"LogiBatteryTray-test-" + std::to_wstring(GetCurrentProcessId());
    Owner<HDESK, CloseDesktop> desktop(CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr));
    assert(desktop);
    std::jthread uiThread([&] {
        assert(SetThreadDesktop(desktop.get()));
        uiTests();
    });
    uiThread.join();
    std::cout << "Passed settings, JSON, migration, cleanup, HID++, notification, updater, hover, "
                 "modeless and resource checks.\n";
}
