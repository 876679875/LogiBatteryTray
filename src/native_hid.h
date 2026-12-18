#pragma once
#include "common.h"
struct Interface {
    Str path, key;
    USHORT pid{}, page{}, usage{}, input{}, output{};
    Handle open(bool writable) const;
};
using Report = std::array<BYTE, 20>;
std::vector<Interface> enumerateHid();
Str containerKey(Str path);
int ReadReport(HANDLE file, Report& r, DWORD length, HANDLE cancel, DWORD timeout);
bool WriteReport(HANDLE file, Report& r, DWORD length, HANDLE cancel, DWORD timeout);
int ReadReportBlocking(HANDLE file, Report& r, DWORD length, HANDLE cancel);
