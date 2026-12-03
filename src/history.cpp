#include "history.h"
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <fstream>
#include <mutex>

namespace pv {
using namespace winrt::Windows::Data::Json;
namespace {
std::mutex gate;
constexpr size_t maxRecords = 2000;

std::vector<std::string> rawLines(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(std::move(line));
    }
    return lines;
}
void writeLines(const std::filesystem::path& file, const std::vector<std::string>& lines) {
    std::filesystem::create_directories(file.parent_path());
    auto temp = file; temp += L".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    for (const auto& line : lines) out << line << '\n';
    out.close();
    if (!out) throw Error(L"无法写入听写记录。");
    if (!MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw Error(L"无法保存听写记录。");
}
} // namespace

std::filesystem::path historyPath(const std::filesystem::path& settingsPath) {
    return settingsPath.parent_path() / L"history.dat";
}

Text eventJson(const HistoryEvent& e) {
    JsonObject o;
    auto str = [&](const wchar_t* key, const Text& value) {
        if (!value.empty()) o.Insert(key, JsonValue::CreateStringValue(value));
    };
    auto arr = [&](const wchar_t* key, const Words& words) {
        if (words.empty()) return;
        JsonArray a;
        for (const auto& word : words) a.Append(JsonValue::CreateStringValue(word));
        o.Insert(key, a);
    };
    str(L"id", e.id); str(L"type", e.type); str(L"at", e.at); str(L"status", e.status);
    str(L"asr", e.asr); str(L"llm", e.llm); str(L"effort", e.effort);
    str(L"live_model", e.liveModel); str(L"source", e.source); str(L"error", e.error);
    str(L"draft", e.draft); str(L"written", e.written); str(L"corrected", e.corrected);
    str(L"app", e.app); str(L"window_title", e.windowTitle);
    arr(L"visible_window_titles", e.visibleWindows); arr(L"dictionary", e.dictionary);
    o.Insert(L"live", JsonValue::CreateBooleanValue(e.live));
    return Text(o.Stringify());
}

void appendRecord(const std::filesystem::path& file, const HistoryEvent& event) {
    std::lock_guard<std::mutex> lock(gate);
    auto lines = rawLines(file);
    lines.push_back(utf8(sealText(eventJson(event))));
    if (lines.size() > maxRecords) lines.erase(lines.begin(), lines.end() - maxRecords);
    writeLines(file, lines);
}

std::vector<Text> readRecords(const std::filesystem::path& file) {
    std::lock_guard<std::mutex> lock(gate);
    std::vector<Text> records;
    for (const auto& line : rawLines(file)) {
        try {
            auto plain = unsealText(wide(line));
            if (!plain.empty()) records.push_back(std::move(plain));
        } catch (...) { /* 跳过损坏行或来自其他 Windows 账户的行 */ }
    }
    return records;
}

void clearRecords(const std::filesystem::path& file) {
    std::lock_guard<std::mutex> lock(gate);
    auto temp = file; temp += L".tmp";
    std::error_code ec;
    std::filesystem::remove(file, ec);
    std::filesystem::remove(temp, ec);
}
}
