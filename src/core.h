#pragma once
#include <windows.h>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace pv {
using Text = std::wstring;
using Words = std::vector<Text>;
struct Error : std::runtime_error {
    explicit Error(const Text& message);
};
std::string utf8(const Text& text);
Text wide(const std::string& text);
Text trim(const Text& text);
Text normalizeLines(Text text);
std::string wav(const std::vector<short>& samples);
Words splitWords(const Text& lines);
bool addWord(Words& dest, const Text& word);
Text join(const Words& words, const Text& separator);
// Windows DPAPI, bound to the current Windows account. Used for credentials and the local history file.
Text sealText(const Text& plain);
Text unsealText(const Text& hex);

struct Endpoint {
    Text base = L"https://openrouter.ai/api/v1";
    Text key;
};
enum class LiveProvider { microsoft, elevenLabs };
inline constexpr wchar_t scribeModel[] = L"scribe_v3_live";
struct Settings {
    Endpoint speech, writing;
    Endpoint streaming{L"", L""};
    Text streamingModel = L"mai-transcribe-2-streaming";
    LiveProvider liveProvider = LiveProvider::microsoft;
    Endpoint elevenLabs{L"https://api.elevenlabs.io/v1", L""};
    const Endpoint& liveEndpoint() const { return liveProvider == LiveProvider::elevenLabs ? elevenLabs : streaming; }
    Text liveModel() const { return liveProvider == LiveProvider::elevenLabs ? scribeModel : streamingModel; }
    bool live = false;
    Text asr = L"openai/gpt-4o-transcribe";
    Text llm = L"openai/gpt-5.4-mini";
    Text effort;  // reasoning_effort sent to the writer; empty leaves the model default
    int hotkey = 0, delay = 5, bias = 0;
    bool context = true, windows = true, history = false;
    Words words;
    Endpoint writer() const;
};
std::filesystem::path configPath();
Settings load(const std::filesystem::path& path);
void save(const Settings& s, const std::filesystem::path& path);
void validate(const Settings& config);

struct Context {
    HWND window{}, focus{};
    DWORD pid{};
    Text app, title, field, selection;
    Words windows;
    std::vector<int> runtimeId;
    bool sensitive = false, readable = false, complete = false, readOnly = false;
    bool hasElement = false;
    int caret = -1;
};
Context capture(HWND expected, bool readField, bool windowList);
HWND focusedControl(HWND window);
bool sameTarget(const Context& first, const Context& second);
struct Span {
    Text prefix, inserted, suffix;
};
std::optional<Span> insertedSpan(const Text& before, const Text& after, const Text& inserted);
std::optional<Text> correctedSpan(const Span& span, const Text& after);
bool plausibleTerm(const Text& word, const Text& before, const Text& after);
Text transcribe(const Settings&, const std::vector<short>&);
Text rewrite(const Settings&, const Text& draft, const Context&);
Words learn(const Settings&, const Text& before, const Text& after);
}
