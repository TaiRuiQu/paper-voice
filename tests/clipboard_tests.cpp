#include "ui.h"
#include <iostream>

using namespace pv;
static void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
static Text readText(HWND owner) {
    check(OpenClipboard(owner), "open test clipboard");
    auto handle = GetClipboardData(CF_UNICODETEXT);
    auto* p = handle ? static_cast<const wchar_t*>(GlobalLock(handle)) : nullptr;
    Text result = p ? p : L"";
    if (p) GlobalUnlock(handle);
    CloseClipboard();
    return result;
}
int wmain() {
    // Each window station owns a separate clipboard. Never read or modify the interactive one.
    auto station = CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
    USEROBJECTFLAGS flags{};
    if (!station || !GetUserObjectInformationW(station, UOI_FLAGS, &flags, sizeof(flags), nullptr) ||
        (flags.dwFlags & WSF_VISIBLE) || !SetProcessWindowStation(station)) {
        std::cerr << "Cannot open a noninteractive clipboard station: " << GetLastError() << '\n'; return 1;
    }
    auto desktop = CreateDesktopW(L"ClipboardTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) return 1;
    auto owner = CreateWindowW(L"STATIC", L"", WS_POPUP, 0,0,0,0, nullptr,nullptr,nullptr,nullptr);
    try {
        check(owner != nullptr, "create isolated window");
        ClipboardBackup backup;
        check(copyText(owner, L"保存的内容"), "seed clipboard");
        const auto custom = RegisterClipboardFormatW(L"PaperVoice.Test.Format");
        check(OpenClipboard(owner), "open for custom format");
        auto data = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
        check(data != nullptr, "allocate custom format");
        auto payload = static_cast<DWORD*>(GlobalLock(data));
        check(payload != nullptr, "lock custom format");
        *payload = 123456; GlobalUnlock(data);
        check(SetClipboardData(custom, data) != nullptr, "add custom format");
        CloseClipboard();
        check(backup.stage(owner, L"听写结果"), "stage temporary dictation");
        check(readText(owner) == L"听写结果", "temporary text available for Ctrl+V");
        backup.restore(owner);
        check(!backup.sequence && readText(owner) == L"保存的内容", "restore previous contents");
        check(OpenClipboard(owner), "open restored clipboard");
        data = GetClipboardData(custom); payload = data ? static_cast<DWORD*>(GlobalLock(data)) : nullptr;
        check(payload && *payload == 123456, "restore original custom format and bytes");
        GlobalUnlock(data); CloseClipboard();
        check(backup.stage(owner, L"听写结果"), "stage again");
        check(copyText(owner, L"新复制的内容"), "simulate user copy");
        backup.restore(owner);
        check(!backup.sequence && readText(owner) == L"新复制的内容", "keep user copy");
        check(OpenClipboard(owner) && EmptyClipboard(), "prepare clipboard image");
        DWORD pixel = 0x00123456;
        auto bitmap = CreateBitmap(1, 1, 1, 32, &pixel);
        check(bitmap && SetClipboardData(CF_BITMAP, bitmap), "publish bitmap handle");
        CloseClipboard();
        check(backup.stage(owner, L"图片之后的听写"), "stage dictation over an image");
        backup.restore(owner);
        check(OpenClipboard(owner), "open restored image");
        BITMAP description{};
        check(GetObjectW(GetClipboardData(CF_BITMAP), sizeof(description), &description) &&
            description.bmWidth == 1 && description.bmHeight == 1, "restore a valid bitmap");
        CloseClipboard();
        check(OpenClipboard(owner), "open for owner-display format");
        check(EmptyClipboard(), "clear clipboard");
        SetClipboardData(CF_OWNERDISPLAY, nullptr);
        CloseClipboard();
        check(IsClipboardFormatAvailable(CF_OWNERDISPLAY), "owner-display format available");
        check(backup.stage(owner, L"听写结果"), "stage text despite uncopyable format");
        backup.restore(owner);
        check(!backup.sequence && readText(owner) == L"听写结果", "keep dictation on clipboard without a full backup");
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
