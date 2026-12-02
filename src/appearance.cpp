#include "appearance.h"
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include "resource.h"
#include "assets/hud_labels.h"
#include <algorithm>
#include <cmath>
namespace pv {
using namespace Gdiplus;
Palette palette(bool dark) {
    if (dark) return {RGB(34,38,39), RGB(248,250,249), RGB(124,232,184), RGB(91,101,99), RGB(48,54,54), true};
    return {RGB(250,252,251), RGB(25,34,31), RGB(0,119,80), RGB(164,180,172), RGB(255,255,255), false};
}
Palette systemPalette() {
    HIGHCONTRASTW hc{sizeof(hc)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON))
        return {GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_HIGHLIGHT),
            GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_WINDOW), false, true};
    DWORD light = 1, bytes = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
        RRF_RT_REG_DWORD, nullptr, &light, &bytes);
    return palette(!light);
}
static Color color(COLORREF rgb) { return {255, GetRValue(rgb), GetGValue(rgb), GetBValue(rgb)}; }
static void drawMarker(Graphics& g, float left, Color foreground, int frame) {
    if (frame < 0) {
        SolidBrush ink(foreground);
        g.FillEllipse(&ink, left, buttonY-2.5f, 5.f, 5.f);
    } else {
        Pen stroke(foreground, 1.8f);
        stroke.SetStartCap(LineCapRound); stroke.SetEndCap(LineCapRound);
        g.DrawArc(&stroke, RectF(left, buttonY-5.f, 10.f, 10.f), frame * 30.f, 246.f);
    }
}
static bool drawCaption(Graphics& g, const Text& label, Color foreground, int frame) {
    auto caption = std::find_if(std::begin(captions), std::end(captions),
        [&](const CaptionSprite& sprite) { return sprite.text == label; });
    if (caption == std::end(captions)) return false;
    auto module = GetModuleHandleW(nullptr);
    auto resource = FindResourceW(module, MAKEINTRESOURCEW(IDR_HUD_LABELS), RT_RCDATA);
    if (!resource) return false;
    auto bytes = static_cast<const BYTE*>(LockResource(LoadResource(module, resource)));
    if (!bytes) return false;
    Microsoft::WRL::ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(bytes, SizeofResource(module, resource)));
    if (!stream) return false;
    Bitmap atlas(stream.Get());
    if (atlas.GetLastStatus() != Ok) return false;
    ColorMatrix tint{};
    tint.m[0][0] = foreground.GetR()/255.f;
    tint.m[1][1] = foreground.GetG()/255.f;
    tint.m[2][2] = foreground.GetB()/255.f;
    tint.m[3][3] = tint.m[4][4] = 1.f;
    ImageAttributes attributes;
    attributes.SetColorMatrix(&tint);
    const float width = caption->width / 2.f, height = captionRowHeight / 2.f;
    const float offset = frame < 0 ? 12.f : 17.f;
    const float left = std::round((hudWidth - width - offset)/2.f);
    const float row = static_cast<float>(caption - std::begin(captions));
    auto result = g.DrawImage(&atlas, RectF(left+offset, (hudHeight-height)/2.f, width,height),
        0.f, row*captionRowHeight, static_cast<float>(caption->width), static_cast<float>(captionRowHeight), UnitPixel, &attributes);
    if (result != Ok) return false;
    drawMarker(g, left, foreground, frame);
    return true;
}
static void capsule(GraphicsPath& path, RectF r) {
    float d = r.Height;
    path.AddArc(r.X, r.Y, d, d, 90.f, 180.f);
    path.AddArc(r.GetRight() - d, r.Y, d, d, 270.f, 180.f);
    path.CloseFigure();
}
HudButton hudButtonAt(double x, double y) {
    const double dy = y - buttonY;
    for (auto button : {HudButton::cancel, HudButton::confirm}) {
        double dx = x - (button == HudButton::cancel ? cancelX : confirmX);
        if (dx*dx + dy*dy <= buttonRadius*buttonRadius) return button;
    }
    return HudButton::none;
}
void renderShadow(DWORD* pixels, int width, int height, int logicalWidth, int logicalHeight, bool dark) {
    const double sx = static_cast<double>(logicalWidth + 2*shadowSide)/width;
    const double sy = static_cast<double>(logicalHeight + shadowTop + shadowBottom)/height;
    const double radius = logicalHeight/2., halfLine = (logicalWidth - logicalHeight)/2.;
    for (int y = 0; y < height; ++y) {
        // A broad ambient shadow, centered twelve logical pixels below the pill.
        const double dy = (y+.5)*sy - shadowTop - radius - 12.;
        for (int x = 0; x < width; ++x) {
            const double dx = std::max(0., std::abs((x+.5)*sx - shadowSide - logicalWidth/2.) - halfLine);
            const double distance = std::hypot(dx,dy) - radius;
            const double coverage = .5*std::erfc(distance / (1.41421356*17.));
            auto alpha = static_cast<DWORD>(std::lround((dark ? 53. : 43.)*coverage));
            pixels[static_cast<size_t>(y)*width + x] = alpha << 24;
        }
    }
}
void renderHud(void* pixels, int width, int height, const Palette& colors,
        const Text& label, bool recording, const Wave& levels, HudButton pressed, int spinFrame) {
    constexpr int sample = 2;
    Bitmap high(width * sample, height * sample, PixelFormat32bppPARGB);
    {
        Graphics g(&high);
        g.SetPageUnit(UnitPixel);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.Clear(Color(0,0,0,0));
        g.ScaleTransform(static_cast<float>(width * sample) / hudWidth, static_cast<float>(height * sample) / hudHeight);
        GraphicsPath shell;
        capsule(shell, RectF(1.4f,1.4f,hudWidth-2.8f,hudHeight-2.8f));
        const Color shellColor = colors.highContrast ? color(colors.surface) :
            colors.dark ? Color(255,42,41,44) : Color(255,29,27,28);
        const Color foreground = colors.highContrast ? color(colors.text) : Color(255,251,250,250);
        SolidBrush surface(shellColor), ink(foreground);
        g.FillPath(&surface, &shell);
        Pen rim(colors.highContrast ? foreground : colors.dark ? Color(255,123,120,124) : Color(255,63,60,61), 2.f);
        g.DrawPath(&rim, &shell);
        if (recording) {
            SolidBrush cancel(colors.highContrast ? color(colors.input) : pressed == HudButton::cancel ?
                Color(255,99,97,99) : colors.dark ? Color(255,82,80,84) : Color(255,67,65,66));
            SolidBrush confirm(pressed == HudButton::confirm && !colors.highContrast ? Color(255,210,209,209) : foreground);
            g.FillEllipse(&cancel, cancelX-buttonRadius,buttonY-buttonRadius,2*buttonRadius,2*buttonRadius);
            g.FillEllipse(&confirm, confirmX-buttonRadius,buttonY-buttonRadius,2*buttonRadius,2*buttonRadius);
            Pen cross(foreground, 1.8f); cross.SetStartCap(LineCapRound); cross.SetEndCap(LineCapRound);
            g.DrawLine(&cross,cancelX-3.5f,buttonY-3.5f,cancelX+3.5f,buttonY+3.5f);
            g.DrawLine(&cross,cancelX+3.5f,buttonY-3.5f,cancelX-3.5f,buttonY+3.5f);
            Pen check(colors.highContrast ? color(colors.surface) : Color(255,78,76,77), 2.f);
            check.SetStartCap(LineCapRound); check.SetEndCap(LineCapRound); check.SetLineJoin(LineJoinRound);
            PointF tick[]{PointF(confirmX-5,buttonY),PointF(confirmX-2,buttonY+3),PointF(confirmX+5,buttonY-4)};
            g.DrawLines(&check,tick,3);
            Pen stroke(foreground, 2.f); stroke.SetStartCap(LineCapRound); stroke.SetEndCap(LineCapRound);
            for (size_t i = 0; i < levels.size(); ++i) {
                const float fraction = static_cast<float>(i)/(levels.size()-1);
                const float x = hudWidth * (.32f + .36f * fraction);
                const float taper = std::sin(3.14159f * static_cast<float>(i)/(levels.size()-1));
                const float h = .12f + std::clamp(levels[i], 0, 100) * .077f * taper;
                g.DrawLine(&stroke, x, buttonY - h, x, buttonY + h);
            }
        } else if (!drawCaption(g, label, foreground, spinFrame)) {
            Font font(L"Microsoft YaHei UI", 14.f, FontStyleBold, UnitPixel);
            StringFormat format(StringFormat::GenericTypographic());
            format.SetLineAlignment(StringAlignmentCenter); format.SetAlignment(StringAlignmentCenter);
            format.SetFormatFlags(StringFormatFlagsNoWrap); format.SetTrimming(StringTrimmingEllipsisCharacter);
            RectF measured{};
            g.MeasureString(label.c_str(), -1, &font, PointF(0.f,0.f), &format, &measured);
            float textWidth = std::min(measured.Width + 2.f, hudWidth - 32.f);
            float offset = spinFrame < 0 ? 12.f : 17.f;
            float left = (hudWidth - textWidth - offset) / 2.f;
            drawMarker(g, left, foreground, spinFrame);
            g.DrawString(label.c_str(), -1, &font, RectF(left+offset,0.f,textWidth,hudHeight), &format, &ink);
        }
    }
    Bitmap result(width, height, width * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(pixels));
    Graphics down(&result);
    down.SetCompositingMode(CompositingModeSourceCopy);
    down.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    down.SetPixelOffsetMode(PixelOffsetModeHalf);
    down.DrawImage(&high, Rect(0,0,width,height), 0,0,width*sample,height*sample, UnitPixel);
}
}
