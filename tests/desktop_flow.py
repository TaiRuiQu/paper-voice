"""Opt-in integration test. Uses its own visible native Edit fields during the run."""
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, HTTPServer


class Service(BaseHTTPRequestHandler):
    calls = []
    contexts = []
    audio_release = threading.Event()
    release = threading.Event()
    fail_rewrite = False

    def log_message(self, *args):
        pass

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        status = 200
        if self.path.endswith("/audio/transcriptions"):
            self.calls.append("asr")
            self.audio_release.wait(5)
            response = {"text": "换到欧朋。"}
        else:
            data = json.loads(json.loads(body)["messages"][1]["content"])
            if "corrected" in data:
                assert data["corrected"] == "换到 OpenRouter。"
                self.calls.append("learn")
                content = '["OpenRouter"]'
            else:
                self.calls.append("rewrite")
                self.contexts.append(data)
                self.release.wait(5)
                content = "换到欧朋"  # a single-sentence reply, as the model returns for a short field
                if self.fail_rewrite:
                    status = 503
            response = {"choices": [{"message": {"content": content}}]}
        self.send_response(status)
        self.end_headers()
        self.wfile.write(json.dumps(response).encode())


u = c.WinDLL("user32", use_last_error=True)


def api(name, result, *args):
    fn = getattr(u, name)
    fn.argtypes, fn.restype = args, result
    return fn


create = api("CreateWindowExW", w.HWND, w.DWORD, w.LPCWSTR, w.LPCWSTR, w.DWORD, c.c_int, c.c_int,
             c.c_int, c.c_int, w.HWND, w.HMENU, w.HINSTANCE, w.LPVOID)
find = api("FindWindowW", w.HWND, w.LPCWSTR, w.LPCWSTR)
send = api("SendMessageW", c.c_ssize_t, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
post = api("PostMessageW", w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
focus = api("SetFocus", w.HWND, w.HWND)
activate = api("SetForegroundWindow", w.BOOL, w.HWND)
foreground = api("GetForegroundWindow", w.HWND)
window_thread = api("GetWindowThreadProcessId", w.DWORD, w.HWND, c.POINTER(w.DWORD))
attach = api("AttachThreadInput", w.BOOL, w.DWORD, w.DWORD, w.BOOL)
get_text = api("GetWindowTextW", c.c_int, w.HWND, w.LPWSTR, c.c_int)
set_text = api("SetWindowTextW", w.BOOL, w.HWND, w.LPCWSTR)
peek = api("PeekMessageW", w.BOOL, c.POINTER(w.MSG), w.HWND, w.UINT, w.UINT, w.UINT)
dispatch = api("DispatchMessageW", c.c_ssize_t, c.POINTER(w.MSG))
destroy = api("DestroyWindow", w.BOOL, w.HWND)
item = api("GetDlgItem", w.HWND, w.HWND, c.c_int)
client = api("GetClientRect", w.BOOL, w.HWND, c.POINTER(w.RECT))
visible = api("IsWindowVisible", w.BOOL, w.HWND)
show = api("ShowWindow", w.BOOL, w.HWND, c.c_int)
window_rect = api("GetWindowRect", w.BOOL, w.HWND, c.POINTER(w.RECT))
dpi_awareness = api("SetThreadDpiAwarenessContext", w.HANDLE, w.HANDLE)


def read(hwnd):
    buf = c.create_unicode_buffer(1000)
    get_text(hwnd, buf, len(buf))
    return buf.value


def until(predicate, seconds=7):
    limit = time.monotonic() + seconds
    msg = w.MSG()
    while time.monotonic() < limit:
        while peek(c.byref(msg), None, 0, 0, 1):
            u.TranslateMessage(c.byref(msg))
            dispatch(c.byref(msg))
        value = predicate()
        if value:
            return value
        time.sleep(.012)
    raise AssertionError(f"Timed out at {predicate.__code__.co_firstlineno}. API calls: {Service.calls}")


def pump(seconds):
    end = time.monotonic() + seconds
    until(lambda: time.monotonic() >= end, seconds + 1)


def run(executable, server, profile, live=None):
    dpi_awareness(w.HANDLE(-4))  # Per-monitor v2; window rects are physical pixels.
    tray_class = "PaperVoice.Fixture.Tray"
    if find(tray_class, None):
        raise RuntimeError("A desktop test is already running")
    path = Path(profile, "settings.json")
    config = {"base": f"http://127.0.0.1:{server.server_port}/v1", "delay": 3, "hotkey": 0, "windows": False}
    if live:
        config.update(live=not live.eleven, liveBase=live.base if not live.eleven else "", liveModel="test-deployment")
    path.write_text(json.dumps(config), encoding="utf-8")
    prior = foreground()
    host = create(0x40000, "STATIC", "Paper Voice · 集成测试", 0x10CF0000, 50, 50, 320, 130, None, None, None, None)
    editor = create(0, "EDIT", "周报：", 0x50800004, 10, 10, 280, 32, host, None, None, None)
    other_host = create(0x40000, "STATIC", "Paper Voice · 第二个窗口", 0x00CF0000, 390, 50, 320, 130, None, None, None, None)
    other = create(0, "EDIT", "其他输入框", 0x50800000, 10, 10, 280, 25, other_host, None, None, None)
    process = subprocess.Popen([executable, "--tray"], stderr=sys.stderr, env={**os.environ, "PAPERVOICE_FIXTURE_DIR": profile})
    try:
        tray = until(lambda: find(tray_class, None))
        send(tray, 0, 0, 0)  # Wait for startup and global hotkey registration.
        # Let Explorer finish its startup tray notification before acquiring
        # focus for the delayed read of the test editor.
        pump(2.8)
        if live and live.eleven:
            post(tray, 0x0111, 10, 0)
            settings = until(lambda: find("#32770", "Paper Voice · 听写设置"))
            until(lambda: visible(settings) and visible(item(settings, 1017)))
            send(item(settings, 1017), 0x00F5, 0, 0)  # Live tab
            send(item(settings, 1031), 0x00F5, 0, 0)  # Enable streaming
            provider = item(settings, 1038)
            until(lambda: visible(provider))
            send(provider, 0x014E, 1, 0)
            send(settings, 0x0111, (1 << 16) | 1038, provider)  # CBN_SELCHANGE
            assert visible(item(settings, 1041)) and not visible(item(settings, 1035))
            for control, value in ((1040, live.base), (1041, "scribe-fixture")):
                buf = c.create_unicode_buffer(value)
                send(item(settings, control), 0x000C, 0, c.addressof(buf))  # WM_SETTEXT
            post(settings, 0x0111, 1, 0)
            until(lambda: not u.IsWindow(settings))
            assert json.loads(path.read_text(encoding="utf-8"))["liveProvider"] == "elevenlabs"
        current = c.windll.kernel32.GetCurrentThreadId()
        def focus_fixture(window=host, field=editor):
            active = window_thread(foreground(), None)
            linked = active and active != current and attach(current, active, True)
            try:
                activate(window)
                focus(field)
            finally:
                if linked:
                    attach(current, active, False)
            return foreground() == window
        until(focus_fixture)
        send(editor, 0xB1, len(read(editor)), len(read(editor)))  # EM_SETSEL at end
        assert foreground() == host, "Test window could not acquire foreground"
        u.LockSetForegroundWindow(1)  # Keep the fixture focused during its delayed correction check.
        toggle = lambda: post(tray, 0x0312, 1, 0)  # WM_HOTKEY
        def hud_rect(title):
            hud = until(lambda: find("PaperVoice.Fixture.Hud", title))
            rect = w.RECT()
            assert window_rect(hud, c.byref(rect))
            assert (rect.right-rect.left, rect.bottom-rect.top) == (140, 35), (title, rect.right-rect.left, rect.bottom-rect.top)
            assert client(hud, c.byref(rect))
            return hud, rect
        def button(confirm):
            hud, rect = hud_rect("录音中")
            x = rect.right - rect.bottom//2 if confirm else rect.bottom//2
            point = (rect.bottom//2 << 16) | x
            send(hud, 0x0201, 1, point)
            send(hud, 0x0202, 0, point)
            return rect.right, rect.bottom
        if not find("PaperVoice.Tray", None):
            # Send real right-side key transitions to Windows Raw Input. Avoid
            # triggering a separate copy of the user's app if one is running.
            for vk, scan, flags in [(0xA3, 0x1D, 1), (0xA1, 0x36, 0), (0xA1, 0x36, 2), (0xA3, 0x1D, 3)]:
                u.keybd_event(vk, scan, flags, 0)
                pump(.035)
        else:
            toggle()
        pump(.25)
        if live:
            until(live.audio[0].is_set)
        button(False)
        hud_rect("已取消")
        assert foreground() == host and not Service.calls
        # ESC cancels through the passive raw-input watch just like the × button.
        # Keep it in the non-live run: the realtime fixture only serves two sessions.
        if not live:
            toggle()
            pump(.25)
            u.keybd_event(0x1B, 0x01, 0, 0)  # ESC down
            pump(.035)
            u.keybd_event(0x1B, 0x01, 2, 0)  # ESC up (KEYEVENTF_KEYUP)
            hud_rect("已取消")
            assert not Service.calls
        toggle()
        pump(.6)
        if live:
            until(live.audio[1].is_set)
            caption = "换到实时字幕" if live.eleven else "实时字幕"
            until(lambda: visible(find("STATIC", caption)))
        set_text(editor, "周报（更新）：")
        send(editor, 0xB1, len("周报（更新）："), len("周报（更新）："))
        recording_size = button(True)
        if live:
            until(live.committed.is_set)
            assert not Service.calls
        else:
            until(lambda: "asr" in Service.calls)
        hud_rect("转录中")
        if live:
            live.release.set()
        Service.audio_release.set()
        until(lambda: "rewrite" in Service.calls)
        assert Service.contexts[-1]["nearby_text"] == "周报（更新）："
        assert Service.contexts[-1]["dictation"] == "换到欧朋。"
        _, rewriting = hud_rect("重写中")
        assert (rewriting.right, rewriting.bottom) == recording_size == (140, 35)
        print("Physical window bounds: recording, transcription and rewrite all 140 x 35 px", flush=True)
        # While the writer is busy, edit the field and choose a new insertion point.
        set_text(editor, "周报（更新）：草稿")
        send(editor, 0xB1, len("周报（更新）："), len("周报（更新）：草稿"))
        Service.release.set()
        try:
            until(lambda: read(editor) == "周报（更新）：换到欧朋")
        except AssertionError as exc:
            raise AssertionError(f"Fixture field {read(editor)!r}, active test window {foreground() == host}") from exc
        hud_rect("已完成")
        pump(.5)
        set_text(editor, "周报（更新）：换到 OpenRouter。")
        hud_rect("已存词条")
        assert "OpenRouter" in json.loads(path.read_text(encoding="utf-8")).get("words", [])
        Service.release.clear()
        toggle()
        pump(.4)
        toggle()
        until(lambda: Service.calls.count("rewrite") == 2)
        clipboard_sequence = u.GetClipboardSequenceNumber()
        show(other_host, 4)  # SW_SHOWNOACTIVATE
        until(lambda: focus_fixture(other_host, other))
        send(other, 0xB1, 0, 2)
        Service.release.set()
        until(lambda: read(other) == "换到欧朋输入框")
        assert read(editor) == "周报（更新）：换到 OpenRouter。"
        assert u.GetClipboardSequenceNumber() == clipboard_sequence
        # A read-only field cannot accept a result. Keep the full dictation for copying.
        send(other, 0xCF, 1, 0)  # EM_SETREADONLY
        toggle()
        pump(.4)
        toggle()
        hud_rect("已留文字")
        assert read(other) == "换到欧朋输入框"
        send(other, 0xCF, 0, 0)
        # Rewriting fails after successful ASR. The raw transcript stays available.
        Service.fail_rewrite = True
        toggle()
        pump(.4)
        toggle()
        until(lambda: Service.calls.count("rewrite") == 4)
        pump(.3)
        assert read(other) == "换到欧朋输入框"
        post(tray, 0x0111, 12, 0)  # LatestItem
        dialog = until(lambda: find("#32770", "Paper Voice · 最近一次听写"))
        buffer = c.create_unicode_buffer(300)
        def result_ready():
            send(item(dialog, 1010), 0x000D, len(buffer), c.addressof(buffer))
            return buffer.value == "换到欧朋。"
        until(result_ready)
        send(item(dialog, 1011), 0x000D, len(buffer), c.addressof(buffer))
        assert "503" in buffer.value
        if live:
            assert "实时转录已回退至" in buffer.value
        post(dialog, 0x0111, 2, 0)
        assert Service.calls == ([] if live else ["asr"]) + ["rewrite", "learn"] + ["asr", "rewrite"] * 3
        until(lambda: not u.IsWindow(dialog))
        post(tray, 0x0111, 10, 0)  # SettingsItem
        settings = until(lambda: find("#32770", "Paper Voice · 听写设置"))
        until(lambda: visible(settings) and visible(item(settings, 1014)))
        send(item(settings, 1015), 0x00F5, 0, 0)  # BM_CLICK on 重写
        effort = item(settings, 1030)  # IDC_EFFORT
        until(lambda: visible(effort))
        assert send(effort, 0x000E, 0, 0) == 0  # WM_GETTEXTLENGTH: empty means model default
        value = c.create_unicode_buffer(" low ")
        send(effort, 0x000C, 0, c.addressof(value))  # WM_SETTEXT; saving trims it
        post(settings, 0x0111, 1, 0)
        until(lambda: not u.IsWindow(settings))
        saved = json.loads(path.read_text(encoding="utf-8"))
        assert saved["reasoningEffort"] == "low" and "rewriteStyle" not in saved
    finally:
        u.LockSetForegroundWindow(2)
        if tray := find(tray_class, None):
            post(tray, 0x10, 0, 0)
        try:
            process.wait(3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
        destroy(host)
        destroy(other_host)
        if prior:
            activate(prior)


if __name__ == "__main__":
    with HTTPServer(("127.0.0.1", 0), Service) as service, tempfile.TemporaryDirectory() as directory:
        threading.Thread(target=service.serve_forever, daemon=True).start()
        try:
            run(sys.argv[1], service, directory)
        finally:
            service.shutdown()
