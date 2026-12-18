#pragma once
#include "common.h"
enum class Skin { Ring, FluentBattery, MouseGlyph, VerticalBattery, DigitsOnly };
enum class DeviceIcon { Auto, Mouse, Keyboard, Headset };
inline constexpr const wchar_t* skinKeys[] = {L"Ring", L"FluentBattery", L"MouseGlyph", L"VerticalBattery",
                                              L"DigitsOnly"};
inline constexpr const wchar_t* skinNames[] = {L"精致进度圆环", L"Win11 原生电池", L"设备图标 (自动)",
                                               L"竖向液面电池", L"极简数字与底条"};
inline constexpr const wchar_t* themes[] = {L"auto", L"dark_taskbar", L"light_taskbar"};
struct Preset {
    const wchar_t* name;
    bool adapt;
    const wchar_t *normal, *charging, *low, *offline;
};
inline constexpr Preset presets[] = {{L"Win11 柔绿", true, L"#FFFFFF", L"#6CCB5F", L"#FF6B6B", L"#F2C97D"},
                                     {L"macOS 柔和", true, L"#FFFFFF", L"#5CD678", L"#FF6961", L"#F0C674"},
                                     {L"罗技冰蓝", false, L"#76D7FF", L"#6CCB5F", L"#FF6B6B", L"#F2C97D"},
                                     {L"暖金琥珀", false, L"#FFD166", L"#6CCB5F", L"#FF6B6B", L"#CBD5E1"},
                                     {L"薄荷马卡龙", false, L"#A5F3FC", L"#86EFAC", L"#FDA4AF", L"#FDE68A"},
                                     {L"浅色深墨", false, L"#1F2328", L"#2DA44E", L"#DF3B3B", L"#57606A"}};
struct DeviceStyle {
    std::optional<Skin> skin;
    std::optional<bool> showNumber;
    DeviceIcon icon = DeviceIcon::Auto;
    Str normalColorHex;
    bool isDefault() const {
        return !skin && !showNumber && icon == DeviceIcon::Auto && normalColorHex.empty();
    }
};
struct Settings {
    Str PrimaryDeviceId;
    bool ShowSeparateIcons = false;
    int PollIntervalSeconds = 60;
    Str IconTheme = L"auto";
    bool ShowTaskbarBar = true, ShowTrayIconWithBar = false, ShowBatteryNumber = true,
         ShowPercentSign = true;
    Str FontFamilyName = L"Segoe UI";
    bool FontBold = true;
    int BarFontSize = 14, BarGapFromTray = -2;
    bool LockBarPosition = true;
    Skin skin = Skin::MouseGlyph;
    bool AutoAdaptNormalColor = true, AutoAdaptOutlineColor = true;
    Str NormalColorHex = L"#FFFFFF", OutlineColorHex = L"#FFFFFF", ChargingColorHex = L"#6CCB5F",
        LowColorHex = L"#FF6B6B", OfflineColorHex = L"#F2C97D";
    int LowBatteryThreshold = 20;
    bool AutoCheckUpdates = true;
    bool EnableLowBatteryNotification = true;
    std::map<Str, Str, LessId> DeviceAliases;
    std::set<Str, LessId> HiddenDeviceIds;
    std::set<Str, LessId> BarHiddenDeviceIds;
    std::map<Str, DeviceStyle, LessId> DeviceStyles;
    const DeviceStyle* styleFor(const Str& id) const {
        auto it = DeviceStyles.find(id);
        return it == DeviceStyles.end() ? nullptr : &it->second;
    }
    void preset(int index);
    bool matchesPreset(int index) const {
        if (index < 0 || index >= int(std::size(presets)))
            return false;
        const auto& p = presets[index];
        return AutoAdaptNormalColor == p.adapt && AutoAdaptOutlineColor == p.adapt &&
               (p.adapt || (!_wcsicmp(NormalColorHex.c_str(), p.normal) &&
                            !_wcsicmp(OutlineColorHex.c_str(), p.normal))) &&
               !_wcsicmp(ChargingColorHex.c_str(), p.charging) &&
               !_wcsicmp(LowColorHex.c_str(), p.low) &&
               !_wcsicmp(OfflineColorHex.c_str(), p.offline);
    }
    bool light() const;
    static Settings load();
    bool save() const;
    static std::optional<Settings> parse(std::string_view, bool migration = false);
    std::string json() const;
};
struct SettingsMigration {
    Handle destination, backup;
    static bool valid(HANDLE source);
    bool copy(HANDLE source, const Str& target);
};
Settings loadSettings(const Str& local, const Str& fallback);
Str autoStart();
bool setAutoStart(bool enabled);
