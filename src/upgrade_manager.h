#pragma once
#include "common.h"
namespace upgrade {
bool older(const Str& path);
Str image(HANDLE process);
inline Handle openFile(const Str& path, DWORD access, DWORD share = FILE_SHARE_READ) {
    Handle file(CreateFileW(path.c_str(), access, share, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || !GetFileInformationByHandle(file.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        info.nNumberOfLinks != 1)
        return {};
    return file;
}
inline Handle reopenChecked(const Str& path, HANDLE original, DWORD access) {
    Handle file = openFile(path, access);
    FILE_ID_INFO before{}, after{};
    if (!file || !original ||
        !GetFileInformationByHandleEx(original, FileIdInfo, &before, sizeof before) ||
        !GetFileInformationByHandleEx(file.get(), FileIdInfo, &after, sizeof after) ||
        before.VolumeSerialNumber != after.VolumeSerialNumber ||
        memcmp(&before.FileId, &after.FileId, sizeof before.FileId))
        return {};
    return file;
}
} // namespace upgrade
class SingleInstance {
    Handle mutex;
    bool owned = false;

  public:
    bool acquire();
    ~SingleInstance() {
        if (owned)
            ReleaseMutex(mutex.get());
    }
};
