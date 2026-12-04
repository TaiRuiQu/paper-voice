#pragma once
#include "core.h"
#include <condition_variable>
#include <memory>
#include <mutex>
#include <span>

namespace pv {
// One WebSocket per recording.
class LiveTranscription : public std::enable_shared_from_this<LiveTranscription> {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<short> pending;
    bool created{}, stopping{}, committed{}, completed{}, closed{};
    bool segmentAcknowledged{};
    Text stable, provisional, finalText;
    void receive(const Text& message);
public:
    void run(const Endpoint& endpoint, const Text& model);
    void append(std::span<const short> samples);
    Text preview();
    Text finish();
    void cancel();
};
}
