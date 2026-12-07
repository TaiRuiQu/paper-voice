# Paper Voice · AGENTS.md

Windows 10/11 x64 原生托盘听写：C++20/MSVC/Win32，静态运行库、单实例；WinHTTP 请求转录/重写，WinRT WebSocket 实时转写，UI Automation 读输入框，DPAPI 加密密钥与本地听写记录。需求文档见 README.md。

## 构建 / 测试
`cmake -S . -B build -A x64` → `cmake --build build --config Release --parallel` → `ctest --test-dir build -C Release --output-on-failure`（单个用例加 `-R core|hud_render|clipboard_restore|local_api`）。
测试分两级：
- **默认（每次改动都跑）**：上面的 `ctest`，即 core、hud_render、clipboard_restore、local_api 四项单元/集成测试，不碰前台窗口。
- **桌面测试（仅在用户明确要求时才跑）**：desktop_flow、live_flow，见下一行；用户没开口就不要跑，也不要主动提议每次都跑。
产物 `build/Release/PaperVoice.exe`；`/build*/`、`/dist/` 被 .gitignore 忽略，勿提交构建产物。
`voice_core` 静态库含 core/service/live/desktop/audio/playback/history；main/ui/overlay/appearance/paths 仅进可执行文件（测试要用这些需自行加进 test 目标）。
桌面测试（desktop_flow、live_flow）会注入真实按键并抢占前台窗口，不要在本机桌面直接跑：用 `pwsh tools/sandbox_tests.ps1` 在 Windows Sandbox 里跑（需启用 Sandbox 功能 + 主机 Python3 带 `websockets`；它自建 `build-desktop/` 并打开 `-DPAPERVOICE_DESKTOP_TEST=ON`，结果在 `build-desktop/sandbox-out/`；同时只能开一个 Sandbox）。`live_flow` 退出码 77 = 跳过；Sandbox 须开网络，否则 WinRT WebSocket 连不上本机 fixture。`build/` 保持该选项 OFF。CI 默认不启用这组测试。
GitHub Actions（`.github/workflows/release.yml`）：每次推送 `main` 或手动触发时配置、编译、跑 CTest，通过后把 `PaperVoice.exe` 发布为一个新的 Release（tag `v0.0.<运行号>-<短 SHA>`）。

## 需求 → 核心逻辑（均在 src/）
- 主流程编排（开始→录音→转录→重写→写入、generation 取消）与托盘/单实例/ESC/快捷键入口：main.cpp `App::start/finish/insert`、`wWinMain`、`handle`
- 右 Ctrl+Shift 组合判定：shortcut.h `RightChord`；其它快捷键注册：ui.cpp `registerShortcut`
- 左 Shift + 快捷键跳过重写：`RightChord::plain` / ui.cpp `ShiftedHotkey` → main.cpp `WM_HOTKEY` 设 `plain`，`finish()` 跳过 `rewrite`；听写中 ESC 由临时热键 `EscapeHotkey` 吞掉（`start` 注册、`idle` 注销）
- 录音（5 分钟上限、16k 单声道 WAV、波形电平）：audio.cpp `Recorder`；录音时其它播放设备降到 1/4：playback.cpp `PlaybackVolume`
- HTTP 转录（multipart、prompt/keyterms 词典偏置）：service.cpp `transcribe`/`post`；OpenAI 兼容路径为 `/audio/transcriptions` 和 `/chat/completions`；Azure Speech 直连使用 Fast Transcription REST API
- 重写接口格式（`Settings.writerFormat`：OpenAI 兼容 `/chat/completions`、Google AI Studio `/models/{model}:generateContent`、Anthropic `/messages`，系统提示词带 `cache_control` 手动缓存）：service.cpp `chat/chatGemini/chatAnthropic`；格式切换时默认地址与模型在 ui.cpp `writerBases/writerModels`
- 重写校对规则（口语保留/改口/数字/标点/场景判断，第 0 节「以键盘打字为准」总原则）与上下文注入：service.cpp `rewriteRules[]`（中文 raw string）+ `rewrite()`
- 个人词典学习（写入后复读输入框提取专名）：service.cpp `learn()` + core.cpp `insertedSpan/correctedSpan/plausibleTerm` + main.cpp `watchEdits`
- 实时转写（ElevenLabs WebSocket、断线回退整段录音）：live.cpp `LiveTranscription`；回退在 main.cpp `finish()`
- 写入光标/选区（原生 Edit 直写，否则剪贴板 Ctrl+V 并备份/恢复）：main.cpp `replaceNative/insert` + ui.cpp `ClipboardBackup`
- 目标控件/正文/标题/密码框采集（UIA + 原生 Edit）：desktop.cpp `capture/readAccessible/readNativeEdit`；可见窗口标题列表跳过被 DWM 隐藏的窗口与 `%SystemRoot%` 下的系统程序（`collectTitle/systemProcess`）
- 设置/词典持久化：core.h `Settings`（`history` 默认关）；core.cpp `load/save/validate`（新增字段这几处都要改）+ `protect/unprotect`；路径 paths.cpp `configPath()` → `%LOCALAPPDATA%\PaperVoice\settings.json`
- 设置/词典对话框：ui.cpp `setup/commit/showPage/dialogProc`；控件布局 app.rc，控件 ID 在 resource.h
- 浮条 HUD（×/✓、波形、旋转、主题、固定 140×35）：overlay.cpp `Overlay` + appearance.cpp `renderHud/palette` + appearance.h 常量；实时字幕 overlay.cpp `preview`
- 听写记录（默认关闭、逐条 DPAPI 加密追加、上限 2000 条）：history.h/history.cpp `appendRecord/readRecords/clearRecords`；开关在 `Settings.history`，写入点在 main.cpp `finish`（原稿/写入文字/上下文/失败）与 `watchEdits`（手动改后文字），导出与清空在 `exportHistory/clearHistory`；文件为 `%LOCALAPPDATA%\PaperVoice\history.dat`

## 易踩坑
- 改 main.cpp 里 `notice(L"...")` 的状态短语后，必须 `python tools/render_hud_labels.py <HarmonyOS Sans SC Medium.ttf>` 重生成 src/assets/hud_labels.png 与 hud_labels.h，否则该短语回退系统字体；字体 TTF 未随仓库提供。导出/清空的提示复用已有短语即可，不要新增。
- 校对行为只在 service.cpp `rewriteRules` 改；README「文字与词典」是说明，不是实现。
- 远程服务强制 HTTPS、仅 127.0.0.1/localhost 可 HTTP（core.cpp `validateEndpoint`）；API 密钥与听写记录都经 DPAPI 绑定当前用户，只在 core.cpp 加解密（history.cpp 通过 `sealText/unsealText` 复用，不要另写一套）。
- 用 winrt 的 `JsonObject::Insert` / `JsonArray::Append` 时记得 `#include <winrt/Windows.Foundation.Collections.h>`，否则 MSVC 报 C3779（返回 `auto` 的函数未定义）。
