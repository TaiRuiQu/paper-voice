#include "core.h"
#include "history.h"
#include "shortcut.h"
#include <winrt/base.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <fstream>
#include <iostream>

using namespace pv;
static void expect(bool value, const char* name) {
    if (!value) throw std::runtime_error(name);
}
static void coreTests() {
    RightChord chord;
    auto key = [&](USHORT code, bool right, bool up) {
        return chord.input(code, code == VK_SHIFT && right ? 0x36 : 0,
            (code == VK_CONTROL && right ? RI_KEY_E0 : 0) | (up ? RI_KEY_BREAK : 0));
    };
    for (USHORT first : {static_cast<USHORT>(VK_SHIFT), static_cast<USHORT>(VK_CONTROL)}) {
        USHORT second = first == VK_SHIFT ? VK_CONTROL : VK_SHIFT;
        expect(!key(first,true,false) && !key(second,true,false) && !key(second,true,false), "modifiers held");
        expect(!key(first,true,true) && key(second,true,true) && !key(second,true,true), "one toggle on release, either order");
    }
    key(VK_CONTROL,true,false); key(VK_SHIFT,true,false); key('A',false,false); key('A',false,true);
    expect(!key(VK_SHIFT,true,true) && !key(VK_CONTROL,true,true), "Ctrl+Shift+A is independent");
    key(VK_CONTROL,false,false); key(VK_SHIFT,true,false);
    expect(!key(VK_CONTROL,false,true) && !key(VK_SHIFT,true,true), "left control ignored");
    auto leftShift = [&](bool up) { return chord.input(VK_SHIFT, 0x2A, up ? RI_KEY_BREAK : 0); };
    leftShift(false); key(VK_CONTROL,true,false); key(VK_SHIFT,true,false); leftShift(true);
    expect(!key(VK_SHIFT,true,true) && key(VK_CONTROL,true,true) && chord.plain, "left shift marks a plain chord");
    key(VK_CONTROL,true,false); key(VK_SHIFT,true,false);
    expect(!key(VK_SHIFT,true,true) && key(VK_CONTROL,true,true) && !chord.plain, "plain resets");
    const auto wavData = wav({0, 1000, -1000});
    expect(wavData.size() == 50 && wavData.starts_with("RIFF") && wavData.substr(8, 4) == "WAVE" &&
        wavData.substr(36,4) == "data" && wavData[40] == 6, "PCM header");
    expect(normalizeLines(L"a\r\nb\rc") == L"a\nb\nc", "multiline normalization");
    auto words = splitWords(L"  OpenRouter\r\nopenrouter\n微软\n\n");
    expect(words.size() == 2 && words[0] == L"OpenRouter", "dictionary deduplication");
    auto inserted = insertedSpan(L"开头旧文字结尾", L"开头换到库伯结尾", L"换到库伯");
    expect(inserted && correctedSpan(*inserted, L"开头换到 Kuber 结尾") == L"换到 Kuber ", "selected text and correction");
    expect(!correctedSpan(*inserted, L"开头换到库伯继续结尾"), "ignore new content after insertion");
    expect(!correctedSpan(*inserted, L"改掉开头换到 Kuber 结尾"), "ignore other field edits");
    expect(!insertedSpan(L"xx", L"xxx", L"x"), "ambiguous inserted range");
    expect(plausibleTerm(L"OpenRouter", L"欧朋", L"我用 OpenRouter。"), "grounded term");
    expect(!plausibleTerm(L"OpenAI", L"欧朋", L"我用 OpenRouter。"), "reject hallucinated term");
    Context c;
    c.window = reinterpret_cast<HWND>(1); c.focus = reinterpret_cast<HWND>(2); c.hasElement = true;
    c.pid = 3; c.runtimeId = {1, 2, 3}; c.field = L"foo"; c.readable = true; c.caret = 2;
    expect(sameTarget(c,c), "same context for dictionary learning"); auto other = c;
    other.runtimeId[2] = 4; expect(!sameTarget(c,other), "different control within same window");
    other = c; other.sensitive = true; expect(!sameTarget(c,other), "password field");
    Settings s; s.words = words; s.speech.key = L"local-fixture-only"; s.delay = 3; s.recentCount = 10; s.context = false;
    expect(s.writer().key == s.speech.key, "same endpoint reuses credential");
    s.writing.base = L"https://example.com/v1";
    expect(s.writer().key.empty(), "different endpoint never inherits the ASR key");
    s.writing.key = L"writer-fixture-only";
    s.fastRewrite = s.explicitCache = true; s.effort = L"low"; s.writerFormat = WriterFormat::anthropic;
    s.live = true;
    s.speechProvider = SpeechProvider::azureSpeech;
    s.azureSpeech = {L"https://example.cognitiveservices.azure.com", L"azure-fixture-only"};
    s.azureLocale = L"zh";
    s.elevenLabs.key = L"eleven-fixture-only";
    auto path = std::filesystem::temp_directory_path() / (L"pv-test-" + std::to_wstring(GetCurrentProcessId())) / L"settings.json";
    save(s,path); auto restored = load(path);
    expect(restored.speech.key == s.speech.key && restored.writing.key == s.writing.key && restored.writing.base == s.writing.base &&
        restored.words == words && !restored.context && restored.delay == 3 && restored.recentCount == 10 && restored.effort == L"low" &&
        restored.live && restored.speechProvider == SpeechProvider::azureSpeech && restored.azureSpeech.base == s.azureSpeech.base &&
        restored.azureSpeech.key == s.azureSpeech.key && restored.azureLocale == L"zh" && restored.speechName() == azureMaiModel &&
        restored.fastRewrite && restored.explicitCache && restored.writerFormat == WriterFormat::anthropic,
        "settings roundtrip");
    std::ifstream source(path); std::string raw{std::istreambuf_iterator<char>(source), {}};
    expect(restored.liveModel() == L"scribe_v3_live" &&
        restored.liveEndpoint().base == L"https://api.elevenlabs.io/v1" && restored.liveEndpoint().key == s.elevenLabs.key,
        "independent Scribe settings");
    source.close();
    expect(raw.find("fixture-only") == std::string::npos, "credentials encrypted");
    std::ofstream(path) << R"({"base":"https://example.com/legacy","hotkey":0})";
    auto legacy = load(path);
    expect(!legacy.fastRewrite && !legacy.explicitCache && !legacy.live && legacy.effort.empty() && legacy.speechProvider == SpeechProvider::openAiCompatible, "existing profile defaults");
    expect(legacy.speech.base == L"https://example.com/legacy" && legacy.speech.base == legacy.writing.base && legacy.hotkey == 0, "migration");
    std::ofstream(path) << R"({"live":true,"liveProvider":"microsoft","liveCredential":"discarded-invalid-data"})";
    expect(!load(path).live, "former MAI profiles stop realtime without decrypting obsolete key");
    std::ofstream(path) << R"({"live":true,"liveBase":"https://example.com/mai/v1"})";
    expect(!load(path).live, "former implicit MAI profiles stop realtime");
    std::ofstream(path) << "{\"live\":true,\"liveProvider\":\"elevenlabs\",\"elevenLabsCredential\":\"" << utf8(sealText(s.elevenLabs.key)) << "\"}";
    expect(load(path).live && load(path).elevenLabs.key == s.elevenLabs.key, "existing ElevenLabs remains enabled");
    s.azureModel = L"";
    save(s, path);
    auto standard = load(path);
    expect(standard.azureModel.empty() && standard.speechName() == L"Azure Speech", "standard Azure model survives reload");
    s.writing = {s.azureSpeech.base, L""};
    expect(s.writer().key.empty(), "Azure key never reused by rewriter");
    expect(raw.find("liveProvider") == std::string::npos && raw.find("liveCredential") == std::string::npos, "old MAI settings no longer saved");
    std::filesystem::remove(path); std::filesystem::remove(path.parent_path());
    s.speechProvider = SpeechProvider::openAiCompatible;
    s.speech.base = L"http://example.com/v1";
    try { validate(s); } catch (const Error&) { return; }
    throw std::runtime_error("unsafe remote URL accepted");
}
static void historyTests() {
    auto dir = std::filesystem::temp_directory_path() / (L"pv-history-" + std::to_wstring(GetCurrentProcessId()));
    auto file = historyPath(dir / L"settings.json");
    clearRecords(file);
    HistoryEvent a;
    a.id = L"t1"; a.type = L"dictation"; a.at = L"2026-12-03 14:00:00"; a.status = L"ok";
    a.draft = L"周三，不对，周四开会。"; a.written = L"周四开会。"; a.asr = L"openai/gpt-4o-transcribe";
    a.dictionary = {L"OpenRouter"};
    appendRecord(file, a);
    HistoryEvent b;
    b.id = L"t1"; b.type = L"correction"; b.corrected = L"周四下午开会。";
    appendRecord(file, b);
    auto records = readRecords(file);
    expect(records.size() == 2, "history roundtrip");
    winrt::Windows::Data::Json::JsonArray parsed;
    expect(winrt::Windows::Data::Json::JsonArray::TryParse(L"[" + records[0] + L"," + records[1] + L"]", parsed) &&
        parsed.Size() == 2, "history exports as a JSON array");
    expect(records[0].find(L"周三，不对") != Text::npos, "history dictation content");
    expect(records[1].find(L"周四下午") != Text::npos, "history correction content");
    std::string raw;
    {
        std::ifstream in(file, std::ios::binary);
        raw.assign(std::istreambuf_iterator<char>(in), {});
    }
    expect(raw.find("周三") == std::string::npos, "history encrypted at rest");
    clearRecords(file);
    expect(readRecords(file).empty(), "history cleared");
    std::error_code ec; std::filesystem::remove_all(dir, ec);
}
static void apiTests(const Text& asr, const Text& llm) {
    Settings s; s.speech = {asr,L"asr-test-token"}; s.writing = {llm,L"llm-test-token"}; s.words = {L"OpenRouter"};
    std::vector<short> samples(3200, 1638);
    Text raw = transcribe(s, samples);
    expect(raw == L"周三，不对，周四开会。", "transcript");
    auto c = Context{}; c.app = L"editor.exe"; c.title = L"编辑器"; c.field = L"周报"; c.readable = true; c.windows = {L"日历"}; c.recent = {L"上周的周报已发"};
    expect(rewrite(s,raw,c) == L"周四开会。", "apply explicit spoken correction");
    s.fastRewrite = true;
    auto words = learn(s, L"欧朋路由", L"OpenRouter");
    expect(words.size() == 1 && words[0] == L"OpenRouter", "learning response filter");
    s.windows = s.context = false; s.effort = L"low"; s.explicitCache = true;
    expect(rewrite(s,raw,c) == L"周四开会。", "apply explicit correction without context");
    expect(rewrite(s,L"呃，嗯",c).empty(), "filler-only dictation rewrites to nothing");
    auto rewriteError = [&](const Text& said) -> std::string {  // only Error may escape; a WinRT error would crash the app
        try { rewrite(s, said, c); } catch (const Error& e) { return e.what(); }
        return {};
    };
    expect(rewriteError(L"上游出错").find("fixture upstream error") != std::string::npos, "2xx error body surfaces as Error");
    expect(!rewriteError(L"没有文字").empty(), "null content surfaces as Error");
    s.bias = 1; transcribe(s, samples);
    s.bias = 2; transcribe(s, samples);
    auto expect401 = [&] {
        try { transcribe(s, samples); } catch (const Error& e) {
            expect(std::string(e.what()).find("401") != std::string::npos, "HTTP error reported"); return;
        }
        throw std::runtime_error("401 accepted");
    };
    s.asr = L"fail"; expect401();
    s.speechProvider = SpeechProvider::azureSpeech;
    s.azureSpeech = {asr.substr(0, asr.size() - 4), L"azure-test-token"};
    s.azureLocale = L"zh"; s.bias = 0;
    expect(transcribe(s, samples) == L"周四去开会。", "MAI 2.5 direct transcript");
    s.azureModel.clear(); s.azureLocale.clear(); s.bias = 2;
    expect(transcribe(s, samples) == L"周四去开会。", "Azure standard direct transcript");
    s.azureSpeech.key = L"bad-key"; expect401();
    s.writerFormat = WriterFormat::gemini; s.llm = L"gemini-test";
    expect(rewrite(s,raw,c) == L"周四开会。", "Google AI Studio rewrite");
    s.writerFormat = WriterFormat::anthropic; s.llm = L"claude-test";
    expect(rewrite(s,raw,c) == L"周四开会。", "Anthropic rewrite with cached system prompt");
}
int wmain(int argc, wchar_t** argv) {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        if (argc == 3) apiTests(argv[1], argv[2]); else { coreTests(); historyTests(); }
        std::cout << "OK\n"; return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
