#pragma once
#include "core.h"
#include "playback.h"
#include <mmsystem.h>
#include <array>
#include <atomic>
#include <functional>
#include <span>
#include <thread>

namespace pv {
class Recorder {
public:
    Recorder() = default;
    Recorder(const Recorder&) = delete;
    ~Recorder();
    using Samples = std::function<void(std::span<const short>)>;
    void start(Samples onSamples = {});
    std::vector<short> stop();
    std::atomic<int> level{0};
    static constexpr size_t maxSamples = 16000 * 300;
private:
    struct Buffer { WAVEHDR header{}; std::array<short, 800> samples{}; };
    std::array<Buffer, 4> buffers{};
    HWAVEIN device{};
    HANDLE ready{}, quit{};
    std::thread worker;
    std::vector<short> pcm;
    bool failed = false;
    Samples onSamples;
    PlaybackVolume playback;
    void run();
    void close();
};
}
