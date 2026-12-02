#include "audio.h"
#include <cstdlib>
namespace pv {
// Only the microphone and the user profile are replaced in the desktop test.
std::filesystem::path configPath() {
    wchar_t path[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"PAPERVOICE_FIXTURE_DIR", path, MAX_PATH)) throw Error(L"Missing test profile");
    return std::filesystem::path(path) / L"settings.json";
}
void Recorder::start(Samples callback) {
    level = 38;
    if (callback) callback(std::vector<short>(3200, 1638));
}
std::vector<short> Recorder::stop() { level = 0; return std::vector<short>(3200, 1638); }
Recorder::~Recorder() = default;
}
