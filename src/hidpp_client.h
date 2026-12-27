#pragma once
#include "native_hid.h"
enum class Charge { Discharging, Charging, Slow, Full, Error, NotCharging, Unknown };
struct Device {
    Str id, name;
    int percent = -1, mv = 0;
    Charge charge = Charge::Unknown;
    bool online = false, approx = false;
    BYTE type = 255, slot = 0;
    USHORT pid = 0, feature = 0;
    bool charging() const {
        return charge == Charge::Charging || charge == Charge::Slow || charge == Charge::Full;
    }
    Str description() const;
};
using Devices = std::vector<Device>;
struct Target : Device {
    Interface iface;
    BYTE index = 0;
    bool soc = false;
    unsigned long long revision = 0;
};
bool decodeBattery(Target&, const Report&);
constexpr UINT WM_HID_CHANGED = WM_APP + 1;
struct HidState {
    struct Discovery {
        static constexpr unsigned retryCount = 4;
        Interface iface;
        std::set<BYTE> nonBattery;
        ULONGLONG next = 0, cooldown = 0, pairingRevision = 0;
        unsigned retries = 0;
        bool receiver = false;
        void scanned(bool full, bool found, bool receiverReply, ULONGLONG now);
        bool takeRetry(ULONGLONG now);
    };
    std::map<Str, Discovery> channels;
    std::map<Str, Target> cache;
    bool mergePolled(const Target& d);
    std::optional<int> notification(const Str& key, const Report& r, ULONGLONG now);
};
class HidClient {
    std::mutex mutex;
    HidState state;
    Handle quit{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    Handle stopListening{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::vector<std::jthread> listeners;
    HWND sink;
    void listen(Interface iface);
    void stopListeners();

  public:
    explicit HidClient(HWND window = nullptr) : sink(window) {}
    ~HidClient() {
        cancel();
        stopListeners();
    }
    void cancel() {
        SetEvent(quit.get());
        SetEvent(stopListening.get());
    }
    void poll(bool full, Str* trace = nullptr); // called only by the single polling worker
    Devices snapshot();
};
