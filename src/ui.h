#pragma once
#include "core.h"
#include "appearance.h"
#include <array>
#include <ole2.h>
#include <wrl/client.h>

namespace pv {
inline constexpr const wchar_t* hotkeyNames[]{L"右 Ctrl + 右 Shift", L"Ctrl + Shift + F8", L"Ctrl + Shift + F9", L"Ctrl + Alt + Space"};
enum : int { ShortcutHotkey = 1, EscapeHotkey = 2, ShiftedHotkey = 3 };
bool registerShortcut(HWND hwnd, int choice);
void unregisterShortcut(HWND hwnd, int choice);
bool settingsDialog(HWND owner, Settings& existing, const std::filesystem::path& path, bool registered);
bool wordsDialog(HWND owner, Settings& existing, const std::filesystem::path& path);
void resultDialog(HWND owner, const Text& note, const Text& result);
bool copyText(HWND owner, const Text& value);
struct ClipboardBackup {
    struct Format { UINT id; HANDLE data; };
    std::vector<Format> formats;
    DWORD sequence{};
    bool restorable{};
    void clear();
    ~ClipboardBackup() { clear(); }
    bool stage(HWND owner, const Text& text);
    bool paste(HWND owner, const Text& text, Context& target);
    void restore(HWND owner);
};
enum class HudMode { status, recording, busy };
class Overlay {
    HWND hwnd{}, shadow{}, recipient{}, captionWindow{};
    ULONG_PTR graphics{};
    SIZE size{};
    POINT position{};
    Palette colors{};
    Text label;
    Text subtitle;
    int spinFrame = -1;
    bool recording{};
    Wave bars{};
    HudButton pressed = HudButton::none;
    HudButton hit(POINT p) const;
    void paint();
    void paintShadow();
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
public:
    void init(HINSTANCE, HWND recipient);
    void show(const Text& title, HudMode mode = HudMode::status);
    void preview(Text text);
    void tick(int level);
    void hide();
    ~Overlay();
};
inline constexpr UINT HudAction = WM_APP + 4;
}
