#include "native_hid.h"
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}
Str containerKey(Str path) {
    CharLowerBuffW(path.data(), DWORD(path.size()));
    auto a = path.find(L'#');
    if (a == Str::npos)
        return path;
    auto b = path.find(L'#', a + 1);
    if (b == Str::npos)
        return path;
    Str part = path.substr(a + 1, b - a - 1), serial = path.substr(b + 1, path.find(L'#', b + 1) - b - 1);
    auto col = part.find(L"&col");
    if (col != Str::npos) {
        part.resize(col);
        auto last = serial.rfind(L'&');
        if (last != Str::npos && last)
            serial.resize(last);
    }
    return part + L"#" + serial;
}
Handle Interface::open(bool writable) const {
    return Handle(CreateFileW(path.c_str(), GENERIC_READ | (writable ? GENERIC_WRITE : 0),
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED, nullptr));
}
std::vector<Interface> enumerateHid() {
    std::vector<Interface> out;
    GUID guid{};
    HidD_GetHidGuid(&guid);
    Owner<HDEVINFO, SetupDiDestroyDeviceInfoList> set(
        SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE));
    if (!set)
        return out;
    for (DWORD i = 0;; i++) {
        SP_DEVICE_INTERFACE_DATA info{};
        info.cbSize = sizeof info;
        if (!SetupDiEnumDeviceInterfaces(set.get(), nullptr, &guid, i, &info))
            break;
        DWORD n = 0;
        SetupDiGetDeviceInterfaceDetailW(set.get(), &info, nullptr, 0, &n, nullptr);
        if (n < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
            continue;
        std::vector<BYTE> mem(n);
        auto detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(mem.data());
        detail->cbSize = sizeof *detail;
        if (!SetupDiGetDeviceInterfaceDetailW(set.get(), &info, detail, n, nullptr, nullptr))
            continue;
        Str path = detail->DevicePath, key = containerKey(path);
        if (key.find(L"046d") == Str::npos)
            continue; // USB vid_046d and BLE vid&0002046d
        Handle h(CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                             nullptr));
        HIDD_ATTRIBUTES attr{};
        attr.Size = sizeof attr;
        if (!h || !HidD_GetAttributes(h.get(), &attr) || attr.VendorID != 0x046d)
            continue;
        PHIDP_PREPARSED_DATA p = nullptr;
        if (!HidD_GetPreparsedData(h.get(), &p))
            continue;
        Owner<PHIDP_PREPARSED_DATA, HidD_FreePreparsedData> data(p);
        HIDP_CAPS caps{};
        if (HidP_GetCaps(p, &caps) != HIDP_STATUS_SUCCESS)
            continue;
        auto valid = [](USHORT len) { return len == 7 || len == 20; };
        if ((caps.UsagePage == 0xff00 || caps.UsagePage == 0xff43) && valid(caps.InputReportByteLength) &&
            valid(caps.OutputReportByteLength))
            out.push_back({path, key, attr.ProductID, caps.UsagePage, caps.Usage,
                           caps.InputReportByteLength, caps.OutputReportByteLength});
    }
    return out;
}
namespace {
struct Transfer {
    OVERLAPPED ov{};
    Report buffer{};
    Handle done{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    Handle file;
    static void CALLBACK completed(PTP_CALLBACK_INSTANCE, void* context, PTP_WAIT wait, TP_WAIT_RESULT) {
        CloseThreadpoolWait(wait);
        delete static_cast<Transfer*>(context);
    }
};
int transfer(HANDLE file, Report& r, DWORD length, HANDLE cancel, DWORD timeout, bool write) {
    if (length > r.size() || WaitForSingleObject(cancel, 0) != WAIT_TIMEOUT)
        return -1;
    auto op = std::make_unique<Transfer>();
    HANDLE copy = nullptr;
    if (!op->done || !DuplicateHandle(GetCurrentProcess(), file, GetCurrentProcess(), &copy, 0, FALSE,
                                      DUPLICATE_SAME_ACCESS))
        return -1;
    op->file = Handle(copy);
    op->ov.hEvent = op->done.get();
    if (write)
        op->buffer = r;
    Owner<PTP_WAIT, CloseThreadpoolWait> cleanup(
        CreateThreadpoolWait(Transfer::completed, op.get(), nullptr));
    if (!cleanup)
        return -1;
    DWORD count = 0;
    BOOL ok = write ? WriteFile(file, op->buffer.data(), length, nullptr, &op->ov)
                    : ReadFile(file, op->buffer.data(), length, nullptr, &op->ov);
    if (!ok) {
        if (GetLastError() != ERROR_IO_PENDING)
            return -1;
        HANDLE events[] = {cancel, op->done.get()};
        DWORD result = WaitForMultipleObjects(2, events, FALSE, timeout);
        if (result != WAIT_OBJECT_0 + 1) {
            CancelIoEx(file, &op->ov);
            // The driver still owns the buffer until it signals the manual-reset event.
            if (WaitForSingleObject(events[1], 50) != WAIT_OBJECT_0) {
                op.release();
                SetThreadpoolWait(cleanup.release(), events[1], nullptr);
                return -1;
            }
            return result == WAIT_TIMEOUT ? 0 : -1;
        }
    }
    if (!GetOverlappedResult(file, &op->ov, &count, FALSE))
        return -1;
    if (!write)
        r = op->buffer;
    return int(count);
}
} // namespace
int ReadReport(HANDLE file, Report& r, DWORD length, HANDLE cancel, DWORD timeout) {
    return transfer(file, r, length, cancel, timeout, false);
}
int ReadReportBlocking(HANDLE file, Report& r, DWORD length, HANDLE cancel) {
    return ReadReport(file, r, length, cancel, INFINITE);
}
bool WriteReport(HANDLE file, Report& r, DWORD length, HANDLE cancel, DWORD timeout) {
    return transfer(file, r, length, cancel, timeout, true) == int(length);
}
