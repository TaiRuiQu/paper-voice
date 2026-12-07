#include "ui.h"
#include "resource.h"
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <cmath>

namespace pv {
static Text controlText(HWND dlg, int id) {
    HWND field = GetDlgItem(dlg, id);
    Text value(GetWindowTextLengthW(field) + 1, L'\0');
    value.resize(GetWindowTextW(field, value.data(), static_cast<int>(value.size())));
    return value;
}
static Text crlf(const Text& s) {
    Text result;
    for (auto c : normalizeLines(s)) { if (c == L'\n') result += L'\r'; result += c; }
    return result;
}
// Raw keyboard input is watched in every mode: it drives the right-side chord
// when that is the chosen hotkey and lets ESC cancel a dictation regardless of
// the configured shortcut. It only observes keys; it never consumes them.
bool registerShortcut(HWND hwnd, int choice) {
    RAWINPUTDEVICE keyboard{1, 6, RIDEV_INPUTSINK, hwnd};
    bool watched = RegisterRawInputDevices(&keyboard, 1, sizeof(keyboard)) != FALSE;
    if (choice == 0) return watched;
    UINT mods = choice == 3 ? MOD_CONTROL | MOD_ALT : MOD_CONTROL | MOD_SHIFT;
    UINT key = choice == 3 ? VK_SPACE : choice == 1 ? VK_F8 : VK_F9;
    if (!RegisterHotKey(hwnd, ShortcutHotkey, mods | MOD_NOREPEAT, key)) return false;
    // Left Shift + hotkey skips the rewrite. Ctrl+Shift hotkeys already fire with an extra Shift.
    if (!(mods & MOD_SHIFT)) RegisterHotKey(hwnd, ShiftedHotkey, mods | MOD_SHIFT | MOD_NOREPEAT, key);
    return true;
}
void unregisterShortcut(HWND hwnd, int choice) {
    RAWINPUTDEVICE keyboard{1, 6, RIDEV_REMOVE, nullptr};
    RegisterRawInputDevices(&keyboard, 1, sizeof(keyboard));
    if (choice != 0) { UnregisterHotKey(hwnd, ShortcutHotkey); UnregisterHotKey(hwnd, ShiftedHotkey); }
}
struct DialogData {
    Settings* config{};
    const std::filesystem::path* path{};
    int kind;
    bool registered{};
    Text note, result;
    Palette colors{};
};
static void themeDialog(HWND dlg, DialogData& data) {
    data.colors = systemPalette();
    BOOL dark = data.colors.dark;
    DwmSetWindowAttribute(dlg, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    EnumChildWindows(dlg, [](HWND field, LPARAM mode) -> BOOL {
        SetWindowTheme(field, mode ? L"DarkMode_Explorer" : nullptr, nullptr);
        return TRUE;
    }, dark);
    RedrawWindow(dlg, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}
static void options(HWND dlg, int id, const Words& items, int selected = -1) {
    for (const auto& item : items) SendDlgItemMessageW(dlg, id, CB_ADDSTRING, 0, (LPARAM)item.c_str());
    SendDlgItemMessageW(dlg, id, CB_SETCURSEL, selected, 0);
}
static void showPage(HWND dlg, int selected) {
    auto group = [&](int tab, std::initializer_list<int> controls) {
        for (int id : controls) ShowWindow(GetDlgItem(dlg, id), selected == tab ? SW_SHOW : SW_HIDE);
    };
    group(IDC_TAB_SPEECH, {IDC_ASR_PROVIDER_LABEL, IDC_ASR_PROVIDER});
    const bool azure = SendDlgItemMessageW(dlg, IDC_ASR_PROVIDER, CB_GETCURSEL, 0, 0) == 1;
    for (int id : {IDC_S_LABEL1, IDC_BASE, IDC_S_LABEL2, IDC_KEY, IDC_S_LABEL3, IDC_ASR})
        ShowWindow(GetDlgItem(dlg, id), selected == IDC_TAB_SPEECH && !azure ? SW_SHOW : SW_HIDE);
    for (int id : {IDC_AZURE_BASE_LABEL, IDC_AZURE_BASE, IDC_AZURE_KEY_LABEL, IDC_AZURE_KEY, IDC_AZURE_MODEL_LABEL, IDC_AZURE_MODEL, IDC_AZURE_LOCALE_LABEL, IDC_AZURE_LOCALE})
        ShowWindow(GetDlgItem(dlg, id), selected == IDC_TAB_SPEECH && azure ? SW_SHOW : SW_HIDE);
    group(IDC_TAB_WRITING, {IDC_WRITE_FORMAT_LABEL, IDC_WRITE_FORMAT, IDC_W_LABEL1, IDC_WRITE_BASE, IDC_W_LABEL2, IDC_WRITE_KEY, IDC_W_LABEL3, IDC_LLM, IDC_W_EFFORT_LABEL, IDC_EFFORT, IDC_FAST_REWRITE, IDC_EXPLICIT_CACHE});
    group(IDC_TAB_LIVE, {IDC_LIVE_ENABLE, IDC_ELEVEN_MODEL_LABEL, IDC_LIVE_BASE_LABEL, IDC_ELEVEN_BASE, IDC_LIVE_KEY_LABEL, IDC_ELEVEN_KEY});
    group(IDC_TAB_OPTIONS, {IDC_P_LABEL1, IDC_HOTKEY, IDC_P_LABEL2, IDC_DELAY, IDC_P_LABEL3, IDC_BIAS, IDC_P_LABEL4, IDC_RECENT, IDC_WINDOWS, IDC_CONTEXT, IDC_HISTORY});
    CheckRadioButton(dlg, IDC_TAB_SPEECH, IDC_TAB_LIVE, selected);
}
// Indexed by WriterFormat: default Base URL and suggested models for each rewrite API format.
static const wchar_t* writerBases[]{L"https://openrouter.ai/api/v1", L"https://generativelanguage.googleapis.com/v1beta", L"https://api.anthropic.com/v1"};
static const Words writerModels[]{
    {L"openai/gpt-6-luna", L"openai/gpt-5.4-mini", L"openai/gpt-4.1-mini", L"openai/gpt-5.5", L"google/gemini-3.5-flash"},
    {L"gemini-3.8-flash", L"gemini-3.5-flash", L"gemini-flash-latest"},
    {L"claude-haiku-5-5", L"claude-sonnet-5-5", L"claude-opus-5-5"}};
static void writerChoices(HWND dlg, int format) {
    auto model = controlText(dlg, IDC_LLM);  // CB_RESETCONTENT also clears the edit text.
    SendDlgItemMessageW(dlg, IDC_LLM, CB_RESETCONTENT, 0, 0);
    options(dlg, IDC_LLM, writerModels[format]);
    SetDlgItemTextW(dlg, IDC_LLM, model.c_str());
}
static void switchWriterFormat(HWND dlg) {
    auto format = static_cast<int>(SendDlgItemMessageW(dlg, IDC_WRITE_FORMAT, CB_GETCURSEL, 0, 0));
    if (format < 0 || format > 2) return;
    auto base = trim(controlText(dlg, IDC_WRITE_BASE));
    writerChoices(dlg, format);
    // Only replace values the user has not customized.
    if (base.empty() || std::find(std::begin(writerBases), std::end(writerBases), base) != std::end(writerBases)) {
        SetDlgItemTextW(dlg, IDC_WRITE_BASE, writerBases[format]);
        SetDlgItemTextW(dlg, IDC_LLM, writerModels[format][0].c_str());
    }
}
static void setup(HWND dlg, DialogData& d) {
    themeDialog(dlg, d);
    SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_PAPER)));
    if (d.kind == IDD_RESULT) {
        SetDlgItemTextW(dlg, IDC_NOTE, d.note.c_str()); SetDlgItemTextW(dlg, IDC_BODY, crlf(d.result).c_str());
        EnableWindow(GetDlgItem(dlg, IDOK), !d.result.empty()); return;
    }
    auto& s = *d.config;
    if (d.kind == IDD_WORDS) {
        SetDlgItemTextW(dlg, IDC_BODY, join(s.words, L"\r\n").c_str()); return;
    }
    options(dlg, IDC_ASR_PROVIDER, {L"OpenAI 兼容接口", L"Azure Speech"}, s.speechProvider == SpeechProvider::azureSpeech ? 1 : 0);
    SetDlgItemTextW(dlg, IDC_AZURE_BASE, s.azureSpeech.base.c_str()); SetDlgItemTextW(dlg, IDC_AZURE_KEY, s.azureSpeech.key.c_str());
    options(dlg, IDC_AZURE_MODEL, {azureMaiModel, L"Azure 标准快速转录"}, s.azureModel.empty() ? 1 : 0);
    SetDlgItemTextW(dlg, IDC_AZURE_LOCALE, s.azureLocale.c_str());
    SendDlgItemMessageW(dlg, IDC_AZURE_BASE, EM_SETCUEBANNER, FALSE, (LPARAM)L"https://资源名.cognitiveservices.azure.com");
    SendDlgItemMessageW(dlg, IDC_AZURE_LOCALE, EM_SETCUEBANNER, FALSE, (LPARAM)L"留空自动识别");
    SetDlgItemTextW(dlg, IDC_BASE, s.speech.base.c_str()); SetDlgItemTextW(dlg, IDC_KEY, s.speech.key.c_str());
    SetDlgItemTextW(dlg, IDC_WRITE_BASE, s.writing.base.c_str()); SetDlgItemTextW(dlg, IDC_WRITE_KEY, s.writing.key.c_str());
    SendDlgItemMessageW(dlg, IDC_WRITE_KEY, EM_SETCUEBANNER, FALSE, (LPARAM)L"地址相同时可留空，复用转录密钥");
    options(dlg, IDC_ASR, {L"openai/gpt-4o-transcribe", L"openai/whisper-large-v3-turbo", L"openai/gpt-4o-mini-transcribe"});
    options(dlg, IDC_WRITE_FORMAT, {L"OpenAI 兼容接口", L"Google AI Studio（Gemini）", L"Anthropic API（Claude）"}, static_cast<int>(s.writerFormat));
    options(dlg, IDC_LLM, writerModels[static_cast<int>(s.writerFormat)]);
    SetDlgItemTextW(dlg, IDC_ASR, s.asr.c_str()); SetDlgItemTextW(dlg, IDC_LLM, s.llm.c_str());
    SetDlgItemTextW(dlg, IDC_EFFORT, s.effort.c_str());
    SendDlgItemMessageW(dlg, IDC_EFFORT, EM_SETCUEBANNER, FALSE, (LPARAM)L"留空用模型默认，如 low、none");
    CheckDlgButton(dlg, IDC_FAST_REWRITE, s.fastRewrite ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_EXPLICIT_CACHE, s.explicitCache ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_LIVE_ENABLE, s.live ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemTextW(dlg, IDC_ELEVEN_BASE, s.elevenLabs.base.c_str()); SetDlgItemTextW(dlg, IDC_ELEVEN_KEY, s.elevenLabs.key.c_str());
    options(dlg, IDC_HOTKEY, {hotkeyNames[0], hotkeyNames[1], hotkeyNames[2], hotkeyNames[3]}, s.hotkey);
    options(dlg, IDC_DELAY, {L"关闭", L"写入 3 秒后检查", L"写入 5 秒后检查"}, s.delay == 3 ? 1 : s.delay == 5 ? 2 : 0);
    options(dlg, IDC_BIAS, {L"提示词（GPT Transcribe / Whisper）", L"关键词列表（支持 keyterms 的服务）", L"仅在重写时使用"}, s.bias);
    options(dlg, IDC_RECENT, {L"关闭", L"发送最近 3 条", L"发送最近 5 条", L"发送最近 10 条"},
        s.recentCount == 3 ? 1 : s.recentCount == 5 ? 2 : s.recentCount == 10 ? 3 : 0);
    CheckDlgButton(dlg, IDC_CONTEXT, s.context ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_WINDOWS, s.windows ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_HISTORY, s.history ? BST_CHECKED : BST_UNCHECKED);
    showPage(dlg, IDC_TAB_SPEECH);
}
static void commit(HWND dlg, DialogData& data) {
    if (data.kind == IDD_RESULT) {
        if (!copyText(dlg, data.result)) throw Error(L"剪贴板被占用，请重试。");
        return;
    }
    auto s = *data.config;
    if (data.kind == IDD_WORDS) {
        auto lines = normalizeLines(controlText(dlg, IDC_BODY));
        s.words = splitWords(lines);
        // Report out-of-range entries instead of silently truncating user edits.
        size_t start = 0, count = 0;
        while (start < lines.size()) {
            auto end = lines.find(L'\n', start);
            auto word = trim(lines.substr(start, end - start));
            if (!word.empty()) ++count;
            if (word.size() > 64 || word.find(L'\t') != Text::npos || count > 128) throw Error(L"每行一个词，最多 128 行，每行 64 字以内。");
            if (end == Text::npos) break;
            start = end + 1;
        }
    } else {
        auto get = [&](int id) { return trim(controlText(dlg, id)); };
        auto selected = [&](int id) { return static_cast<int>(SendDlgItemMessageW(dlg, id, CB_GETCURSEL, 0, 0)); };
        s.speechProvider = selected(IDC_ASR_PROVIDER) == 1 ? SpeechProvider::azureSpeech : SpeechProvider::openAiCompatible;
        s.azureSpeech = {get(IDC_AZURE_BASE), get(IDC_AZURE_KEY)}; s.azureLocale = get(IDC_AZURE_LOCALE);
        s.azureModel = selected(IDC_AZURE_MODEL) == 1 ? L"" : azureMaiModel;
        s.writerFormat = static_cast<WriterFormat>(std::clamp(selected(IDC_WRITE_FORMAT), 0, 2));
        s.speech = {get(IDC_BASE), get(IDC_KEY)}; s.writing = {get(IDC_WRITE_BASE), get(IDC_WRITE_KEY)};
        s.asr = get(IDC_ASR); s.llm = get(IDC_LLM); s.effort = get(IDC_EFFORT);
        s.fastRewrite = IsDlgButtonChecked(dlg, IDC_FAST_REWRITE) == BST_CHECKED;
        s.explicitCache = IsDlgButtonChecked(dlg, IDC_EXPLICIT_CACHE) == BST_CHECKED;
        s.live = IsDlgButtonChecked(dlg, IDC_LIVE_ENABLE) == BST_CHECKED;
        s.elevenLabs = {get(IDC_ELEVEN_BASE), get(IDC_ELEVEN_KEY)};
        s.hotkey = selected(IDC_HOTKEY); const int seconds[]{0, 3, 5}; s.delay = seconds[selected(IDC_DELAY)];
        const int counts[]{0, 3, 5, 10}; s.recentCount = counts[selected(IDC_RECENT)];
        s.bias = selected(IDC_BIAS); s.context = IsDlgButtonChecked(dlg, IDC_CONTEXT) == BST_CHECKED;
        s.windows = IsDlgButtonChecked(dlg, IDC_WINDOWS) == BST_CHECKED;
        s.history = IsDlgButtonChecked(dlg, IDC_HISTORY) == BST_CHECKED;
    }
    validate(s);
    const auto missingOpenRouterKey = [](const Endpoint& endpoint) {
        return endpoint.key.empty() && (endpoint.base == L"https://openrouter.ai/api/v1" || endpoint.base == L"https://openrouter.ai/api/v1/");
    };
    if (s.speechProvider == SpeechProvider::openAiCompatible && missingOpenRouterKey(s.speech))
        throw Error(L"请填写 OpenRouter 转录服务所需的 API 密钥。");
    if (missingOpenRouterKey(s.writer())) throw Error(L"请填写重写服务所需的 OpenRouter API 密钥。");
    HWND owner = GetWindow(dlg, GW_OWNER);
    bool switchKey = data.kind == IDD_SETTINGS && (!data.registered || s.hotkey != data.config->hotkey);
    if (switchKey) {
        if (data.registered) unregisterShortcut(owner, data.config->hotkey);
        if (!registerShortcut(owner, s.hotkey)) {
            if (data.registered) registerShortcut(owner, data.config->hotkey);
            throw Error(L"这个快捷键已被其他程序使用，请选择另一个。");
        }
    }
    try { save(s, *data.path); }
    catch (...) {
        if (switchKey) { unregisterShortcut(owner, s.hotkey); if (data.registered) registerShortcut(owner, data.config->hotkey); }
        throw;
    }
    *data.config = std::move(s);
}
static INT_PTR CALLBACK dialogProc(HWND dlg, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_INITDIALOG) {
        SetWindowLongPtrW(dlg, DWLP_USER, l);
        setup(dlg, *reinterpret_cast<DialogData*>(l)); return TRUE;
    }
    auto* data = reinterpret_cast<DialogData*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (data && (msg == WM_SETTINGCHANGE || msg == WM_THEMECHANGED || msg == WM_SYSCOLORCHANGE)) {
        themeDialog(dlg, *data);
    }
    if (data && data->colors.dark && (msg == WM_CTLCOLORDLG || msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX || msg == WM_CTLCOLORBTN)) {
        HDC dc = reinterpret_cast<HDC>(w);
        auto bg = (msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX) ? data->colors.input : data->colors.surface;
        SetTextColor(dc, data->colors.text); SetBkColor(dc, bg); SetDCBrushColor(dc, bg);
        return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
    }
    if (data && data->colors.dark && msg == WM_NOTIFY) {
        auto* cd = reinterpret_cast<NMCUSTOMDRAW*>(l);
        if (cd->hdr.code == NM_CUSTOMDRAW && cd->dwDrawStage == CDDS_PREPAINT) {
            wchar_t cls[24]{}; GetClassNameW(cd->hdr.hwndFrom, cls, 24);
            if (!_wcsicmp(cls, L"Button")) {
                auto id = static_cast<int>(cd->hdr.idFrom);
                bool check = id == IDC_CONTEXT || id == IDC_WINDOWS || id == IDC_LIVE_ENABLE || id == IDC_HISTORY;
                bool checked = SendMessageW(cd->hdr.hwndFrom, BM_GETCHECK, 0, 0) == BST_CHECKED;
                RECT rect = cd->rc;
                HDC dc = cd->hdc;
                SetDCBrushColor(dc, check ? data->colors.surface : data->colors.input);
                FillRect(dc, &rect, (HBRUSH)GetStockObject(DC_BRUSH));
                if (!check) {
                    SetDCBrushColor(dc, checked || (cd->uItemState & CDIS_FOCUS) ? data->colors.accent : data->colors.border);
                    FrameRect(dc, &rect, (HBRUSH)GetStockObject(DC_BRUSH));
                }
                auto text = controlText(dlg, id);
                if (check) text = (checked ? L"☑  " : L"☐  ") + text;
                SetBkMode(dc, TRANSPARENT); SetTextColor(dc, data->colors.text);
                DrawTextW(dc, text.c_str(), -1, &rect, DT_VCENTER | DT_SINGLELINE | (check ? DT_LEFT : DT_CENTER));
                SetWindowLongPtrW(dlg, DWLP_MSGRESULT, CDRF_SKIPDEFAULT); return TRUE;
            }
        }
    }
    if (msg == WM_COMMAND && LOWORD(w) >= IDC_TAB_SPEECH && LOWORD(w) <= IDC_TAB_LIVE && HIWORD(w) == BN_CLICKED) {
        showPage(dlg, LOWORD(w)); return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDC_ASR_PROVIDER && HIWORD(w) == CBN_SELCHANGE) {
        showPage(dlg, IDC_TAB_SPEECH); return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDC_WRITE_FORMAT && HIWORD(w) == CBN_SELCHANGE) {
        switchWriterFormat(dlg); return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDOK) {
        try { commit(dlg, *reinterpret_cast<DialogData*>(GetWindowLongPtrW(dlg, DWLP_USER))); EndDialog(dlg, IDOK); }
        catch (const std::exception& e) { MessageBoxW(dlg, wide(e.what()).c_str(), L"Paper Voice", MB_ICONWARNING); }
        return TRUE;
    }
    if ((msg == WM_COMMAND && LOWORD(w) == IDCANCEL) || msg == WM_CLOSE) { EndDialog(dlg, IDCANCEL); return TRUE; }
    return FALSE;
}
static bool display(HWND owner, DialogData& d) {
    return DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(d.kind), owner, dialogProc, (LPARAM)&d) == IDOK;
}
bool settingsDialog(HWND owner, Settings& config, const std::filesystem::path& path, bool registered) {
    DialogData d{&config, &path, IDD_SETTINGS, registered}; return display(owner, d);
}
bool wordsDialog(HWND owner, Settings& config, const std::filesystem::path& path) {
    DialogData d{&config, &path, IDD_WORDS}; return display(owner, d);
}
void resultDialog(HWND owner, const Text& note, const Text& result) {
    DialogData d{nullptr, nullptr, IDD_RESULT, false, note, result}; display(owner, d);
}
static bool setText(const Text& text) {
    Text value = crlf(text);
    auto bytes = (value.size() + 1) * sizeof(wchar_t);
    auto mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return false;
    auto data = GlobalLock(mem);
    if (data) {
        memcpy(data, value.c_str(), bytes); GlobalUnlock(mem);
        if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem)) return true;
    }
    GlobalFree(mem); return false;
}
bool copyText(HWND owner, const Text& value) {
    if (!OpenClipboard(owner)) return false;
    bool ok = setText(value); CloseClipboard(); return ok;
}
static UINT clipboardStorageFormat(UINT format) {
    switch (format) {
    case CF_DSPBITMAP: return CF_BITMAP;
    case CF_DSPMETAFILEPICT: return CF_METAFILEPICT;
    case CF_DSPENHMETAFILE: return CF_ENHMETAFILE;
    default: return format;
    }
}
static TYMED clipboardMedium(UINT format) {
    switch (clipboardStorageFormat(format)) {
    case CF_BITMAP: case CF_PALETTE: return TYMED_GDI;
    case CF_METAFILEPICT: return TYMED_MFPICT;
    case CF_ENHMETAFILE: return TYMED_ENHMF;
    default: return TYMED_HGLOBAL;
    }
}
void ClipboardBackup::clear() {
    for (auto& f : formats) {
        if (!f.data) continue;
        STGMEDIUM m{};
        m.tymed = clipboardMedium(f.id);
        m.hGlobal = f.data; ReleaseStgMedium(&m);
    }
    formats.clear(); sequence = 0; restorable = false;
}
bool ClipboardBackup::stage(HWND owner, const Text& text) {
    if (sequence) return false;
    for (int attempt = 0; !OpenClipboard(owner); ++attempt) {
        if (attempt == 4) return false;
        Sleep(15);
    }
    bool ok = true;
    size_t bytes = 0;
    for (UINT fmt = EnumClipboardFormats(0); fmt; fmt = EnumClipboardFormats(fmt)) {
        if (fmt == CF_OWNERDISPLAY || (fmt >= CF_PRIVATEFIRST && fmt <= CF_GDIOBJLAST)) { ok = false; break; }
        HANDLE value = GetClipboardData(fmt);
        // GlobalSize on a GDI handle can terminate the process with STATUS_HEAP_CORRUPTION.
        if (value && clipboardMedium(fmt) == TYMED_HGLOBAL) bytes += GlobalSize(value);
        if (!value || bytes > 16 * 1024 * 1024) { ok = false; break; }
        auto storage = clipboardStorageFormat(fmt);
        HANDLE clone = storage == CF_ENHMETAFILE
            ? CopyEnhMetaFileW(static_cast<HENHMETAFILE>(value), nullptr)
            : OleDuplicateData(value, static_cast<CLIPFORMAT>(storage), 0);
        if (!clone) { ok = false; break; }
        formats.push_back({fmt, clone});
    }
    if (!ok) clear();
    restorable = ok;
    ok = setText(text);
    CloseClipboard();
    if (!ok) { clear(); return false; }
    // Closing publishes Windows' synthesized text formats and advances the sequence.
    sequence = GetClipboardSequenceNumber();
    if (!sequence || GetClipboardOwner() != owner) { clear(); return false; }
    return true;
}
bool ClipboardBackup::paste(HWND owner, const Text& text, Context& target) {
    if (!stage(owner, text)) return false;
    HWND window = GetForegroundWindow();
    if (window != target.window || focusedControl(window) != target.focus) target = capture(window, false, false);
    if (!window || target.sensitive || GetClipboardSequenceNumber() != sequence || GetClipboardOwner() != owner) {
        restore(owner); return false;
    }
    std::vector<INPUT> keys;
    auto key = [&](WORD code, bool up) {
        INPUT input{};
        input.type = INPUT_KEYBOARD; input.ki.wVk = code;
        if (up) input.ki.dwFlags |= KEYEVENTF_KEYUP;
        if (code == VK_RMENU || code == VK_LWIN || code == VK_RWIN) input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        keys.push_back(input);
    };
    std::vector<WORD> held;
    constexpr WORD modifiers[]{VK_LSHIFT, VK_RSHIFT, VK_LMENU, VK_RMENU, VK_LWIN, VK_RWIN};
    for (WORD code : modifiers) {
        if (GetAsyncKeyState(code) & 0x8000) { held.push_back(code); key(code, true); }
    }
    bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    if (!ctrlDown) key(VK_CONTROL, false);
    key('V', false); key('V', true);
    if (!ctrlDown) key(VK_CONTROL, true);
    for (auto it = held.rbegin(); it != held.rend(); ++it) key(*it, false);
    if (SendInput(static_cast<UINT>(keys.size()), keys.data(), sizeof(INPUT)) != keys.size()) { restore(owner); return false; }
    return true;
}
void ClipboardBackup::restore(HWND owner) {
    if (!sequence) return;
    if (!OpenClipboard(owner)) return;
    if (restorable && sequence == GetClipboardSequenceNumber() && GetClipboardOwner() == owner && EmptyClipboard()) {
        for (auto& f : formats) if (SetClipboardData(f.id, f.data)) f.data = nullptr;
    }
    CloseClipboard();
    clear();
}
}
