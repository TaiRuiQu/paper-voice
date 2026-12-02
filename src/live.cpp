#include "live.h"
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Networking.Sockets.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Storage.Streams.h>

namespace pv {
using namespace winrt::Windows::Data::Json;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Networking::Sockets;
using namespace winrt::Windows::Storage::Streams;
using winrt::Windows::Security::Cryptography::CryptographicBuffer;
using namespace std::chrono_literals;

static JsonObject configuration(const Text& model) {
    auto event = JsonObject::Parse(LR"({"type":"session.update","session":{"type":"transcription","audio":{"input":{"format":{"type":"audio/pcm","rate":16000},"transcription":{},"turn_detection":null}}}})");
    auto input = event.GetNamedObject(L"session").GetNamedObject(L"audio").GetNamedObject(L"input");
    input.GetNamedObject(L"transcription").Insert(L"model", JsonValue::CreateStringValue(model));
    return event;
}
template<class Operation>
static void awaitNetwork(const Operation& operation) {
    if (operation.wait_for(5s) == AsyncStatus::Started) {
        operation.Cancel();
        throw Error(L"实时连接超时。");
    }
    operation.GetResults();
}
void LiveTranscription::receive(const Text& message) {
    auto event = JsonObject::Parse(message);
    std::lock_guard lock(mutex);
    if (closed) return;
    if (provider == LiveProvider::elevenLabs) {
        auto type = event.GetNamedString(L"message_type");
        if (type == L"session_started") created = true;
        else if (type == L"partial_transcript") provisional = event.GetNamedString(L"text");
        else if (type == L"committed_transcript") {
            Text segment(event.GetNamedString(L"text"));
            if (!stable.empty() && !segment.empty() && stable.back() < 128 && segment.front() < 128 &&
                !iswspace(stable.back()) && iswalnum(segment.front())) stable += L' ';
            stable += segment;
            provisional.clear();
            segmentAcknowledged = true;
            if (committed) { finalText = trim(stable); completed = true; }
        } else if (event.HasKey(L"error") || type == L"error") closed = true;
        changed.notify_all();
        return;
    }
    auto type = event.GetNamedString(L"type");
    if (type == L"session.created") created = true;
    else if (type == L"session.updated") configured = true;
    else if (type == L"conversation.item.input_audio_transcription.delta") {
        stable += event.GetNamedString(L"delta"); provisional.clear();
    } else if (type == L"conversation.item.input_audio_transcription.intermediate") {
        provisional = event.GetNamedString(L"intermediate");
    } else if (type == L"conversation.item.input_audio_transcription.completed" && committed) {
        finalText = trim(Text(event.GetNamedString(L"transcript"))); completed = true;
    } else if (type == L"error" || type == L"conversation.item.input_audio_transcription.failed") closed = true;
    changed.notify_all();
}
void LiveTranscription::append(std::span<const short> samples) {
    std::lock_guard lock(mutex);
    if (closed || stopping) return;
    // A stalled connection falls back to the full recording held by Recorder.
    if (pending.size() + samples.size() > 16000 * 10) closed = true;
    else pending.insert(pending.end(), samples.begin(), samples.end());
    changed.notify_all();
}
Text LiveTranscription::preview() {
    std::lock_guard lock(mutex);
    if (closed) return {};
    auto text = stable.substr(stable.size() > 48 ? stable.size() - 48 : 0) + provisional;
    if (text.size() > 48) text.erase(0, text.size() - 48);
    if (!text.empty() && IS_LOW_SURROGATE(text.front())) text.erase(0, 1);
    return text;
}
void LiveTranscription::cancel() {
    std::lock_guard lock(mutex);
    closed = true;
    pending.clear();
    changed.notify_all();
}
Text LiveTranscription::finish() {
    std::unique_lock lock(mutex);
    stopping = true;
    changed.notify_all();
    if (!changed.wait_for(lock, 8s, [&] { return completed || closed; })) {
        closed = true;
        changed.notify_all();
    }
    return finalText;
}
void LiveTranscription::run(const Endpoint& endpoint, const Text& model) {
    MessageWebSocket socket{nullptr};
    try {
        socket = MessageWebSocket{};
        socket.Control().MessageType(SocketMessageType::Utf8);
        socket.Control().MaxMessageSize(1024 * 1024);
        const bool eleven = provider == LiveProvider::elevenLabs;
        if (!endpoint.key.empty()) socket.SetRequestHeader(eleven ? L"xi-api-key" : L"api-key", endpoint.key);
        auto weak = weak_from_this();
        socket.MessageReceived([weak](auto&&, const MessageWebSocketMessageReceivedEventArgs& args) {
            if (auto self = weak.lock()) {
                try {
                    auto reader = args.GetDataReader();
                    self->receive(Text(reader.ReadString(reader.UnconsumedBufferLength())));
                } catch (...) { self->cancel(); }
            }
        });
        socket.Closed([weak](auto&&, auto&&) { if (auto self = weak.lock()) self->cancel(); });
        Text url = endpoint.base;
        while (url.ends_with(L"/")) url.pop_back();
        url.replace(0, 4, L"ws"); // Settings validation permits HTTPS and loopback HTTP.
        if (eleven) url += L"/speech-to-text/realtime?model_id=" + model +
            L"&audio_format=pcm_16000&commit_strategy=manual&no_verbatim=false&multilang_mode=true";
        else url += L"/realtime?intent=transcription";
        awaitNetwork(socket.ConnectAsync(Uri(url)));
        DataWriter writer(socket.OutputStream());
        auto send = [&](const winrt::hstring& json) {
            writer.WriteString(json);
            awaitNetwork(writer.StoreAsync());
        };
        auto waitFor = [&](const bool& flag) {
            std::unique_lock lock(mutex);
            if (!changed.wait_for(lock, 5s, [&] { return flag || closed; }) || closed)
                throw Error(L"实时会话已结束。");
        };
        waitFor(created);
        if (!eleven) {
            send(configuration(model).Stringify());
            waitFor(configured);
        }
        const auto commitEvent = eleven
            ? LR"({"message_type":"input_audio_chunk","audio_base_64":"","sample_rate":16000,"commit":true})"
            : LR"({"type":"input_audio_buffer.commit"})";
        size_t segmentSamples = 0;
        for (;;) {
            std::vector<short> chunk;
            {
                std::unique_lock lock(mutex);
                changed.wait(lock, [&] { return closed || stopping || !pending.empty(); });
                if (closed) break;
                chunk.swap(pending);
                if (chunk.empty() && stopping) { committed = true; break; }
            }
            // Commit long Scribe recordings in order, before the service's automatic
            // segment limit. Only the final acknowledgement may complete finish().
            if (eleven && segmentSamples + chunk.size() > 16000 * 24) {
                { std::lock_guard lock(mutex); segmentAcknowledged = false; }
                send(commitEvent);
                waitFor(segmentAcknowledged);
                segmentSamples = 0;
            }
            auto bytes = reinterpret_cast<const uint8_t*>(chunk.data());
            auto audio = CryptographicBuffer::CreateFromByteArray({bytes, bytes + chunk.size() * sizeof(short)});
            JsonObject event;
            if (eleven) {
                event.Insert(L"message_type", JsonValue::CreateStringValue(L"input_audio_chunk"));
                event.Insert(L"sample_rate", JsonValue::CreateNumberValue(16000));
                segmentSamples += chunk.size();
            } else event.Insert(L"type", JsonValue::CreateStringValue(L"input_audio_buffer.append"));
            event.Insert(eleven ? L"audio_base_64" : L"audio", JsonValue::CreateStringValue(CryptographicBuffer::EncodeToBase64String(audio)));
            send(event.Stringify());
        }
        bool sendCommit;
        { std::lock_guard lock(mutex); sendCommit = committed && !closed; }
        if (sendCommit) {
            send(commitEvent);
            std::unique_lock lock(mutex);
            changed.wait_for(lock, 8s, [&] { return closed || completed; });
        }
    } catch (...) {
        // The caller uses the configured file transcription service on failure.
    }
    cancel();
    if (socket) { try { socket.Close(); } catch (...) {} }
}
}
