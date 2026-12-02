#include "ui.h"
#include <gdiplus.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
namespace pv {
#ifdef PV_DESKTOP_FIXTURE
static constexpr auto hudClass = L"PaperVoice.Fixture.Hud";
#else
static constexpr auto hudClass = L"PaperVoice.Hud";
#endif
HudButton Overlay::hit(POINT p) const {
    if (!recording || !size.cx || !size.cy) return HudButton::none;
    return hudButtonAt(static_cast<double>(p.x)*hudWidth/size.cx, static_cast<double>(p.y)*hudHeight/size.cy);
}
LRESULT CALLBACK Overlay::proc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
    auto* overlay = reinterpret_cast<Overlay*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (msg == WM_TIMER && w == 1 && overlay && overlay->spinFrame >= 0) {
        overlay->spinFrame = (overlay->spinFrame + 1) % 12; overlay->paint(); return 0;
    }
    if ((msg == WM_SETTINGCHANGE || msg == WM_THEMECHANGED || msg == WM_SYSCOLORCHANGE) && overlay && IsWindowVisible(window)) {
        overlay->colors = systemPalette(); overlay->paintShadow(); overlay->paint();
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (overlay && msg == WM_NCHITTEST) {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; ScreenToClient(window, &p);
        return overlay->hit(p) == HudButton::none ? HTTRANSPARENT : HTCLIENT;
    }
    if (overlay && msg == WM_LBUTTONDOWN) {
        overlay->pressed = overlay->hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        if (overlay->pressed != HudButton::none) { SetCapture(window); overlay->paint(); }
        return 0;
    }
    if (overlay && msg == WM_LBUTTONUP) {
        auto action = overlay->pressed;
        if (GetCapture() == window) ReleaseCapture();
        overlay->pressed = HudButton::none;
        if (action != HudButton::none && action == overlay->hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)}))
            PostMessageW(overlay->recipient, HudAction, static_cast<WPARAM>(action), 0);
        return 0;
    }
    if (overlay && msg == WM_CAPTURECHANGED) overlay->pressed = HudButton::none;
    if (overlay && msg == WM_SETCURSOR && LOWORD(l) == HTCLIENT) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
    return DefWindowProcW(window, msg, w, l);
}
void Overlay::init(HINSTANCE instance, HWND owner) {
    recipient = owner;
    WNDCLASSW wc{}; wc.hInstance = instance; wc.lpszClassName = hudClass; wc.lpfnWndProc = proc;
    RegisterClassW(&wc);
    shadow = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_TRANSPARENT,
        L"STATIC", L"", WS_POPUP, 0,0,0,0, nullptr,nullptr,instance,nullptr);
    hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        wc.lpszClassName, L"Paper Voice 状态", WS_POPUP, 0,0,0,0, nullptr,nullptr,instance,this);
    captionWindow = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_TRANSPARENT,
        L"STATIC", L"", WS_POPUP, 0,0,0,0, hwnd,nullptr,instance,nullptr);
}
void Overlay::show(const Text& title, HudMode mode) {
    if (!graphics) {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&graphics, &input, nullptr) != Gdiplus::Ok) return;
    }
    preview({});
    KillTimer(hwnd, 1);
    recording = mode == HudMode::recording; label = title; if (recording) bars.fill(0);
    spinFrame = mode == HudMode::busy ? 0 : -1;
    if (spinFrame == 0) SetTimer(hwnd, 1, 75, nullptr);
    colors = systemPalette(); SetWindowTextW(hwnd, label.c_str());
    HMONITOR monitor = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    UINT dpi = 96, yDpi{};
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &yDpi))) dpi = 96;
    pressed = HudButton::none;
    size = {hudWidth, hudHeight};
    MONITORINFO info{sizeof(info)}; GetMonitorInfoW(monitor, &info);
    int bottomMargin = MulDiv(24, dpi, 96);
    position = {(info.rcWork.left + info.rcWork.right - size.cx)/2, info.rcWork.bottom - size.cy - bottomMargin};
    paintShadow(); paint();
    SetWindowPos(hwnd, HWND_TOPMOST, 0,0,0,0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}
void Overlay::tick(int level) {
    if (!recording) return;
    std::move(bars.begin()+1, bars.end(), bars.begin()); bars.back() = level;
    paint();
}
template<typename Draw>
static void present(HWND window, POINT position, SIZE size, Draw draw) {
    BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size.cx; bi.bmiHeader.biHeight = -size.cy;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    HDC memory = CreateCompatibleDC(nullptr);
    void* pixels{};
    auto bitmap = CreateDIBSection(memory, &bi, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (bitmap && pixels) {
        draw(pixels);
        auto old = SelectObject(memory, bitmap);
        POINT origin{}; BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        UpdateLayeredWindow(window, nullptr, &position, &size, memory, &origin, 0, &blend, ULW_ALPHA);
        SelectObject(memory, old);
    }
    if (bitmap) DeleteObject(bitmap);
    if (memory) DeleteDC(memory);
}
void Overlay::preview(Text text) {
    using namespace Gdiplus;
    if (subtitle == text) return;
    subtitle = std::move(text);
    SetWindowTextW(captionWindow, subtitle.c_str());
    if (subtitle.empty()) { ShowWindow(captionWindow, SW_HIDE); return; }
    const auto scale = GetDpiForWindow(hwnd) / 96.f;
    Font font(L"Microsoft YaHei UI", 14.f * scale, FontStyleRegular, UnitPixel);
    StringFormat format;
    format.SetLineAlignment(StringAlignmentCenter); format.SetAlignment(StringAlignmentCenter);
    format.SetFormatFlags(StringFormatFlagsNoWrap); format.SetTrimming(StringTrimmingEllipsisCharacter);
    Graphics measure(hwnd);
    RectF bounds;
    measure.MeasureString(subtitle.c_str(), -1, &font, PointF(0,0), &format, &bounds);
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info);
    SIZE extent{std::min(static_cast<LONG>(std::ceil(bounds.Width + 24*scale)), info.rcWork.right - info.rcWork.left),
        static_cast<LONG>(std::ceil(32*scale))};
    POINT origin{position.x + (size.cx - extent.cx)/2, position.y - extent.cy - 5};
    present(captionWindow, origin, extent, [&](void* pixels) {
        Bitmap surface(extent.cx, extent.cy, extent.cx*4, PixelFormat32bppPARGB, static_cast<BYTE*>(pixels));
        Graphics g(&surface); g.Clear(Color(0,0,0,0));
        g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        SolidBrush background(Color(248, GetRValue(colors.surface), GetGValue(colors.surface), GetBValue(colors.surface)));
        SolidBrush ink(Color(255, GetRValue(colors.text), GetGValue(colors.text), GetBValue(colors.text)));
        GraphicsPath pill;
        REAL h = static_cast<REAL>(extent.cy), w = static_cast<REAL>(extent.cx);
        pill.AddArc(0.f,0.f,h,h,90.f,180.f); pill.AddArc(w-h,0.f,h,h,270.f,180.f); pill.CloseFigure();
        g.FillPath(&background, &pill);
        g.DrawString(subtitle.c_str(), -1, &font, RectF(7*scale,0,w-14*scale,h), &format, &ink);
    });
    SetWindowPos(captionWindow, HWND_TOPMOST, 0,0,0,0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}
void Overlay::paint() {
    if (!graphics || !size.cx || !size.cy) return;
    present(hwnd, position, size, [&](void* px) {
        renderHud(px, size.cx, size.cy, colors, label, recording, bars, pressed, spinFrame);
    });
}
void Overlay::paintShadow() {
    if (colors.highContrast) { ShowWindow(shadow, SW_HIDE); return; }
    SIZE extent{size.cx + shadowSide*2, size.cy + shadowTop + shadowBottom};
    POINT origin{position.x-shadowSide, position.y-shadowTop};
    present(shadow, origin, extent, [&](void* px) {
        renderShadow(static_cast<DWORD*>(px), extent.cx, extent.cy, hudWidth, hudHeight, colors.dark);
    });
    SetWindowPos(shadow, hwnd, 0,0,0,0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}
void Overlay::hide() {
    KillTimer(hwnd, 1); spinFrame = -1; preview({});
    for (HWND window : {hwnd, shadow})
        SetWindowPos(window, nullptr, 0,0,0,0, SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    recording = false;
}
Overlay::~Overlay() {
    if (hwnd) DestroyWindow(hwnd);
    if (shadow) DestroyWindow(shadow);
    if (graphics) Gdiplus::GdiplusShutdown(graphics);
}
}
