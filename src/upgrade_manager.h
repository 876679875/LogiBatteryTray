#pragma once
#include "common.h"
namespace upgrade {
bool older(const Str& path);
Str image(HANDLE process);
inline Handle openFile(const Str& path, DWORD access, DWORD share = FILE_SHARE_READ | FILE_SHARE_DELETE) {
    Handle file(CreateFileW(path.c_str(), access, share, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || !GetFileInformationByHandle(file.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        info.nNumberOfLinks != 1)
        return {};
    return file;
}
Handle reopenChecked(const Str& path, HANDLE original, DWORD access,
                     DWORD share = FILE_SHARE_READ | FILE_SHARE_DELETE);
bool deletePinned(const Str& path, Handle& pinnedHandle, int attempts, DWORD delayMs);
void deferDelete(Str path, Handle pin);
void stopCleanup();
} // namespace upgrade
class SingleInstance {
    Handle mutex;
    bool owned = false;

  public:
    bool acquire();
    ~SingleInstance() {
        upgrade::stopCleanup();
        if (owned)
            ReleaseMutex(mutex.get());
    }
};
