#include "appearance.h"
#include <objidl.h>
#include <gdiplus.h>
#include <iostream>
#include <algorithm>
using namespace pv;
static void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
static void frame(bool dark, const wchar_t* preview, bool showRecording = true) {
    int width = hudWidth, height = hudHeight;
    check(width == 140 && height == 35, "fixed physical HUD dimensions");
    int left = shadowSide, top = shadowTop;
    int w = left*2 + width, h = top + height + shadowBottom;
    std::vector<DWORD> body(width*height), shadow(w*h);
    renderShadow(shadow.data(),w,h,hudWidth,hudHeight,dark);
    renderHud(body.data(),width,height,palette(dark),L"",true,{0,4,35,42,26,57,100,42,23,0});
    std::vector<DWORD> status(body.size());
    renderHud(status.data(),width,height,palette(dark),L"正在写入",false,{});
    for (const auto* label : {L"转录中", L"重写中"}) {
        std::vector<DWORD> first(body.size()), next(body.size());
        renderHud(first.data(),width,height,palette(dark),label,false,{},HudButton::none,0);
        renderHud(next.data(),width,height,palette(dark),label,false,{},HudButton::none,3);
        check(first != next, "busy spinner advances");
        for (int y = 0; y < height; ++y)
            check(std::equal(first.begin()+y*width+56, first.begin()+(y+1)*width, next.begin()+y*width+56), "status caption stays still");
    }
    check(std::equal(body.begin(), body.end(), status.begin(), [](DWORD a, DWORD b) {
        return (a >> 24) == (b >> 24);
    }), "recording and writing have the same visible silhouette");
    auto at = [&](int x, int y) { return body[y*width+x]; };
    check(body[0] == 0 && (at(hudWidth/2,12) >> 24) == 255, "transparent corners / opaque body");
    check(std::count_if(body.begin(), body.end(), [](DWORD pixel) { auto a = pixel >> 24; return a > 0 && a < 255; }) > width/2,
        "per-pixel antialiasing on the capsule silhouette");
    auto alphaBelow = [&](int distance) { return shadow[(top+height+distance)*w + w/2] >> 24; };
    check(alphaBelow(2) > alphaBelow(18) && alphaBelow(18) > alphaBelow(35) && alphaBelow(35) > 0 && alphaBelow(68) == 0,
        "soft falloff extends beyond the capsule and vanishes before the window edge");
    check(hudButtonAt(cancelX,buttonY)==HudButton::cancel && hudButtonAt(confirmX,buttonY)==HudButton::confirm &&
        hudButtonAt(hudWidth/2,buttonY)==HudButton::none && hudButtonAt(confirmX,hudHeight+1)==HudButton::none, "button hit regions");
    if (!preview) return;
    const auto& displayed = showRecording ? body : status;
    DWORD bg = dark ? 0x262629 : 0xe4e8e8;
    for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) {
        auto& dst = shadow[y*w+x];
        DWORD b = x>=left && x<left+width && y>=top && y<top+height ? displayed[(y-top)*width+x-left] : 0;
        DWORD pass = (255-(dst>>24)) * (255-(b>>24));
        DWORD composite = 0xff000000;
        for (int shift : {0,8,16})
            composite |= std::min<DWORD>(255,((b>>shift)&255)+(((bg>>shift)&255)*pass+32512)/65025) << shift;
        dst = composite;
    }
    Gdiplus::Bitmap bitmap(w,h,w*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(shadow.data()));
    CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
    check(bitmap.Save(preview,&png,nullptr)==Gdiplus::Ok,"write preview");
}
int wmain(int argc, wchar_t** argv) {
    ULONG_PTR graphics{}; Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&graphics,&input,nullptr) != Gdiplus::Ok) return 1;
    int result = 0;
    try {
        for (bool dark : {false,true})
            frame(dark,argc >= 3 ? argv[dark ? 2 : 1] : nullptr);
        if (argc == 4) frame(false, argv[3], false);
    } catch (const std::exception& e) { std::cerr << e.what(); result = 1; }
    Gdiplus::GdiplusShutdown(graphics); return result;
}
