#pragma once
#include "settings.h"
#include "hidpp_client.h"
HWND openDeviceManagerDialog(HWND owner, Settings& s, Devices devices, HWND existing = nullptr);
