#pragma once
#include "settings.h"
#include "hidpp_client.h"
inline const Device* primaryDevice(const Devices& devices, const Settings& s) {
    const Device* best = nullptr;
    int score = -1;
    for (const auto& d : devices) {
        if (s.HiddenDeviceIds.contains(d.id))
            continue;
        if (!_wcsicmp(s.PrimaryDeviceId.c_str(), d.id.c_str()))
            return &d;
        int rank = 0;
        if (d.type == 3) {
            Str model = d.name;
            CharUpperBuffW(model.data(), DWORD(model.size()));
            rank = model.find(L"PRO X") != Str::npos || model.find(L"SUPERLIGHT") != Str::npos ? 2 : 1;
        }
        if (rank > score) {
            best = &d;
            score = rank;
        }
    }
    return best;
}
class LowAlerts {
    std::set<Str, LessId> reported;

  public:
    bool due(const Device& d, const Settings& s) {
        if (!d.online)
            return false;
        if (d.charging() || d.percent >= s.LowBatteryThreshold + 5)
            reported.erase(d.id);
        return s.EnableLowBatteryNotification && d.charge == Charge::Discharging && d.percent >= 0 &&
               d.percent <= s.LowBatteryThreshold && !reported.contains(d.id) &&
               !s.HiddenDeviceIds.contains(d.id);
    }
    std::pair<Str, std::vector<Str>> formatBatch(const Devices& devices, const Settings& s) {
        constexpr View suffix = L"\n请及时充电或更换电池。";
        constexpr size_t capacity = std::size(NOTIFYICONDATAW{}.szInfo) - 1;
        Str message;
        std::vector<Str> ids;
        for (const auto& d : devices) {
            if (!due(d, s))
                continue;
            const auto& name = s.DeviceAliases.contains(d.id) ? s.DeviceAliases.at(d.id) : d.name;
            Str line = name.substr(0, 48) + L"  " + std::to_wstring(d.percent) + L"%";
            if (!ids.empty()) {
                if (message.size() + 1 + line.size() + suffix.size() > capacity)
                    break;
                message += L"\n";
            }
            message += line;
            ids.push_back(d.id);
        }
        if (!ids.empty())
            message += suffix;
        return {std::move(message), std::move(ids)};
    }
    void delivered(const std::vector<Str>& ids) { reported.insert(ids.begin(), ids.end()); }
};
int runTray();
