#include "core.h"
#include <shlobj.h>
#include <winrt/base.h>

namespace pv {
std::filesystem::path configPath() {
    PWSTR path{};
    winrt::check_hresult(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path));
    std::filesystem::path result(path);
    CoTaskMemFree(path);
    return result / L"PaperVoice" / L"settings.json";
}
}
