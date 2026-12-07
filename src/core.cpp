#include "core.h"
#include <wincrypt.h>
#include <winhttp.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <limits>

namespace pv {
using namespace winrt::Windows::Data::Json;

std::string utf8(const Text& s) {
    return winrt::to_string(s);
}
Text wide(const std::string& s) {
    return Text(winrt::to_hstring(s));
}
Error::Error(const Text& message) : std::runtime_error(utf8(message)) {}
Text trim(const Text& s) {
    const auto start = s.find_first_not_of(L" \n\r\t");
    return start == Text::npos ? L"" : s.substr(start, s.find_last_not_of(L" \n\r\t") - start + 1);
}
Text normalizeLines(Text s) {
    Text normalized;
    normalized.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r' && i + 1 < s.size() && s[i+1] == L'\n') continue;
        normalized += s[i] == L'\r' ? L'\n' : s[i];
    }
    return normalized;
}
Text join(const Words& words, const Text& separator) {
    Text result;
    for (const auto& word : words) {
        if (!result.empty()) result += separator;
        result += word;
    }
    return result;
}
bool addWord(Words& dest, const Text& word) {
    if (word.empty() || word.size() > 64 || word.find_first_of(L"\r\n\t") != Text::npos || dest.size() >= 128)
        return false;
    for (const auto& known : dest)
        if (CompareStringOrdinal(word.c_str(), -1, known.c_str(), -1, TRUE) == CSTR_EQUAL) return false;
    dest.push_back(word);
    return true;
}
Words splitWords(const Text& s) {
    Words words;
    size_t pos = 0;
    while (pos < s.size()) {
        auto end = s.find(L'\n', pos);
        addWord(words, trim(s.substr(pos, end - pos)));
        if (end == Text::npos) break;
        pos = end + 1;
    }
    return words;
}
std::string wav(const std::vector<short>& samples) {
    static_assert(sizeof(short) == 2);
    std::string out("RIFF");
    const auto bytes = static_cast<DWORD>(samples.size() * 2);
    auto append = [&](DWORD value, int n) { out.append(reinterpret_cast<const char*>(&value), n); };
    append(bytes + 36, 4); out += "WAVEfmt "; append(16, 4); append(1, 2); append(1, 2);
    append(16000, 4); append(32000, 4); append(2, 2); append(16, 2); out += "data"; append(bytes, 4);
    if (!samples.empty()) out.append(reinterpret_cast<const char*>(samples.data()), bytes);
    return out;
}
static Text protect(const Text& key) {
    if (key.empty()) return {};
    DATA_BLOB src{static_cast<DWORD>(key.size() * sizeof(wchar_t)), (BYTE*)key.data()}, blob{};
    if (!CryptProtectData(&src, L"Paper Voice", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &blob))
        throw Error(L"Windows 无法加密密钥。");
    const wchar_t* hex = L"0123456789abcdef";
    Text text;
    for (DWORD i = 0; i < blob.cbData; ++i) {
        text += hex[blob.pbData[i] >> 4]; text += hex[blob.pbData[i] & 15];
    }
    LocalFree(blob.pbData);
    return text;
}
static Text unprotect(const Text& hex) {
    if (hex.empty()) return {};
    if (hex.size() % 2 || hex.find_first_not_of(L"0123456789abcdefABCDEF") != Text::npos)
        throw Error(L"保存的密钥格式无效。");
    std::vector<BYTE> bytes;
    for (size_t i = 0; i < hex.size(); i += 2)
        bytes.push_back(static_cast<BYTE>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    DATA_BLOB src{static_cast<DWORD>(bytes.size()), bytes.data()}, blob{};
    if (!CryptUnprotectData(&src, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &blob))
        throw Error(L"当前 Windows 账户无法解密已保存的密钥。");
    Text key(reinterpret_cast<wchar_t*>(blob.pbData), blob.cbData / sizeof(wchar_t));
    SecureZeroMemory(blob.pbData, blob.cbData); LocalFree(blob.pbData);
    return key;
}
// The history file reuses the same DPAPI-protected encoding as the credentials.
Text sealText(const Text& plain) { return protect(plain); }
Text unsealText(const Text& hex) { return unprotect(hex); }
Endpoint Settings::writer() const {
    auto endpoint = writing;
    auto normalized = [](Text url) {
        while (url.ends_with(L"/")) url.pop_back();
        return url;
    };
    if (endpoint.key.empty() && normalized(endpoint.base) == normalized(speech.base)) endpoint.key = speech.key;
    return endpoint;
}
static void validateEndpoint(const Endpoint& endpoint) {
    URL_COMPONENTS url{sizeof(URL_COMPONENTS)};
    url.dwSchemeLength = url.dwHostNameLength = url.dwUserNameLength = url.dwPasswordLength = url.dwExtraInfoLength = DWORD(-1);
    if (!WinHttpCrackUrl(endpoint.base.c_str(), 0, 0, &url) || !url.dwHostNameLength || url.dwUserNameLength || url.dwPasswordLength || url.dwExtraInfoLength)
        throw Error(L"请输入完整的服务地址，例如 https://openrouter.ai/api/v1。");
    const Text host(url.lpszHostName, url.dwHostNameLength);
    if (url.nScheme != INTERNET_SCHEME_HTTPS && !(url.nScheme == INTERNET_SCHEME_HTTP &&
        (host == L"127.0.0.1" || host == L"localhost" || host == L"[::1]" || host == L"::1")))
        throw Error(L"远程服务需要 HTTPS。本机服务也可以使用 HTTP。");
    if (endpoint.key.find_first_of(L"\r\n") != Text::npos) throw Error(L"密钥包含无效换行。");
}
void validate(const Settings& s) {
    validateEndpoint(s.writing);
    if (s.speechProvider == SpeechProvider::azureSpeech) {
        if (trim(s.azureSpeech.base).empty() || trim(s.azureSpeech.key).empty())
            throw Error(L"请填写 Azure Speech 资源终结点和 API 密钥。");
        validateEndpoint(s.azureSpeech);
        if (!s.azureModel.empty() && s.azureModel != azureMaiModel) throw Error(L"Azure Speech 模型设置无效。");
    } else {
        validateEndpoint(s.speech);
        if (trim(s.asr).empty()) throw Error(L"请填写转录模型 ID。");
    }
    if (s.live) {
        validateEndpoint(s.liveEndpoint());
        if (trim(s.elevenLabs.key).empty())
            throw Error(L"请填写 ElevenLabs API 密钥。");
    }
    if (trim(s.llm).empty()) throw Error(L"请填写重写模型 ID。");
    if (s.hotkey < 0 || s.hotkey > 3 || (s.delay != 0 && s.delay != 3 && s.delay != 5) || s.bias < 0 || s.bias > 2 ||
        (s.recentCount != 0 && s.recentCount != 3 && s.recentCount != 5 && s.recentCount != 10))
        throw Error(L"设置选项无效。");
}
Settings load(const std::filesystem::path& path) {
    Settings s;
    if (!std::filesystem::exists(path)) return s;
    std::ifstream in(path, std::ios::binary);
    std::string data{std::istreambuf_iterator<char>(in), {}};
    auto obj = JsonObject::Parse(wide(data));
    auto previousBase = obj.GetNamedString(L"base", s.speech.base);
    s.speech.base = obj.GetNamedString(L"asrBase", previousBase);
    s.writing.base = obj.GetNamedString(L"rewriteBase", previousBase);
    s.asr = obj.GetNamedString(L"asr", s.asr); s.llm = obj.GetNamedString(L"llm", s.llm);
    s.fastRewrite = obj.GetNamedBoolean(L"fastRewrite", false);
    s.explicitCache = obj.GetNamedBoolean(L"explicitCache", false);
    s.effort = obj.GetNamedString(L"reasoningEffort", L"");
    if (obj.GetNamedString(L"asrProvider", L"") == L"azureSpeech") s.speechProvider = SpeechProvider::azureSpeech;
    auto format = obj.GetNamedString(L"rewriteFormat", L"");
    if (format == L"gemini") s.writerFormat = WriterFormat::gemini;
    else if (format == L"anthropic") s.writerFormat = WriterFormat::anthropic;
    s.azureSpeech.base = obj.GetNamedString(L"azureSpeechBase", L"");
    s.azureSpeech.key = unprotect(Text(obj.GetNamedString(L"azureSpeechCredential", L"")));
    s.azureLocale = obj.GetNamedString(L"azureSpeechLocale", L"");
    s.azureModel = obj.GetNamedString(L"azureSpeechModel", s.azureModel);
    // Do not silently send audio to ElevenLabs when an old profile selected MAI.
    const bool usedMai = obj.GetNamedString(L"liveProvider", L"") == L"microsoft" ||
        (!obj.HasKey(L"liveProvider") && (obj.HasKey(L"liveBase") || obj.HasKey(L"liveCredential") || obj.HasKey(L"liveModel")));
    s.live = !usedMai && obj.GetNamedBoolean(L"live", false);
    s.elevenLabs.base = obj.GetNamedString(L"elevenLabsBase", s.elevenLabs.base);
    s.elevenLabs.key = unprotect(Text(obj.GetNamedString(L"elevenLabsCredential", L"")));
    s.speech.key = unprotect(Text(obj.GetNamedString(L"asrCredential", obj.GetNamedString(L"credential", L""))));
    s.writing.key = unprotect(Text(obj.GetNamedString(L"rewriteCredential", L"")));
    s.hotkey = static_cast<int>(obj.GetNamedNumber(L"hotkey", 0));
    s.delay = static_cast<int>(obj.GetNamedNumber(L"delay", 5));
    s.bias = static_cast<int>(obj.GetNamedNumber(L"bias", 0));
    s.recentCount = static_cast<int>(obj.GetNamedNumber(L"recentDictations", 5));
    s.context = obj.GetNamedBoolean(L"context", true); s.windows = obj.GetNamedBoolean(L"windows", true);
    s.history = obj.GetNamedBoolean(L"history", false);
    if (obj.HasKey(L"words"))
        for (auto word : obj.GetNamedArray(L"words")) addWord(s.words, Text(word.GetString()));
    validate(s); return s;
}
void save(const Settings& s, const std::filesystem::path& path) {
    validate(s);
    JsonObject o;
    auto str = [&](auto name, const Text& value) { o.Insert(name, JsonValue::CreateStringValue(value)); };
    str(L"asrBase", s.speech.base); str(L"rewriteBase", s.writing.base);
    str(L"asrCredential", protect(s.speech.key)); str(L"rewriteCredential", protect(s.writing.key));
    str(L"asr", s.asr); str(L"llm", s.llm); str(L"reasoningEffort", s.effort);
    o.Insert(L"fastRewrite", JsonValue::CreateBooleanValue(s.fastRewrite));
    o.Insert(L"explicitCache", JsonValue::CreateBooleanValue(s.explicitCache));
    str(L"rewriteFormat", s.writerFormat == WriterFormat::gemini ? L"gemini" :
        s.writerFormat == WriterFormat::anthropic ? L"anthropic" : L"openAiCompatible");
    o.Insert(L"live", JsonValue::CreateBooleanValue(s.live));
    str(L"asrProvider", s.speechProvider == SpeechProvider::azureSpeech ? L"azureSpeech" : L"openAiCompatible");
    str(L"azureSpeechBase", s.azureSpeech.base); str(L"azureSpeechCredential", protect(s.azureSpeech.key));
    str(L"azureSpeechLocale", s.azureLocale); str(L"azureSpeechModel", s.azureModel);
    str(L"elevenLabsBase", s.elevenLabs.base); str(L"elevenLabsCredential", protect(s.elevenLabs.key));
    o.Insert(L"hotkey", JsonValue::CreateNumberValue(s.hotkey)); o.Insert(L"delay", JsonValue::CreateNumberValue(s.delay));
    o.Insert(L"bias", JsonValue::CreateNumberValue(s.bias)); o.Insert(L"recentDictations", JsonValue::CreateNumberValue(s.recentCount));
    o.Insert(L"context", JsonValue::CreateBooleanValue(s.context)); o.Insert(L"windows", JsonValue::CreateBooleanValue(s.windows));
    o.Insert(L"history", JsonValue::CreateBooleanValue(s.history));
    JsonArray words;
    for (const auto& word : s.words) words.Append(JsonValue::CreateStringValue(word));
    o.Insert(L"words", words);
    std::filesystem::create_directories(path.parent_path());
    auto temp = path; temp += L".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << utf8(Text(o.Stringify())); out.close();
    if (!out || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw Error(L"无法保存设置，请检查本地目录是否可写。");
}
std::optional<Span> insertedSpan(const Text& before, const Text& after, const Text& inserted) {
    if (inserted.empty() || before == after) return {};
    size_t pos = after.find(inserted);
    std::optional<Span> result;
    while (pos != Text::npos) {
        Span span{after.substr(0, pos), inserted, after.substr(pos + inserted.size())};
        if (before.size() >= span.prefix.size() + span.suffix.size() && before.starts_with(span.prefix) && before.ends_with(span.suffix)) {
            if (result) return {}; // Multiple indistinguishable placements.
            result = std::move(span);
        }
        pos = after.find(inserted, pos + 1);
    }
    return result;
}
std::optional<Text> correctedSpan(const Span& span, const Text& after) {
    if (!after.starts_with(span.prefix) || !after.ends_with(span.suffix) || after.size() < span.prefix.size() + span.suffix.size()) return {};
    auto corrected = after.substr(span.prefix.size(), after.size() - span.prefix.size() - span.suffix.size());
    if (corrected.empty() || corrected == span.inserted || corrected.size() > 6000 || span.inserted.size() > 6000 ||
        corrected.starts_with(span.inserted) || corrected.ends_with(span.inserted)) return {};
    return corrected;
}
bool plausibleTerm(const Text& word, const Text& before, const Text& after) {
    if (word.size() < 2 || word.size() > 48 || word != trim(word) || before.find(word) != Text::npos ||
        after.find(word) == Text::npos || word.find_first_of(L"\r\n\t，。！？；：,;!?") != Text::npos) return false;
    return true;
}
}
