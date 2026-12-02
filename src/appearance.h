#pragma once
#include "core.h"
#include <array>
namespace pv {
struct Palette {
    COLORREF surface, text, accent, border, input;
    bool dark, highContrast = false;
};
Palette palette(bool dark);
Palette systemPalette();
using Wave = std::array<int, 10>;
// Physical screen pixels in the per-monitor-DPI-aware layered window.
inline constexpr int hudWidth = 140, hudHeight = 35;
inline constexpr float buttonY = hudHeight / 2.f, buttonRadius = buttonY - 4.f;
inline constexpr float cancelX = buttonY, confirmX = hudWidth - cancelX;
enum class HudButton { none, cancel, confirm };
HudButton hudButtonAt(double x, double y);
inline constexpr int shadowSide = 56, shadowTop = 42, shadowBottom = 72;
void renderShadow(DWORD* pixels, int width, int height, int logicalWidth, int logicalHeight, bool dark);
// The caller supplies a top-down BGRA surface. RGB is premultiplied by alpha.
void renderHud(void* pixels, int width, int height, const Palette& colors,
    const Text& label, bool recording, const Wave& levels, HudButton pressed = HudButton::none, int spinFrame = -1);
}
