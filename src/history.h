#pragma once
#include "core.h"
#include <vector>

namespace pv {
// One JSON object per event. A dictation and a later manual edit share the same id.
struct HistoryEvent {
    Text id, type, at, status;
    Text asr, llm, effort, liveModel, source, error;
    Text draft, written, corrected;
    Text app, windowTitle;
    Words visibleWindows, dictionary;
    bool live = false;
};
std::filesystem::path historyPath(const std::filesystem::path& settingsPath);
Text eventJson(const HistoryEvent& event);
void appendRecord(const std::filesystem::path& file, const HistoryEvent& event);
std::vector<Text> readRecords(const std::filesystem::path& file);
void clearRecords(const std::filesystem::path& file);
}
