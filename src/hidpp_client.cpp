#include "hidpp_client.h"

Str Device::description() const {
    static constexpr const wchar_t* types[] = {L"键盘",   L"遥控器", L"数字键盘", L"鼠标", L"触控板",
                                               L"轨迹球", L"演示器", L"接收器",   L"耳机"};
    static constexpr const wchar_t* states[] = {L"使用中", L"充电中",   L"慢速充电",
                                                L"已充满", L"充电异常", L"未充电", L"未知"};
    Str level = percent < 0 ? L"--" : (approx ? L"≈" : L"") + std::to_wstring(percent) + L"%";
    return Str(type < 9 ? types[type] : L"设备") + L"  " + name + L"  " + level + L"  " +
           (online ? states[int(charge)] : L"休眠 / 离线");
}
namespace {
int voltagePercent(int mv) {
    static constexpr int curve[][2] = {
        {4186, 100}, {4156, 98}, {4120, 95}, {4067, 90}, {4028, 85}, {3989, 80}, {3955, 75}, {3922, 70},
        {3890, 65},  {3859, 60}, {3835, 55}, {3811, 50}, {3794, 45}, {3778, 40}, {3764, 35}, {3751, 30},
        {3734, 25},  {3717, 20}, {3694, 15}, {3671, 10}, {3610, 5},  {3500, 0}};
    if (mv >= 4186)
        return 100;
    for (size_t i = 1; i < std::size(curve); i++) {
        auto [lo, p] = curve[i];
        auto [hi, q] = curve[i - 1];
        if (mv >= lo)
            return int(std::nearbyint(p + double(mv - lo) * (q - p) / (hi - lo)));
    }
    return 0;
}
bool direct(BYTE slot) {
    return slot == 0 || slot == 255;
}
bool matches(BYTE a, BYTE b) {
    return a == b || (direct(a) && direct(b));
}
bool valid(const Report& r, int n) {
    return (r[0] == 0x10 && n >= 7) || (r[0] == 0x11 && n >= 20);
}
} // namespace
bool decodeBattery(Target& d, const Report& r) {
    int level = -1;
    bool approx = false;
    int a = r[4], b = r[5], status = r[6];
    Charge charge = Charge::Unknown;
    switch (d.feature) {
    case 0x1004:
        if (a <= 100 && (a != 0 || d.soc))
            level = a;
        else if (b == 1 || b == 2 || b == 4 || b == 8) {
            approx = true;
            level = b & 8 ? 95 : b & 4 ? 50 : b & 2 ? 20 : 5;
        }
        if (status <= 4)
            charge = Charge(status);
        break;
    case 0x1001: {
        int mv = a * 256 + b;
        if (mv < 2500 || mv > 4500)
            return false;
        d.mv = mv;
        level = voltagePercent(mv);
        approx = true;
        int mode = status & 7;
        charge = !(status & 0x80) ? Charge::Discharging
                 : mode == 0      ? (status & 0x10 ? Charge::Slow : Charge::Charging)
                 : mode == 1      ? Charge::Full
                 : mode == 2      ? Charge::NotCharging
                 : mode == 7      ? Charge::Error
                                  : Charge::Unknown;
        break;
    }
    case 0x1000: {
        if (a > 0 && a <= 100)
            level = a;
        constexpr Charge states[] = {Charge::Discharging, Charge::Charging, Charge::Charging, Charge::Full,
                                     Charge::Slow,        Charge::Error,    Charge::Error, Charge::Error};
        if (status < 8)
            charge = states[status];
        if (charge == Charge::Full && level < 0)
            level = 100;
        break;
    }
    default:
        return false;
    }
    if (level >= 0) {
        d.percent = level;
        d.approx = approx;
    }
    if (charge != Charge::Unknown || d.feature == 0x1001)
        d.charge = charge;
    if (d.feature == 0x1000)
        return charge != Charge::Unknown && (d.percent >= 0 || charge != Charge::Discharging);
    return level >= 0;
}
namespace {
struct Channel {
    Interface iface;
    Handle file;
    HANDLE cancel;
    bool interactive;
    BYTE slot{};
    bool receiverReply = false;
    bool stopped() const {
        return WaitForSingleObject(cancel, 0) != WAIT_TIMEOUT || (interactive && idleTime() >= 120000);
    }
    std::optional<Report> request(BYTE feature, int function, Report args = {}, DWORD timeout = 200) {
        if (!file || stopped())
            return {};
        static std::atomic_uint sequence{};
        BYTE command = BYTE(function * 16 + 2 + sequence.fetch_add(1) % 14);
        Report query{BYTE(iface.output == 20 ? 0x11 : 0x10), slot, feature, command};
        std::copy_n(args.begin(), iface.output - 4, query.begin() + 4);
        if (!WriteReport(file.get(), query, iface.output, cancel, timeout))
            return {};
        auto deadline = GetTickCount64() + timeout;
        for (;;) {
            auto now = GetTickCount64();
            if (now >= deadline)
                return {};
            Report r{};
            int n = ReadReport(file.get(), r, iface.input, cancel, DWORD(deadline - now));
            if (n <= 0)
                return {};
            if (!valid(r, n) || !matches(slot, r[1]))
                continue;
            if ((r[2] == 0x8f || r[2] == 0xff) && r[3] == feature && r[4] == command) {
                if (!direct(slot))
                    receiverReply = true;
                return {};
            }
            if (r[2] == feature && r[3] == command)
                return r;
        }
    }
    std::optional<BYTE> lookup(USHORT id) {
        auto reply = request(0, 0, {BYTE(id >> 8), BYTE(id)});
        if (!reply)
            return {};
        return (*reply)[4];
    }
    bool battery(Target& d) {
        slot = d.slot;
        auto response = request(d.index, d.feature == 0x1004 ? 1 : 0, {}, 350);
        return response && decodeBattery(d, *response);
    }
    std::optional<Target> probe(BYTE address, std::set<BYTE>* nonBattery = nullptr) {
        slot = address;
        auto ping = request(0, 1, {0, 0, 0x5a}, 90);
        if (!ping || (*ping)[4] < 2 || (*ping)[6] != 0x5a)
            return {};
        if (!direct(slot))
            receiverReply = true;
        Target d;
        d.iface = iface;
        d.pid = iface.pid;
        d.slot = slot;
        d.online = true;
        d.id = iface.key + L":" + hex(slot);
        d.name = L"Logitech 0x" + hex(d.pid, 4);
        if (BYTE name = lookup(5).value_or(0)) {
            auto len = request(name, 0);
            if (len && (*len)[4] <= 128) {
                int total = (*len)[4];
                std::string bytes;
                for (int off = 0; off < total;) {
                    auto part = request(name, 1, {BYTE(off)});
                    if (!part)
                        break;
                    int n = std::min(total - off, (*part)[0] == 0x11 ? 16 : 3);
                    for (int i = 0; i < n; i++)
                        if ((*part)[4 + i])
                            bytes += char((*part)[4 + i]);
                    off += n;
                }
                auto decoded = wide(bytes);
                if (!decoded.empty())
                    d.name = decoded;
            }
            if (auto type = request(name, 2))
                d.type = (*type)[4];
        }
        bool unsupported = true;
        for (USHORT id : std::array<USHORT, 3>{0x1004, 0x1001, 0x1000}) {
            d.feature = id;
            d.soc = false;
            d.charge = Charge::Unknown;
            auto index = lookup(id);
            // Only three explicit zero indexes confirm absence. A timeout is inconclusive.
            unsupported = unsupported && index == 0;
            d.index = index.value_or(0);
            if (!d.index)
                continue;
            if (id == 0x1004)
                if (auto cap = request(d.index, 0))
                    d.soc = ((*cap)[5] & 2) != 0;
            if (battery(d))
                return d;
        }
        if (nonBattery && unsupported)
            nonBattery->insert(direct(slot) ? 0 : slot);
        return {};
    }
};
struct Group {
    Interface iface;
    std::vector<Target> devices, found;
    std::set<BYTE> nonBattery;
    ULONGLONG pairingRevision = 0;
    bool receiver = false, retry = false;
    void run(bool full, HANDLE cancel, bool interactive) {
        Channel channel{iface, iface.open(true), cancel, interactive};
        if (!full) {
            for (auto& d : devices) {
                if (d.online && d.index && channel.battery(d))
                    continue;
                // A sleeping slot may have been paired again. Resolve its features from scratch.
                d.online = false;
                if (!channel.stopped())
                    if (auto fresh = channel.probe(d.slot)) {
                        fresh->revision = d.revision;
                        d = std::move(*fresh);
                    }
            }
            if (!retry)
                return;
        }
        if (!channel.file)
            return;
        auto discover = [&](BYTE slot) {
            if (nonBattery.contains(direct(slot) ? 0 : slot) ||
                std::any_of(devices.begin(), devices.end(), [&](auto& d) { return matches(slot, d.slot); }))
                return false;
            if (auto d = channel.probe(slot, &nonBattery)) {
                found.push_back(std::move(*d));
                return true;
            }
            return false;
        };
        if (discover(255))
            return;
        for (BYTE slot = 1; slot <= 6; slot++)
            discover(slot);
        if (found.empty() && discover(0))
            return;
        receiver = channel.receiverReply || !found.empty();
    }
};
} // namespace
void HidState::Discovery::scanned(bool full, bool found, bool receiverReply, ULONGLONG now) {
    if (receiverReply || (full && found))
        receiver = receiverReply;
    if (!full && retries > retryCount)
        return; // A new notification arrived during the probe.
    if (found || (!receiver && nonBattery.contains(0)))
        retries = 0;
    else if (full) {
        retries = retryCount;
        next = now + 10000;
    }
}
bool HidState::Discovery::takeRetry(ULONGLONG now) {
    if (!retries || now < next)
        return false;
    next = now + (10000ULL << (retryCount + 1 - retries));
    --retries;
    return true;
}
bool HidState::mergePolled(const Target& d) {
    auto it = cache.find(d.id);
    if (it == cache.end())
        return false; // Unpaired while the poll was in flight.
    if (it->second.revision == d.revision)
        it->second = d;
    return it->second.online;
}
Devices HidClient::snapshot() {
    std::lock_guard lock(mutex);
    Devices out;
    for (auto& [id, d] : state.cache)
        out.push_back(d);
    std::stable_sort(out.begin(), out.end(), [](auto& a, auto& b) {
        return a.type == b.type ? a.name < b.name : a.type == 3 || (b.type != 3 && a.type < b.type);
    });
    return out;
}
void HidClient::poll(bool full, Str* trace) {
    if (!quit || !stopListening)
        return;
    std::map<Str, Group> groups;
    if (!full) {
        std::lock_guard lock(mutex);
        for (auto& [id, d] : state.cache) {
            auto& g = groups[d.iface.key];
            g.iface = d.iface;
            g.devices.push_back(d);
        }
        auto now = GetTickCount64();
        for (auto& [key, channel] : state.channels) {
            if (!channel.takeRetry(now))
                continue;
            auto& g = groups[key];
            g.iface = channel.iface;
            g.retry = true;
            g.nonBattery = channel.nonBattery;
            g.pairingRevision = channel.pairingRevision;
        }
        full = groups.empty() && state.channels.empty();
        if (groups.empty() && !full)
            return;
    }
    std::vector<Interface> all;
    if (full) {
        stopListeners();
        all = enumerateHid();
        for (auto& i : all) {
            auto& best = groups[i.key].iface;
            auto score = [](auto& v) { return v.output * 32 + v.input; };
            if (score(i) > score(best))
                best = i;
        }
        if (trace)
            *trace += L"Interfaces: " + std::to_wstring(all.size()) + L" | Channels: " +
                      std::to_wstring(groups.size()) + L"\n";
    }
    {
        std::vector<std::jthread> workers;
        for (auto& [key, g] : groups) {
            if (trace)
                *trace += L"PID 0x" + hex(g.iface.pid, 4) + L" usage 0x" + hex(g.iface.page, 4) + L"/" +
                          hex(g.iface.usage) + L"  " + key + L"\n";
            workers.emplace_back(
                [this, full, group = &g] { group->run(full, quit.get(), sink != nullptr); });
        }
    } // Join all channels before merging. No HID calls while holding mutex.
    if (WaitForSingleObject(quit.get(), 0) != WAIT_TIMEOUT)
        return;
    bool any = false, rescan = false;
    {
        std::lock_guard lock(mutex);
        if (full) {
            std::erase_if(state.cache, [&](auto& pair) { return !groups.contains(pair.second.iface.key); });
            std::erase_if(state.channels, [&](auto& pair) { return !groups.contains(pair.first); });
            for (auto& [id, d] : state.cache)
                d.online = false;
        }
        for (auto& [key, g] : groups) {
            for (const auto& d : g.devices)
                any |= state.mergePolled(d);
            auto& channel = state.channels[key];
            if (!full && (!g.retry || channel.pairingRevision != g.pairingRevision))
                continue;
            channel.iface = g.iface;
            channel.nonBattery = std::move(g.nonBattery);
            channel.scanned(full, !g.found.empty(), g.receiver, GetTickCount64());
            for (auto& d : g.found) {
                state.cache[d.id] = std::move(d);
                any = true;
            }
        }
        rescan = !full && !any && !state.cache.empty();
    }
    if (rescan && (!sink || idleTime() < 120000)) {
        poll(true, trace);
        return;
    }
    if (full && sink) {
        ResetEvent(stopListening.get());
        for (auto& i : all)
            listeners.emplace_back([this, i] { listen(i); });
    }
}
void HidClient::stopListeners() {
    SetEvent(stopListening.get());
    listeners.clear();
}
std::optional<int> HidState::notification(const Str& key, const Report& r, ULONGLONG now) {
    BYTE slot = r[1];
    if (slot > 6 && !direct(slot))
        return {};
    auto ch = channels.find(key);
    if (ch == channels.end())
        return {};
    auto& channel = ch->second;
    auto it = std::find_if(cache.begin(), cache.end(), [&](const auto& item) {
        return item.second.iface.key == key && matches(slot, item.second.slot);
    });
    bool receiverEvent = r[0] == 0x10 && !direct(slot);
    if (receiverEvent && r[2] == 0x40 && r[3] == 0x02 && channel.receiver) {
        ++channel.pairingRevision;
        channel.nonBattery.erase(slot);
        if (it == cache.end())
            return {};
        cache.erase(it);
        return 0;
    }
    bool link = receiverEvent && r[2] == 0x41;
    bool up = link && !(r[4] & 0x40);
    if (!link && ((r[3] & 15) || !r[2] || r[2] >= 0x80))
        return {};
    if (it == cache.end()) {
        if ((link && !up) || channel.nonBattery.contains(direct(slot) ? 0 : slot) ||
            now < channel.cooldown)
            return {};
        channel.cooldown = now + 30000;
        channel.next = now;
        channel.retries = Discovery::retryCount + 1; // Include an immediate wake probe.
        return 1;
    }
    auto& d = it->second;
    if (link) {
        if (!channel.receiver)
            return {};
        bool changed = d.online || up;
        d.online = false;
        if (up) {
            d.index = 0;
            d.feature = 0;
            d.soc = d.approx = false;
            d.percent = -1;
            d.mv = 0;
            d.charge = Charge::Unknown;
            d.name = L"Logitech 0x" + hex(d.pid, 4);
            d.type = 255;
        }
        ++d.revision;
        if (changed)
            return up ? 1 : 0;
    } else if (!d.online)
        return 1;
    else if (r[2] == d.index && r[3] == 0) {
        auto previous = d.charge;
        bool capacity = decodeBattery(d, r);
        bool changed = capacity || previous != d.charge;
        if (changed)
            ++d.revision;
        if (!capacity && d.feature == 0x1004)
            return 1;
        if (changed)
            return 0;
    }
    return {};
}
void HidClient::listen(Interface iface) {
    auto h = iface.open(false);
    if (!h)
        return;
    for (;;) {
        Report r{};
        int n = ReadReportBlocking(h.get(), r, iface.input, stopListening.get());
        if (n <= 0)
            return;
        if (!valid(r, n))
            continue;
        std::optional<int> wake;
        {
            std::lock_guard lock(mutex);
            wake = state.notification(iface.key, r, GetTickCount64());
        }
        if (wake)
            PostMessageW(sink, WM_HID_CHANGED, WPARAM(*wake), 0);
    }
}
