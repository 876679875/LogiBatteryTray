#pragma once
#include "settings.h"
#include "hidpp_client.h"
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
    void delivered(const std::vector<Str>& ids) { reported.insert(ids.begin(), ids.end()); }
};
int runTray();
