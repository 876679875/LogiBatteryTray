#include "hidpp_client.h"

Str Device::description() const {
    static constexpr const wchar_t* types[] = {L"键盘",   L"遥控器", L"数字键盘", L"鼠标", L"触控板",
                                               L"轨迹球", L"演示器", L"接收器",   L"耳机"};
    static constexpr const wchar_t* states[] = {L"使用中", L"充电中",   L"慢速充电",
                                                L"已充满", L"充电异常", L"未知"};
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
        charge = !(status & 128) ? Charge::Discharging
                 : mode == 1     ? Charge::Full
                 : mode == 2     ? Charge::Slow
                 : mode == 7     ? Charge::Error
                                 : Charge::Charging;
        break;
    }
    case 0x1000: {
        if (a > 0 && a <= 100)
            level = a;
        constexpr Charge states[] = {Charge::Discharging, Charge::Charging, Charge::Charging, Charge::Full,
                                     Charge::Slow,        Charge::Error,    Charge::Error};
        if (status < 7)
            charge = states[status];
        break;
    }
    default:
        return false;
    }
    if (level >= 0) {
        d.percent = level;
        d.approx = approx;
    }
    if (charge != Charge::Unknown)
        d.charge = charge;
    // Legacy status-only events may update a previously measured battery.
    return level >= 0 || (d.feature == 0x1000 && d.percent >= 0 && charge != Charge::Unknown);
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
    BYTE lookup(USHORT id) {
        auto reply = request(0, 0, {BYTE(id >> 8), BYTE(id)});
        return reply ? (*reply)[4] : 0;
    }
    bool battery(Target& d) {
        slot = d.slot;
        auto response = request(d.index, d.feature == 0x1004 ? 1 : 0, {}, 350);
        return response && decodeBattery(d, *response);
    }
    std::optional<Target> probe(BYTE address) {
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
        if (BYTE name = lookup(5)) {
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
        for (USHORT id : std::array<USHORT, 3>{0x1004, 0x1001, 0x1000}) {
            d.feature = id;
            d.soc = false;
            d.charge = Charge::Unknown;
            d.index = lookup(id);
            if (!d.index)
                continue;
            if (id == 0x1004)
                if (auto cap = request(d.index, 0))
                    d.soc = ((*cap)[5] & 2) != 0;
            if (battery(d))
                return d;
        }
        return {};
    }
};
struct Group {
    Interface iface;
    std::vector<Target> devices;
    bool receiver = false;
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
            return;
        }
        if (!channel.file)
            return;
        if (auto d = channel.probe(255)) {
            devices.push_back(*d);
            return;
        }
        for (BYTE slot = 1; slot <= 6; slot++)
            if (auto d = channel.probe(slot))
                devices.push_back(*d);
        if (devices.empty())
            if (auto d = channel.probe(0)) {
                devices.push_back(*d);
                return;
            }
        receiver = channel.receiverReply || !devices.empty();
    }
};
} // namespace
Devices HidClient::snapshot() {
    std::lock_guard lock(mutex);
    Devices out;
    for (auto& [id, d] : cache)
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
        for (auto& [id, d] : cache) {
            auto& g = groups[d.iface.key];
            g.iface = d.iface;
            g.devices.push_back(d);
        }
        full = groups.empty();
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
    bool any = false;
    {
        std::lock_guard lock(mutex);
        if (full) {
            std::erase_if(cache, [&](auto& pair) { return !groups.contains(pair.second.iface.key); });
            std::erase_if(receivers, [&](auto& key) { return !groups.contains(key); });
            for (auto& [id, d] : cache)
                d.online = false;
        }
        for (auto& [key, g] : groups) {
            if (g.receiver)
                receivers.insert(key);
            else if (full && !g.devices.empty())
                receivers.erase(key);
            for (auto& d : g.devices) {
                auto& old = cache[d.id];
                if (!full && old.revision != d.revision) {
                    any |= old.online;
                    continue;
                }
                old = d;
                any |= d.online;
            }
        }
    }
    if (!full && !any && (!sink || idleTime() < 120000)) {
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
        BYTE slot = r[1];
        bool changed = false;
        int wake = 0;
        {
            std::lock_guard lock(mutex);
            Target* d = nullptr;
            for (auto& [id, item] : cache)
                if (item.iface.key == iface.key && matches(slot, item.slot)) {
                    d = &item;
                    break;
                }
            if (r[0] == 0x10 && r[2] == 0x41 && slot >= 1 && slot <= 6 && receivers.contains(iface.key)) {
                bool up = !(r[4] & 0x40);
                if (d) {
                    changed = d->online || up;
                    d->online = false;
                    if (up) {
                        d->index = 0;
                        d->feature = 0;
                        d->soc = d->approx = false;
                        d->percent = -1;
                        d->mv = 0;
                        d->charge = Charge::Unknown;
                        d->name = L"Logitech 0x" + hex(d->pid, 4);
                        d->type = 255;
                    }
                    ++d->revision;
                }
                if (up)
                    wake = d ? 1 : 2;
            } else if (d && !(r[3] & 15) && r[2] != 0 && r[2] < 0x80) {
                if (!d->online)
                    wake = 1;
                else if (r[2] == d->index && r[3] == 0) {
                    auto previous = d->charge;
                    bool capacity = decodeBattery(*d, r);
                    changed = capacity || previous != d->charge;
                    if (!capacity && d->feature == 0x1004)
                        wake = 1;
                }
                if (changed)
                    ++d->revision;
            }
        }
        if (changed || wake)
            PostMessageW(sink, WM_HID_CHANGED, WPARAM(wake), 0);
    }
}
