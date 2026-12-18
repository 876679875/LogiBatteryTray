#include "tray_app.h"
#include "renderer.h"
#include "upgrade_manager.h"
#include "updater.h"
namespace {
struct GraphicsRuntime {
    ULONG_PTR token{};
    GraphicsRuntime() {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok)
            token = 0;
    }
    ~GraphicsRuntime() {
        if (token)
            Gdiplus::GdiplusShutdown(token);
    }
};
int probe() {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) {
        AttachConsole(ATTACH_PARENT_PROCESS);
        out = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    HidClient client;
    Str log = L"=== Logitech HID++ 2.0 Probe ===\n";
    auto start = std::chrono::steady_clock::now();
    client.poll(true, &log);
    auto mid = std::chrono::steady_clock::now();
    client.poll(false);
    auto end = std::chrono::steady_clock::now();
    auto ms = [](auto dt) {
        return std::to_wstring(std::chrono::duration_cast<std::chrono::milliseconds>(dt).count()) + L"ms";
    };
    auto devices = client.snapshot();
    log += L"Devices: " + std::to_wstring(devices.size()) + L" | FullScan=" + ms(mid - start) +
           L" | FastRefresh=" + ms(end - mid) + L"\n";
    for (auto& d : devices) {
        log += d.description() + L" | PID=0x" + hex(d.pid, 4) + L" | Slot=0x" + hex(d.slot) +
               L" | Feature=0x" + hex(d.feature, 4);
        if (d.mv)
            log += L" | " + std::to_wstring(d.mv) + L" mV";
        log += L"\n";
    }
    DWORD mode = 0, n = 0;
    if (GetConsoleMode(out, &mode))
        WriteConsoleW(out, log.data(), DWORD(log.size()), &n, nullptr);
    else {
        auto data = utf8(log);
        WriteFile(out, data.data(), DWORD(data.size()), &n, nullptr);
    }
    return 0;
}
} // namespace
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int argc = 0;
    Owner<LPWSTR*, LocalFree> argv(CommandLineToArgvW(GetCommandLineW(), &argc));
    if (!argv)
        return 1;
    if (argc > 1 && !_wcsicmp(argv.get()[1], L"--probe"))
        return probe();
    GraphicsRuntime runtime;
    if (!runtime.token)
        return 1;
    if (argc > 1 && !_wcsicmp(argv.get()[1], L"--preview-sheet")) {
        if (argc != 3)
            return 2;
        Str path(32768, 0);
        DWORD n = GetFullPathNameW(argv.get()[2], DWORD(path.size()), path.data(), nullptr);
        if (!n || n >= path.size())
            return 2;
        path.resize(n);
        return previewSheet(path) ? 0 : 1;
    }
    if (argc == 4 && !_wcsicmp(argv.get()[1], L"--apply-update")) {
        View text = argv.get()[3];
        if (text.empty() || text.find_first_not_of(L"0123456789") != View::npos)
            return 2;
        auto pid = wcstoull(argv.get()[3], nullptr, 10);
        if (pid > MAXDWORD)
            return 2;
        applyPendingUpdate(argv.get()[2], DWORD(pid));
    } else if (argc > 1)
        return 2;
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    SingleInstance single;
    if (!single.acquire())
        return 0;
    return runTray();
}
