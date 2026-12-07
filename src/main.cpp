#include "audio.h"
#include "live.h"
#include "ui.h"
#include "resource.h"
#include "shortcut.h"
#include "history.h"
#include <commdlg.h>
#include <commctrl.h>
#include <fstream>
#include <shellapi.h>
#include <winrt/base.h>
#include <chrono>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

using namespace std::chrono_literals;
namespace pv {
enum : UINT { TrayEvent = WM_APP + 1, Dispatch, OpenSettings };
enum : UINT_PTR { WaveTimer = 1, HideTimer, ClipboardTimer, MaxDuration };
enum Menu { SettingsItem = 10, DictionaryItem, LatestItem, ExportItem, ClearItem, CancelItem, QuitItem };
enum class Phase { idle, recording, transcribing, rewriting, inserting };
struct WorkerApartment {
    WorkerApartment() { winrt::init_apartment(winrt::apartment_type::multi_threaded); }
    ~WorkerApartment() { winrt::uninit_apartment(); }
};

using Action = std::function<void()>;
#ifdef PV_DESKTOP_FIXTURE
constexpr const wchar_t* trayClass = L"PaperVoice.Fixture.Tray";
constexpr const wchar_t* mutexName = L"Local\\PaperVoice.Fixture.SingleInstance";
#else
constexpr const wchar_t* trayClass = L"PaperVoice.Tray";
constexpr const wchar_t* mutexName = L"Local\\PaperVoice.Dictation.SingleInstance";
#endif
static void post(HWND hwnd, Action action) {
    auto call = std::make_unique<Action>(std::move(action));
    if (PostMessageW(hwnd, Dispatch, 0, reinterpret_cast<LPARAM>(call.get()))) call.release();
}
// No result means the control needs the application's regular paste command.
static std::optional<bool> replaceNative(HWND focus, const Text& value) {
    wchar_t type[64]{};
    if (!focus || !GetClassNameW(focus, type, 64) || _wcsicmp(type, L"Edit") != 0) return {};
    const auto style = GetWindowLongPtrW(focus, GWL_STYLE);
    if (style & (ES_READONLY | ES_PASSWORD)) return false;
    Text text;
    for (auto ch : normalizeLines(value)) {
        if (ch == L'\n') { if (!(style & ES_MULTILINE)) { text += L' '; continue; } text += L'\r'; }
        text += ch;
    }
    DWORD_PTR result{};
    DWORD start{}, end{};
    constexpr auto flags = SMTO_ABORTIFHUNG | SMTO_BLOCK;
    bool selectionKnown = SendMessageTimeoutW(focus, EM_GETSEL, (WPARAM)&start, (LPARAM)&end, flags, 450, &result) != 0;
    if (!SendMessageTimeoutW(focus, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(text.c_str()), flags, 450, &result))
        return GetLastError() == ERROR_ACCESS_DENIED ? std::optional<bool>{} : false;
    DWORD caret{}, anchor{};
    if (selectionKnown && SendMessageTimeoutW(focus, EM_GETSEL, (WPARAM)&anchor, (LPARAM)&caret, flags, 450, &result)) {
        if (anchor == start && caret == end) return {};  // A subclass may only handle Ctrl+V.
        return anchor == caret && caret == start + text.size();
    }
    return true;
}
static Text timestamp() {
    SYSTEMTIME st{}; GetLocalTime(&st);
    auto two = [](int n) { return (n < 10 ? L"0" : L"") + std::to_wstring(n); };
    return std::to_wstring(st.wYear) + L"-" + two(st.wMonth) + L"-" + two(st.wDay) + L" " +
        two(st.wHour) + L":" + two(st.wMinute) + L":" + two(st.wSecond);
}
static Text fileStamp() {
    Text s = timestamp();
    for (auto& c : s) if (c == L' ' || c == L':') c = L'-';
    return s;
}
static void logEvent(const Settings& config, const std::filesystem::path& file, const HistoryEvent& event) {
    if (!config.history) return;
    try { appendRecord(file, event); } catch (...) { /* 记录失败不影响听写 */ }
}
static Text recordsJson(const std::vector<Text>& records) {
    Text json = L"[\n";
    for (size_t i = 0; i < records.size(); ++i) {
        json += L"  " + records[i];
        if (i + 1 < records.size()) json += L",";
        json += L"\n";
    }
    return json + L"]\n";
}
class App {
public:
    HWND hwnd{};
    Overlay hud;
    Settings settings;
    std::filesystem::path path;
    Phase phase = Phase::idle;
    bool dialog = false, hotkeyActive = false, menuOpen = false, escape = false, plain = false;
    std::atomic<unsigned> generation{0};
    Text latest, latestNote = L"还没有听写结果。";
    NOTIFYICONDATAW icon{sizeof(icon)};
    Recorder recorder;
    RightChord chord;
    ClipboardBackup clipboard;
    std::shared_future<Context> origin;
    std::shared_ptr<LiveTranscription> live;
    std::mutex recentGate;
    std::map<Text, Words> recent;  // app → 本次运行中最近写入的文字，只在内存里，退出即清空
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    void tray() {
        icon.hWnd = hwnd; icon.uID = 1; icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        icon.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_PAPER));
        icon.uCallbackMessage = TrayEvent;
        auto tip = Text(L"Paper Voice · ") + hotkeyNames[settings.hotkey];
        wcscpy_s(icon.szTip, tip.c_str()); Shell_NotifyIconW(NIM_ADD, &icon);
    }
    void notice(const Text& title, const Text& body, int ms = 3000, HudMode mode = HudMode::status) {
        KillTimer(hwnd, HideTimer); hud.show(title, mode);
        auto tip = title + L" · " + body;
        wcsncpy_s(icon.szTip, tip.c_str(), _TRUNCATE); Shell_NotifyIconW(NIM_MODIFY, &icon);
        if (ms) SetTimer(hwnd, HideTimer, ms, nullptr);
    }
    void idle() {
        if (live) { live->cancel(); live.reset(); }
        if (phase == Phase::recording) { try { recorder.stop(); } catch (...) {} }
        origin = {};
        phase = Phase::idle;
        if (escape) UnregisterHotKey(hwnd, EscapeHotkey);
        escape = false;
        KillTimer(hwnd, WaveTimer); KillTimer(hwnd, MaxDuration);
    }
    void cancel() {
        ++generation;
        idle(); notice(L"已取消", L"可以再次按快捷键开始");
    }
    void edit(int kind) {
        if (dialog) return;
        if (phase != Phase::idle) { notice(L"正在听写", L"请先结束录音或从托盘取消本次听写"); return; }
        ++generation; dialog = true; hud.hide();
        SetForegroundWindow(hwnd);
        if (kind == SettingsItem) {
            if (settingsDialog(hwnd, settings, path, hotkeyActive)) {
                chord = {};
                hotkeyActive = true;
                auto tip = Text(L"Paper Voice · ") + hotkeyNames[settings.hotkey];
                wcscpy_s(icon.szTip, tip.c_str()); Shell_NotifyIconW(NIM_MODIFY, &icon);
                notice(L"可以听写", Text(L"在输入框按 ") + hotkeyNames[settings.hotkey]);
            }
        } else if (kind == DictionaryItem) wordsDialog(hwnd, settings, path);
        else if (kind == ExportItem) exportHistory();
        else if (kind == ClearItem) clearHistory();
        else resultDialog(hwnd, latestNote, latest);
        dialog = false;
    }
    void menu() {
        if (dialog) { auto popup = GetLastActivePopup(hwnd); SetForegroundWindow(popup); return; }
        HMENU m = CreatePopupMenu(); const auto flags = phase == Phase::idle ? MF_STRING : MF_STRING | MF_GRAYED;
        AppendMenuW(m, flags, SettingsItem, L"听写设置…");
        AppendMenuW(m, flags, DictionaryItem, L"个人词典…");
        AppendMenuW(m, flags, LatestItem, L"最近一次听写…");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, flags, ExportItem, L"导出听写记录…");
        AppendMenuW(m, flags, ClearItem, L"清空听写记录…");
        if (phase != Phase::idle) AppendMenuW(m, MF_STRING, CancelItem, L"取消本次听写");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr); AppendMenuW(m, MF_STRING, QuitItem, L"退出 Paper Voice");
        POINT p{}; GetCursorPos(&p); SetForegroundWindow(hwnd);
        menuOpen = true;
        int id = TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, hwnd, nullptr);
        menuOpen = false;
        DestroyMenu(m); PostMessageW(hwnd, WM_NULL, 0, 0);
        if (id) PostMessageW(hwnd, WM_COMMAND, id, 0);
    }
    void start() {
        if (!std::filesystem::exists(path)) { edit(SettingsItem); return; }
        HWND target = GetForegroundWindow();
        DWORD pid{}; GetWindowThreadProcessId(target, &pid);
        if (!target || pid == GetCurrentProcessId()) { notice(L"选择位置", L"点击目标输入框，再按录音快捷键"); return; }
        ++generation;
        if (settings.live) live = std::make_shared<LiveTranscription>();
        Recorder::Samples onSamples;
        if (live) onSamples = [stream = live](auto samples) { stream->append(samples); };
        recorder.start(std::move(onSamples));
        phase = Phase::recording;
        // A hotkey consumes ESC, so the foreground app never sees the press that cancels.
        escape = RegisterHotKey(hwnd, EscapeHotkey, MOD_NOREPEAT, VK_ESCAPE) != FALSE;
        std::promise<Context> identity;
        origin = identity.get_future().share();
        std::thread([target, identity = std::move(identity), stream = live, endpoint = settings.liveEndpoint(), model = settings.liveModel()]() mutable {
            try {
                WorkerApartment apartment;
                // Only identify the control and its password flag. Text and titles are read on stop.
                auto field = capture(target, false, false);
                identity.set_value(field);
                if (stream) {
                    if (field.hasElement && !field.sensitive && !field.readOnly) stream->run(endpoint, model);
                    else stream->cancel();
                }
            } catch (...) { if (stream) stream->cancel(); }
        }).detach();
        KillTimer(hwnd, HideTimer);
        hud.show(L"录音中", HudMode::recording);
        SetTimer(hwnd, WaveTimer, 50, nullptr); SetTimer(hwnd, MaxDuration, 300000, nullptr);
    }
    void finish() {
        HWND dest = GetForegroundWindow();
        KillTimer(hwnd, WaveTimer); KillTimer(hwnd, MaxDuration);
        auto samples = recorder.stop();
        phase = Phase::transcribing;
        bool skipRewrite = plain;
        notice(L"转录中", live ? settings.liveModel() : settings.speechName(), 0, HudMode::busy);
        auto id = generation.load();
        std::thread([this, window = hwnd, dest, id, skipRewrite, config = settings, identity = origin, stream = live, pcm = std::move(samples)]() mutable {
            Text draft;
            Text source;
            Text recordId;
            Context first;
            try {
                WorkerApartment apartment;
                auto original = identity.get();
                if (generation != id) return;
                bool originalWindow = dest && dest == original.window;
                first = capture(dest, originalWindow, originalWindow && config.windows);
                if (original.sensitive || first.sensitive) throw Error(L"密码输入框已跳过，本次听写已取消。");
                if (!sameTarget(original, first)) first = {};
                const size_t keep = config.recentCount;
                bool remember = keep && config.context && !first.sensitive && !first.app.empty();
                if (remember) {
                    std::lock_guard lock(recentGate);
                    const auto& list = recent[first.app];
                    first.recent.assign(list.end() - std::min(list.size(), keep), list.end());
                }
                if (generation != id) return;
                if (pcm.size() < 1600) throw Error(L"录音太短，请再说一次。");
                recordId = timestamp() + L"-" + std::to_wstring(id);
                if (stream) draft = stream->finish();
                if (stream) source = draft.empty() ? L"实时转录已回退至 " + config.speechName() + L"。" :
                    L"实时转录模型为 " + config.liveModel() + L"。";
                if (generation != id) return;
                if (draft.empty()) draft = transcribe(config, pcm);
                std::vector<short>().swap(pcm);
                if (generation != id) return;
                if (!skipRewrite) post(window, [this, id, model = config.llm] {
                    if (generation == id) { phase = Phase::rewriting; notice(L"重写中", model, 0, HudMode::busy); }
                });
                Text final = skipRewrite ? draft : rewrite(config, draft, first);
                if (generation != id) return;
                if (remember && !final.empty()) {
                    std::lock_guard lock(recentGate);
                    auto& list = recent[first.app];
                    list.push_back(final);
                    if (list.size() > keep) list.erase(list.begin(), list.end() - keep);
                }
                HistoryEvent event;
                event.id = recordId; event.type = L"dictation"; event.at = timestamp();
                event.status = final.empty() ? L"empty" : L"ok";
                event.asr = config.speechName(); event.effort = config.effort;
                if (!skipRewrite) event.llm = config.llm;
                event.live = config.live; event.liveModel = config.liveModel();
                event.source = source; event.draft = draft; event.written = final;
                event.dictionary = config.words;
                if (!first.sensitive && config.context) { event.app = first.app; event.windowTitle = first.title; }
                if (!first.sensitive && config.windows) event.visibleWindows = first.windows;
                logEvent(config, historyPath(path), event);
                if (final.empty()) {  // the dictation was only filler, so nothing is inserted
                    post(window, [this, id] { if (generation == id) { idle(); notice(L"无需写入", L"整段只有语气词或口误", 3000); } });
                    return;
                }
                post(window, [this, id] { if (generation == id) { phase = Phase::inserting; notice(L"正在写入", L"正在写入当前输入位置", 0); } });
                Context now = capture(GetForegroundWindow(), true, false);
                post(window, [this, id, now = std::move(now), final = std::move(final), source = std::move(source), recordId]() mutable {
                    if (generation == id) insert(id, now, final, source, recordId);
                });
            } catch (const std::exception& e) {
                auto error = wide(e.what());
                if (config.history && !draft.empty()) {
                    HistoryEvent event;
                    event.id = recordId.empty() ? timestamp() + L"-" + std::to_wstring(id) : recordId;
                    event.type = L"dictation"; event.at = timestamp(); event.status = L"rewrite_failed";
                    event.asr = config.speechName(); event.llm = config.llm; event.effort = config.effort;
                    event.live = config.live; event.liveModel = config.liveModel();
                    event.source = source; event.draft = draft; event.error = error;
                    logEvent(config, historyPath(path), event);
                }
                post(window, [this, id, draft = std::move(draft), source = std::move(source), error] {
                    if (generation != id) return;
                    idle();
                    if (!draft.empty()) { latest = draft; latestNote = source + L"重写未完成，以下为转录原稿。 " + error; }
                    else { latestNote = error + (latest.empty() ? L"" : L" 下方是上一次保留的文字。"); }
                    notice(draft.empty() ? L"听写失败" : L"已留原稿", error, 7000);
                });
            }
        }).detach();
        origin = {};
    }
    void keepText(const Text& source) {
        latestNote = L"未能自动写入。可在此复制听写结果。" + source;
        notice(L"已留文字", L"未能写入 · 托盘 → 最近一次听写", 5500);
    }
    void exportHistory() {
        try {
            auto records = readRecords(historyPath(path));
            if (records.empty()) { notice(L"已完成", L"还没有听写记录，先在「偏好」页开启记录", 4000); return; }
            wchar_t target[MAX_PATH]{};
            auto name = L"paper-voice-history-" + fileStamp() + L".json";
            wcscpy_s(target, name.c_str());
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = L"JSON 文件\0*.json\0所有文件\0*.*\0";
            ofn.lpstrFile = target; ofn.nMaxFile = MAX_PATH;
            ofn.lpstrDefExt = L"json";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (!GetSaveFileNameW(&ofn)) return;
            std::ofstream out(target, std::ios::binary | std::ios::trunc);
            out << utf8(recordsJson(records));
            out.close();
            if (!out) throw Error(L"无法写入导出文件，请检查目标位置是否可写。");
            notice(L"已完成", Text(L"已导出 ") + std::to_wstring(records.size()) + L" 条听写记录：" + target, 5000);
        } catch (const std::exception& e) {
            notice(L"操作失败", wide(e.what()), 5000);
        }
    }
    void clearHistory() {
        try {
            auto file = historyPath(path);
            auto count = readRecords(file).size();
            if (!count) { notice(L"已完成", L"听写记录已经是空的", 3000); return; }
            auto prompt = Text(L"确定清空全部 ") + std::to_wstring(count) + L" 条听写记录吗？此操作不可撤销。";
            if (MessageBoxW(hwnd, prompt.c_str(), L"Paper Voice", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
            clearRecords(file);
            notice(L"已完成", L"听写记录已清空", 3000);
        } catch (const std::exception& e) {
            notice(L"操作失败", wide(e.what()), 5000);
        }
    }
    void insert(unsigned id, Context& now, const Text& final, const Text& source, const Text& recordId) {
        latest = final;
        idle();
        HWND window = GetForegroundWindow();
        HWND focus = focusedControl(window);
        if (now.window != window || now.focus != focus) now = capture(window, false, false);
        window = GetForegroundWindow();
        focus = focusedControl(window);
        if (!window || (now.window == window && now.focus == focus && now.sensitive)) { keepText(source); return; }
        auto native = replaceNative(focus, final);
        bool done = native.value_or(false);
        if (!native.has_value()) {
            clipboard.restore(hwnd);
            done = clipboard.paste(hwnd, final, now);
            if (clipboard.sequence) SetTimer(hwnd, ClipboardTimer, 900, nullptr);
        }
        if (!done) { keepText(source); return; }
        latestNote = (native.has_value() ? L"已写入当前输入框。" : L"已向当前窗口发送粘贴。") + source;
        notice(L"已完成", latestNote, 650);
        if (!native.has_value() && (now.readOnly || (now.readable && now.complete && now.selection != normalizeLines(final)))) {
            // SendInput acknowledges delivery of the shortcut, not acceptance by the editor.
            std::thread([this, id, now, source] {
                try {
                    WorkerApartment apartment;
                    for (int i = 0; i < 4; ++i) {
                        std::this_thread::sleep_for(250ms);
                        if (generation != id) return;
                        auto after = capture(now.window, true, false);
                        if (!sameTarget(now, after) || now.readOnly != after.readOnly ||
                            now.readable != after.readable || now.complete != after.complete || now.field != after.field) return;
                    }
                    post(hwnd, [this, id, source] { if (generation == id) keepText(source); });
                } catch (...) { /* The target may disappear before it can be read back. */ }
            }).detach();
        }
        if (settings.delay && now.complete && now.readable)
            watchEdits(id, now, normalizeLines(final), recordId);
    }
    void watchEdits(unsigned id, Context before, Text inserted, Text recordId) {
        auto stamp = std::chrono::steady_clock::now();
        std::thread([this, window = hwnd, id, stamp, config = settings, before = std::move(before), inserted = std::move(inserted), recordId = std::move(recordId)] {
            try {
                WorkerApartment apartment;
                std::optional<Span> span;
                for (int i = 0; i < 4 && !span; ++i) {
                    std::this_thread::sleep_for(100ms);
                    if (generation != id) return;
                    auto baseline = capture(before.window, true, false);
                    if (!sameTarget(before, baseline) || !baseline.complete) return;
                    span = insertedSpan(before.field, baseline.field, inserted);
                }
                if (!span) return;
                std::this_thread::sleep_until(stamp + std::chrono::seconds(config.delay));
                if (generation != id) return;
                auto after = capture(before.window, true, false);
                if (!sameTarget(before, after) || !after.complete) return;
                auto corrected = correctedSpan(*span, after.field);
                if (!corrected || generation != id) return;
                HistoryEvent event;
                event.id = recordId; event.type = L"correction"; event.at = timestamp();
                event.written = span->inserted; event.corrected = *corrected;
                logEvent(config, historyPath(path), event);
                auto words = learn(config, span->inserted, *corrected);
                if (words.empty()) return;
                post(window, [this, id, words = std::move(words)] {
                    if (id != generation || dialog) return;
                    auto updated = settings;
                    Words added;
                    for (const auto& word : words) if (addWord(updated.words, word)) added.push_back(word);
                    if (added.empty()) return;
                    save(updated, path); settings = std::move(updated);
                    notice(L"已存词条", join(added, L"、"), 2500);
                });
            } catch (const std::exception& e) {
                post(window, [this, id, error = wide(e.what())] {
                    if (generation == id) { latestNote += L" 词典学习失败：" + error; }
                });
            }
        }).detach();
    }
    LRESULT handle(UINT msg, WPARAM w, LPARAM l) {
        if (msg == taskbarCreated) { tray(); return 0; }
        switch (msg) {
        case HudAction:
            if (phase == Phase::recording) {
                if (w == static_cast<WPARAM>(HudButton::cancel)) cancel();
                if (w == static_cast<WPARAM>(HudButton::confirm)) finish();
            }
            return 0;
        case WM_INPUT: {
            RAWINPUT input{};
            UINT length = sizeof(input);
            if (GetRawInputData((HRAWINPUT)l, RID_INPUT, &input, &length, sizeof(RAWINPUTHEADER)) != UINT(-1)
                && input.header.dwType == RIM_TYPEKEYBOARD) {
                auto& k = input.data.keyboard;
                // ESC passively cancels an active dictation. A dialog or the tray
                // menu handles its own ESC, so leave those presses alone.
                // Only a fallback when the ESC hotkey could not be registered.
                if (!(k.Flags & RI_KEY_BREAK) && k.VKey == VK_ESCAPE && !escape && !dialog && !menuOpen && phase != Phase::idle)
                    cancel();
                if (settings.hotkey == 0) {
                    bool extra = false;
                    if (k.VKey == VK_CONTROL || k.VKey == VK_SHIFT || k.VKey == VK_RCONTROL || k.VKey == VK_RSHIFT)
                        extra = ((GetAsyncKeyState(VK_LCONTROL) | GetAsyncKeyState(VK_MENU) |
                            GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0;
                    if (chord.input(k.VKey, k.MakeCode, k.Flags, extra) && !dialog) PostMessageW(hwnd, WM_HOTKEY, 1, chord.plain);
                }
            }
            return DefWindowProcW(hwnd, msg, w, l);
        }
        case WM_COMMAND:
            switch (LOWORD(w)) {
            case QuitItem: DestroyWindow(hwnd); break;
            case CancelItem: if (phase != Phase::idle) cancel(); break;
            case SettingsItem: case DictionaryItem: case LatestItem: case ExportItem: case ClearItem: edit(LOWORD(w)); break;
            }
            return 0;
        case WM_HOTKEY: {
            if (w == EscapeHotkey) {
                // The tray menu still closes on ESC while the swallowing hotkey is held.
                if (menuOpen) EndMenu();
                else if (phase != Phase::idle) cancel();
                return 0;
            }
            if (dialog) return 0;
            // Left Shift + hotkey writes the raw transcript. Ctrl+Shift hotkeys need both Shifts held.
            bool shifted = settings.hotkey == 0 ? l != 0 : (GetAsyncKeyState(VK_LSHIFT) & 0x8000) &&
                (settings.hotkey == 3 || (GetAsyncKeyState(VK_RSHIFT) & 0x8000));
            if (phase == Phase::recording) { plain = plain || shifted; finish(); }
            else if (phase == Phase::idle) { plain = shifted; start(); }
            return 0;
        }
        case WM_TIMER:
            if (w == WaveTimer && phase == Phase::recording) {
                hud.tick(recorder.level.load());
                if (live) hud.preview(live->preview());
            }
            if (w == HideTimer) { KillTimer(hwnd, HideTimer); hud.hide(); }
            if (w == MaxDuration && phase == Phase::recording) finish();
            if (w == ClipboardTimer) { clipboard.restore(hwnd); if (!clipboard.sequence) KillTimer(hwnd, ClipboardTimer); }
            return 0;
        case OpenSettings: edit(SettingsItem); return 0;
        case Dispatch: {
            std::unique_ptr<Action> call(reinterpret_cast<Action*>(l)); (*call)(); return 0;
        }
        case TrayEvent:
            if (l == WM_RBUTTONUP || l == WM_CONTEXTMENU) menu();
            else if (l == WM_LBUTTONDBLCLK) edit(SettingsItem);
            return 0;
        case WM_ENDSESSION:
            if (w) { ++generation; idle(); clipboard.restore(hwnd); }
            return 0;
        case WM_DESTROY:
            ++generation; idle(); clipboard.restore(hwnd); unregisterShortcut(hwnd, settings.hotkey);
            Shell_NotifyIconW(NIM_DELETE, &icon); PostQuitMessage(0); return 0;
        }
        return DefWindowProcW(hwnd, msg, w, l);
    }
    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_NCCREATE) {
            auto app = reinterpret_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            app->hwnd = hwnd; SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)app);
        }
        auto app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!app) return DefWindowProcW(hwnd, msg, w, l);
        try {
            return app->handle(msg,w,l);
        } catch (const std::exception& e) {
            app->idle(); app->latestNote = wide(e.what());
            app->notice(L"操作失败", app->latestNote, 6000); return 0;
        }
    }
};
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR args, int) {
    using namespace pv;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE lock = CreateMutexW(nullptr, FALSE, mutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(trayClass, nullptr)) {
            DWORD pid{}; GetWindowThreadProcessId(existing, &pid); AllowSetForegroundWindow(pid);
            PostMessageW(existing, OpenSettings, 0, 0);
        }
        CloseHandle(lock); return 0;
    }
    if (FAILED(OleInitialize(nullptr))) return 1;
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES}; InitCommonControlsEx(&controls);
    // App lives until process exit; asynchronous network calls only post results to its window.
    auto app = new App;
    try {
        app->path = configPath(); app->settings = load(app->path);
        WNDCLASSW wc{}; wc.hInstance = instance; wc.lpfnWndProc = App::proc; wc.lpszClassName = trayClass;
        RegisterClassW(&wc); CreateWindowW(wc.lpszClassName, L"Paper Voice", WS_POPUP, 0,0,0,0,nullptr,nullptr,instance,app);
        if (!app->hwnd) throw Error(L"无法创建托盘窗口。");
        app->hud.init(instance, app->hwnd); app->tray();
        app->hotkeyActive = registerShortcut(app->hwnd, app->settings.hotkey);
        if (!app->hotkeyActive)
            MessageBoxW(nullptr,L"录音快捷键已被其他程序占用。请在设置中更换。",L"Paper Voice",MB_ICONWARNING);
        if (!app->hotkeyActive || (!std::filesystem::exists(app->path) && Text(args) != L"--tray") || Text(args) == L"--settings")
            PostMessageW(app->hwnd, OpenSettings, 0, 0);
        MSG msg{};
        while (GetMessageW(&msg,nullptr,0,0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    } catch (const std::exception& e) {
        MessageBoxW(nullptr,wide(e.what()).c_str(),L"Paper Voice · 启动失败",MB_ICONERROR);
        CloseHandle(lock); return 1;
    }
    CloseHandle(lock); OleUninitialize();
    return 0;
}
