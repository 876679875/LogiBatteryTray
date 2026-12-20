#pragma once
#include "common.h"
#include <compare>

struct Version {
    WORD major = 0, minor = 0, build = 0, rev = 0;
    auto operator<=>(const Version&) const = default;
};
struct UpdateRelease {
    Version version;
    Str tag, file, url, sha256, notes;
};
struct UpdateCheckResult {
    enum Status { Available, UpToDate, Error } status = Error;
    std::optional<UpdateRelease> release;
    Str error;
};
struct DownloadResult {
    Str path, error;
    Handle pin; // Deny replacement between verification and CreateProcessW.
};

std::optional<Version> parseVersion(View text);
Str formatVersion(Version version);
Str currentVersionTag();
std::optional<Version> productVersion(const Str& path);
Version currentVersion();
std::optional<UpdateRelease> parseUpdateManifest(std::string_view bytes, Version current);
std::vector<std::pair<Str, Str>> buildDownloadEndpoints(const UpdateRelease& rel);
Str sha256Hex(const void* data, size_t size);
UpdateCheckResult checkForUpdate(HANDLE cancelEvent);
DownloadResult downloadUpdate(const UpdateRelease& rel, HANDLE cancelEvent);
bool launchUpdateAndExit(const Str& newExePath);
void applyPendingUpdate(const Str& oldExePath, DWORD oldPid);
