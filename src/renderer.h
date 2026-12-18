#pragma once
#include "settings.h"
#include "hidpp_client.h"
using ImagePtr = std::unique_ptr<Gdiplus::Bitmap>;
inline Gdiplus::Color automaticInk(bool light) {
    return light ? Gdiplus::Color(26, 28, 32) : Gdiplus::Color(0xffffffffu);
}
ImagePtr renderBar(const Devices& items, int height, const Settings& s, bool hover = false);
Icon renderIcon(const Device& d, int size, const Settings& s);
Device exampleDevice(int state, int low = 15);
bool previewSheet(const Str& path);
