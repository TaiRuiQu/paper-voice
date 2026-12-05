#include "core.h"
#include <dwmapi.h>
#include <ole2.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <algorithm>

namespace pv {
using Microsoft::WRL::ComPtr;
static Text title(HWND hwnd) {
    wchar_t text[257]{};
    GetWindowTextW(hwnd, text, ARRAYSIZE(text));
    return text;
}
// System software: anything whose executable lives under %SystemRoot% (Explorer/Program Manager,
// Settings, input host, ApplicationFrameHost, console hosts …). Unknown processes count as system.
static bool systemProcess(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return true;
    wchar_t path[1024]{}, root[MAX_PATH]{};
    DWORD count = ARRAYSIZE(path);
    bool named = QueryFullProcessImageNameW(process, 0, path, &count) != FALSE;
    CloseHandle(process);
    UINT length = GetWindowsDirectoryW(root, ARRAYSIZE(root));
    if (!named || !length || length >= ARRAYSIZE(root)) return true;
    Text folder = Text(root) + (root[length - 1] == L'\\' ? L"" : L"\\");
    return count >= folder.size() && CompareStringOrdinal(path, static_cast<int>(folder.size()), folder.c_str(), -1, TRUE) == CSTR_EQUAL;
}
static BOOL CALLBACK collectTitle(HWND hwnd, LPARAM data) {
    if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) || (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
    // Suspended UWP and virtual-desktop windows report visible but are cloaked by DWM.
    DWORD cloaked{};
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
    DWORD pid{}; GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId() || systemProcess(pid)) return TRUE;
    auto& words = *reinterpret_cast<Words*>(data);
    auto text = title(hwnd);
    if (!text.empty()) words.push_back(text);
    return words.size() < 16;
}
static Text rangeText(IUIAutomationTextRange* range, int count, bool* complete = nullptr) {
    BSTR value{};
    if (!range || FAILED(range->GetText(count, &value)) || !value) return {};
    Text text(value, SysStringLen(value)); SysFreeString(value);
    if (complete) *complete = text.size() < static_cast<size_t>(count);
    return normalizeLines(std::move(text));
}
static void readText(IUIAutomationElement* el, Context& c, bool read) {
    ComPtr<IUIAutomationValuePattern> value;
    el->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&value));
    if (value) {
        BOOL ro{};
        if (SUCCEEDED(value->get_CurrentIsReadOnly(&ro)) && ro) c.readOnly = true;
    }
    ComPtr<IUIAutomationTextPattern> pattern;
    el->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&pattern));
    if (!read || c.readOnly) return;
    ComPtr<IUIAutomationTextRange> doc, selection;
    if (pattern && SUCCEEDED(pattern->get_DocumentRange(&doc)) && doc) {
        ComPtr<IUIAutomationTextRangeArray> selected;
        if (SUCCEEDED(pattern->GetSelection(&selected)) && selected) {
            int n{}; selected->get_Length(&n);
            if (n == 1) selected->GetElement(0, &selection);
        }
        if (selection) c.selection = rangeText(selection.Get(), 2048);
        c.field = rangeText(doc.Get(), 8193, &c.complete);
        if (selection) {
            ComPtr<IUIAutomationTextRange> prefix;
            if (SUCCEEDED(doc->Clone(&prefix)) && SUCCEEDED(prefix->MoveEndpointByRange(TextPatternRangeEndpoint_End,
                    selection.Get(), TextPatternRangeEndpoint_Start))) {
                auto preceding = rangeText(prefix.Get(), 8193);
                if (preceding.size() < 8193) c.caret = static_cast<int>(preceding.size());
            }
            if (!c.complete) {
                int moved{};
                selection->MoveEndpointByUnit(TextPatternRangeEndpoint_Start, TextUnit_Character, -1200, &moved);
                selection->MoveEndpointByUnit(TextPatternRangeEndpoint_End, TextUnit_Character, 1200, &moved);
                c.field = rangeText(selection.Get(), 3000);
            }
        }
        c.readable = true;
    } else if (value) {
        BSTR raw{};
        if (SUCCEEDED(value->get_CurrentValue(&raw))) {
            const auto len = SysStringLen(raw);
            c.field = raw ? normalizeLines(Text(raw, std::min<UINT>(len, 8192))) : L"";
            c.readable = true; c.complete = len <= 8192;
        }
        SysFreeString(raw);
    }
}
static bool readNativeEdit(Context& c, bool readField) {
    wchar_t cls[32]{};
    if (!c.focus || !GetClassNameW(c.focus, cls, 32) || _wcsicmp(cls, L"Edit")) return false;
    LONG_PTR style = GetWindowLongPtrW(c.focus, GWL_STYLE);
    c.hasElement = true; c.sensitive = (style & ES_PASSWORD) != 0; c.readOnly = (style & ES_READONLY) != 0;
    if (c.sensitive || !readField) return true;
    constexpr size_t capacity = 8193;
    std::vector<wchar_t> text(capacity);
    DWORD_PTR size{}, copied{}, result{};
    const auto flags = SMTO_BLOCK | SMTO_ABORTIFHUNG;
    if (!SendMessageTimeoutW(c.focus, WM_GETTEXTLENGTH, 0, 0, flags, 350, &size) ||
        !SendMessageTimeoutW(c.focus, WM_GETTEXT, capacity, (LPARAM)text.data(), flags, 350, &copied)) return true;
    Text original(text.data(), std::min<size_t>(copied, capacity - 1));
    c.readable = true; c.complete = size < capacity;
    c.field = normalizeLines(original);
    DWORD first{}, last{};
    if (SendMessageTimeoutW(c.focus, EM_GETSEL, (WPARAM)&first, (LPARAM)&last, flags, 350, &result)) {
        if (first <= original.size()) c.caret = static_cast<int>(normalizeLines(original.substr(0, first)).size());
        if (first <= last && last <= original.size()) c.selection = normalizeLines(original.substr(first, last - first));
    }
    return true;
}
static void readAccessible(Context& c, bool readField) {
    ComPtr<IUIAutomation> automation;
    HRESULT hr = CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation));
    if (FAILED(hr)) return;
    ComPtr<IUIAutomation2> options;
    if (SUCCEEDED(automation.As(&options))) {
        options->put_ConnectionTimeout(1200); options->put_TransactionTimeout(1200);
    }
    ComPtr<IUIAutomationElement> el;
    if (FAILED(automation->GetFocusedElement(&el)) || !el) return;
    int process{};
    if (FAILED(el->get_CurrentProcessId(&process))) return;
    // Browser accessibility providers can live in a different process. Check the
    // actual foreground HWND again and bind subsequent reads to the runtime ID.
    if (GetForegroundWindow() != c.window) return;
    SAFEARRAY* ids{};
    if (SUCCEEDED(el->GetRuntimeId(&ids)) && ids) {
        LONG first{}, last{};
        SafeArrayGetLBound(ids, 1, &first); SafeArrayGetUBound(ids, 1, &last);
        for (LONG i = first; i <= last; ++i) {
            int id{};
            if (SUCCEEDED(SafeArrayGetElement(ids, &i, &id))) c.runtimeId.push_back(id);
        }
        SafeArrayDestroy(ids);
    }
    BOOL password = TRUE;
    c.sensitive = FAILED(el->get_CurrentIsPassword(&password)) || password;
    if (c.sensitive) return;
    c.hasElement = true;
    CONTROLTYPEID type{}; el->get_CurrentControlType(&type);
    if (type == UIA_EditControlTypeId || type == UIA_DocumentControlTypeId || type == UIA_ComboBoxControlTypeId)
        readText(el.Get(), c, readField);
    else if (type == UIA_ButtonControlTypeId || type == UIA_MenuItemControlTypeId || type == UIA_HyperlinkControlTypeId)
        c.readOnly = true;
}
HWND focusedControl(HWND window) {
    GUITHREADINFO info{sizeof(info)};
    return window && GetGUIThreadInfo(GetWindowThreadProcessId(window, nullptr), &info) ? info.hwndFocus : nullptr;
}
Context capture(HWND expected, bool readField, bool windowList) {
    Context c;
    c.window = GetForegroundWindow();
    if (!c.window || c.window != expected) return c;
    DWORD tid = GetWindowThreadProcessId(c.window, &c.pid);
    GUITHREADINFO info{sizeof(info)};
    if (GetGUIThreadInfo(tid, &info)) c.focus = info.hwndFocus;
    if (!readNativeEdit(c, readField)) readAccessible(c, readField);
    if (c.sensitive || !c.hasElement) return c;
    if (readField) {
        c.title = title(expected);
        HANDLE processHandle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, c.pid);
        if (processHandle) {
            wchar_t path[1024]{}; DWORD count = ARRAYSIZE(path);
            if (QueryFullProcessImageNameW(processHandle, 0, path, &count)) c.app = std::filesystem::path(path).filename().wstring();
            CloseHandle(processHandle);
        }
    }
    if (windowList) EnumWindows(collectTitle, reinterpret_cast<LPARAM>(&c.windows));
    if (GetForegroundWindow() != expected || !GetGUIThreadInfo(tid, &info) || c.focus != info.hwndFocus) return {};
    return c;
}
bool sameTarget(const Context& a, const Context& b) {
    if (!a.window || a.window != b.window || !a.pid || a.pid != b.pid || a.focus != b.focus ||
        a.sensitive || b.sensitive || !a.hasElement || !b.hasElement) return false;
    if (!a.runtimeId.empty() || !b.runtimeId.empty()) return !a.runtimeId.empty() && a.runtimeId == b.runtimeId;
    return a.focus && a.focus != a.window;
}
}
